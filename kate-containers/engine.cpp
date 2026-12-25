#include "engine.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QProcessEnvironment>
#include <QTimer>
#include <QUrl>

// ---------------------------------------------------------------- backend helpers

QString backendId(Backend b)
{
    switch (b) {
    case Backend::Podman:
        return QStringLiteral("podman");
    case Backend::Docker:
        return QStringLiteral("docker");
    default:
        return QStringLiteral("auto");
    }
}

Backend backendFromId(const QString &id)
{
    const QString s = id.trimmed().toLower();
    if (s == QLatin1String("podman")) {
        return Backend::Podman;
    }
    if (s == QLatin1String("docker")) {
        return Backend::Docker;
    }
    return Backend::Auto;
}

QString backendCli(Backend b)
{
    return b == Backend::Docker ? QStringLiteral("docker") : QStringLiteral("podman");
}

static QHash<QString, QString> currentEnvironment()
{
    QHash<QString, QString> env;
    const QProcessEnvironment pe = QProcessEnvironment::systemEnvironment();
    for (const QString &k : {QStringLiteral("XDG_RUNTIME_DIR"), QStringLiteral("DOCKER_HOST"), QStringLiteral("CONTAINER_HOST")}) {
        if (pe.contains(k)) {
            env.insert(k, pe.value(k));
        }
    }
    return env;
}

static QString stripUnixScheme(QString s)
{
    s = s.trimmed();
    if (s.startsWith(QLatin1String("unix://"))) {
        s = s.mid(7);
    }
    return s;
}

EngineEndpoint resolveEndpoint(Backend preferred, const QString &customSocket, const QHash<QString, QString> &env)
{
    EngineEndpoint ep;
    const QString custom = stripUnixScheme(customSocket);
    if (!custom.isEmpty()) {
        ep.socketPath = custom;
        ep.backend = preferred != Backend::Auto ? preferred : (custom.contains(QLatin1String("podman")) ? Backend::Podman : Backend::Docker);
        ep.available = QFileInfo::exists(custom);
        return ep;
    }

    const QString runtime = env.value(QStringLiteral("XDG_RUNTIME_DIR"));
    QStringList podmanCandidates;
    if (!runtime.isEmpty()) {
        podmanCandidates << runtime + QStringLiteral("/podman/podman.sock");
    }
    podmanCandidates << QStringLiteral("/run/podman/podman.sock");

    QStringList dockerCandidates;
    const QString dockerHost = stripUnixScheme(env.value(QStringLiteral("DOCKER_HOST")));
    if (dockerHost.startsWith(QLatin1Char('/'))) {
        dockerCandidates << dockerHost;
    }
    dockerCandidates << QStringLiteral("/var/run/docker.sock");
    if (!runtime.isEmpty()) {
        dockerCandidates << runtime + QStringLiteral("/docker.sock");
    }

    auto firstExisting = [](const QStringList &list) -> QString {
        for (const QString &p : list) {
            if (QFileInfo::exists(p)) {
                return p;
            }
        }
        return QString();
    };

    if (preferred == Backend::Podman || preferred == Backend::Auto) {
        const QString p = firstExisting(podmanCandidates);
        if (!p.isEmpty()) {
            return {Backend::Podman, p, true};
        }
    }
    if (preferred == Backend::Docker || preferred == Backend::Auto) {
        const QString d = firstExisting(dockerCandidates);
        if (!d.isEmpty()) {
            return {Backend::Docker, d, true};
        }
    }
    if (preferred == Backend::Docker) {
        return {Backend::Docker, dockerCandidates.first(), false};
    }
    return {Backend::Podman, podmanCandidates.first(), false};
}

EngineEndpoint resolveEndpoint(Backend preferred, const QString &customSocket)
{
    return resolveEndpoint(preferred, customSocket, currentEnvironment());
}

// ---------------------------------------------------------------- HTTP parser

void HttpResponseParser::fail(const QString &msg)
{
    m_state = State::Error;
    m_error = msg;
    m_buffer.clear();
}

void HttpResponseParser::complete()
{
    if (m_state == State::Done) {
        return;
    }
    m_state = State::Done;
    m_buffer.clear();
    if (onComplete) {
        onComplete();
    }
}

bool HttpResponseParser::parseHead(const QByteArray &head)
{
    const QList<QByteArray> lines = head.split('\n');
    if (lines.isEmpty()) {
        fail(QStringLiteral("Respuesta HTTP vacía"));
        return false;
    }
    const QByteArray statusLine = lines.first().trimmed();
    const QList<QByteArray> sp = statusLine.split(' ');
    if (sp.size() < 2 || !sp.first().startsWith("HTTP/")) {
        fail(QStringLiteral("Línea de estado HTTP inválida: %1").arg(QString::fromLatin1(statusLine)));
        return false;
    }
    bool ok = false;
    m_status = sp.at(1).toInt(&ok);
    if (!ok) {
        fail(QStringLiteral("Código de estado HTTP inválido"));
        return false;
    }
    Headers headers;
    for (int i = 1; i < lines.size(); ++i) {
        const QByteArray line = lines.at(i).trimmed();
        const int colon = line.indexOf(':');
        if (colon <= 0) {
            continue;
        }
        headers.insert(line.left(colon).trimmed().toLower(), line.mid(colon + 1).trimmed());
    }

    if (m_status >= 100 && m_status < 200 && m_status != 101) {
        return true; // informational (100 Continue): wait for the real response
    }
    if (onHeaders) {
        onHeaders(m_status, headers);
    }
    if (m_status == 204 || m_status == 304 || m_status == 101) {
        complete();
    } else if (headers.value("transfer-encoding").toLower().contains("chunked")) {
        m_state = State::ChunkSize;
    } else if (headers.contains("content-length")) {
        m_remaining = headers.value("content-length").toLongLong(&ok);
        if (!ok || m_remaining < 0) {
            fail(QStringLiteral("Content-Length inválido"));
            return false;
        }
        if (m_remaining == 0) {
            complete();
        } else {
            m_state = State::FixedBody;
        }
    } else {
        m_state = State::UntilClose;
    }
    return true;
}

void HttpResponseParser::feed(const QByteArray &data)
{
    if (m_state == State::Done || m_state == State::Error) {
        return;
    }
    m_buffer.append(data);

    while (!m_buffer.isEmpty() || m_state == State::Trailers) {
        switch (m_state) {
        case State::Head: {
            const int end = m_buffer.indexOf("\r\n\r\n");
            if (end < 0) {
                return;
            }
            const QByteArray head = m_buffer.left(end);
            m_buffer.remove(0, end + 4);
            if (!parseHead(head)) {
                return;
            }
            break;
        }
        case State::FixedBody: {
            const qint64 take = qMin<qint64>(m_remaining, m_buffer.size());
            if (take > 0 && onBody) {
                onBody(m_buffer.left(static_cast<int>(take)));
            }
            m_buffer.remove(0, static_cast<int>(take));
            m_remaining -= take;
            if (m_remaining == 0) {
                complete();
                return;
            }
            break;
        }
        case State::ChunkSize: {
            const int eol = m_buffer.indexOf("\r\n");
            if (eol < 0) {
                return;
            }
            QByteArray line = m_buffer.left(eol);
            m_buffer.remove(0, eol + 2);
            const int semi = line.indexOf(';');
            if (semi >= 0) {
                line.truncate(semi);
            }
            bool ok = false;
            const qint64 size = line.trimmed().toLongLong(&ok, 16);
            if (!ok || size < 0) {
                fail(QStringLiteral("Tamaño de chunk inválido"));
                return;
            }
            if (size == 0) {
                m_state = State::Trailers;
            } else {
                m_remaining = size;
                m_state = State::ChunkData;
            }
            break;
        }
        case State::ChunkData: {
            const qint64 take = qMin<qint64>(m_remaining, m_buffer.size());
            if (take > 0 && onBody) {
                onBody(m_buffer.left(static_cast<int>(take)));
            }
            m_buffer.remove(0, static_cast<int>(take));
            m_remaining -= take;
            if (m_remaining == 0) {
                m_state = State::ChunkDataEnd;
            }
            break;
        }
        case State::ChunkDataEnd: {
            if (m_buffer.size() < 2) {
                return;
            }
            m_buffer.remove(0, 2);
            m_state = State::ChunkSize;
            break;
        }
        case State::Trailers: {
            const int eol = m_buffer.indexOf("\r\n");
            if (eol < 0) {
                return;
            }
            const bool emptyLine = (eol == 0);
            m_buffer.remove(0, eol + 2);
            if (emptyLine) {
                complete();
                return;
            }
            break;
        }
        case State::UntilClose: {
            if (onBody) {
                onBody(m_buffer);
            }
            m_buffer.clear();
            return;
        }
        default:
            return;
        }
    }
}

void HttpResponseParser::connectionClosed()
{
    switch (m_state) {
    case State::Done:
    case State::Error:
        return;
    case State::UntilClose:
        complete();
        return;
    case State::Trailers:
        complete(); // body fully received; trailing CRLF may be missing
        return;
    case State::Head:
        fail(m_buffer.isEmpty() ? QStringLiteral("El motor cerró la conexión sin responder")
                                : QStringLiteral("Respuesta HTTP incompleta"));
        return;
    default:
        fail(QStringLiteral("Conexión cerrada antes de completar la respuesta"));
        return;
    }
}

// ---------------------------------------------------------------- ApiRequest

ApiRequest::ApiRequest(const QString &socketPath, const QByteArray &method, const QString &path, const QByteArray &body, QObject *parent)
    : QObject(parent)
    , m_socketPath(socketPath)
    , m_method(method)
    , m_path(path)
    , m_body(body)
{
    m_socket = new QLocalSocket(this);

    m_parser.onHeaders = [this](int status, const HttpResponseParser::Headers &) {
        m_status = status;
        Q_EMIT headersReceived(status);
    };
    m_parser.onBody = [this](const QByteArray &data) {
        Q_EMIT dataReceived(data);
    };
    m_parser.onComplete = [this]() {
        finishOnce(QString());
    };

    connect(m_socket, &QLocalSocket::connected, this, &ApiRequest::sendRequest);
    connect(m_socket, &QLocalSocket::readyRead, this, [this]() {
        if (m_finished) {
            return;
        }
        m_parser.feed(m_socket->readAll());
        if (!m_finished && m_parser.hasError()) {
            finishOnce(m_parser.errorString());
        }
    });
    connect(m_socket, &QLocalSocket::disconnected, this, [this]() {
        if (m_finished) {
            return;
        }
        m_parser.connectionClosed();
        if (!m_finished) {
            finishOnce(m_parser.hasError() ? m_parser.errorString() : QStringLiteral("Conexión cerrada"));
        }
    });
    connect(m_socket, &QLocalSocket::errorOccurred, this, [this](QLocalSocket::LocalSocketError err) {
        if (m_finished) {
            return;
        }
        if (err == QLocalSocket::PeerClosedError) {
            // Normal end for read-until-close bodies: let the parser decide (after pending data was read).
            QTimer::singleShot(0, this, [this]() {
                if (m_finished) {
                    return;
                }
                m_parser.connectionClosed();
                if (!m_finished) {
                    finishOnce(m_parser.hasError() ? m_parser.errorString() : QStringLiteral("Conexión cerrada"));
                }
            });
            return;
        }
        finishOnce(m_socket->errorString());
    });
}

void ApiRequest::start()
{
    if (m_finished) {
        return;
    }
    m_socket->connectToServer(m_socketPath);
}

void ApiRequest::abort()
{
    if (m_finished) {
        return;
    }
    m_finished = true;
    m_socket->disconnect(this);
    m_socket->abort();
    deleteLater();
}

void ApiRequest::sendRequest()
{
    QByteArray req;
    req += m_method + ' ' + m_path.toUtf8() + " HTTP/1.1\r\n";
    req += "Host: d\r\nUser-Agent: kate-containers\r\nAccept: */*\r\nConnection: close\r\n";
    if (!m_body.isEmpty()) {
        req += "Content-Type: application/json\r\n";
    }
    if (m_method == "POST" || m_method == "PUT" || !m_body.isEmpty()) {
        req += "Content-Length: " + QByteArray::number(m_body.size()) + "\r\n";
    }
    req += "\r\n";
    req += m_body;
    m_socket->write(req);
}

void ApiRequest::finishOnce(const QString &error)
{
    if (m_finished) {
        return;
    }
    m_finished = true;
    m_socket->disconnect(this);
    m_socket->abort();
    Q_EMIT finished(m_status, error);
    deleteLater();
}

// ---------------------------------------------------------------- ContainerEngine

QString ContainerEngine::Reply::message() const
{
    if (!error.isEmpty()) {
        return error;
    }
    const QJsonObject o = json().object();
    QString msg = o.value(QStringLiteral("message")).toString();
    if (msg.isEmpty()) {
        msg = o.value(QStringLiteral("cause")).toString();
    }
    if (msg.isEmpty()) {
        msg = QString::fromUtf8(body).trimmed().left(300);
    }
    if (msg.isEmpty()) {
        msg = QStringLiteral("HTTP %1").arg(status);
    }
    return msg;
}

ContainerEngine::ContainerEngine(QObject *parent)
    : QObject(parent)
{
}

QString ContainerEngine::compat(const QString &path)
{
    return QStringLiteral("/v1.41") + path;
}

QString ContainerEngine::libpod(const QString &path)
{
    return QStringLiteral("/v5.0.0/libpod") + path;
}

QString ContainerEngine::enc(const QString &s)
{
    return QString::fromLatin1(QUrl::toPercentEncoding(s));
}

ApiRequest *ContainerEngine::stream(const QByteArray &method, const QString &path, const QByteArray &body)
{
    auto *req = new ApiRequest(m_endpoint.socketPath, method, path, body, this);
    QTimer::singleShot(0, req, &ApiRequest::start);
    return req;
}

ApiRequest *ContainerEngine::request(const QByteArray &method, const QString &path, const QByteArray &body, Callback callback, QObject *context)
{
    ApiRequest *req = stream(method, path, body);
    auto buffer = std::make_shared<QByteArray>();
    connect(req, &ApiRequest::dataReceived, req, [buffer](const QByteArray &d) {
        buffer->append(d);
    });
    if (callback) {
        connect(req, &ApiRequest::finished, context ? context : static_cast<QObject *>(this), [callback, buffer](int status, const QString &error) {
            Reply r;
            r.status = status;
            r.body = *buffer;
            r.error = error;
            callback(r);
        });
    }
    return req;
}
