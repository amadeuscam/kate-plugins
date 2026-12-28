#include "semantictokenclient.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

SemanticTokenClient::SemanticTokenClient(QObject *parent)
    : QObject(parent)
{
}

SemanticTokenClient::~SemanticTokenClient()
{
    cancel();
}

void SemanticTokenClient::cancel()
{
    m_activeReqId = -1;
    m_pendingSockets.clear();
    m_currentSocketPath.clear();
    m_readBuf.clear();
    if (m_socket) {
        m_socket->disconnect(this);
        m_socket->abort();
        m_socket->deleteLater();
        m_socket = nullptr;
    }
}

QStringList SemanticTokenClient::discoverSocketPaths(const QString &uri) const
{
    QString base = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (base.isEmpty()) {
        base = QStringLiteral("/tmp");
    }
    QDir sockDir(base + QStringLiteral("/kate-lsp-sighelp"));
    if (!sockDir.exists()) {
        return {};
    }

    QStringList list;
    const QString cached = m_uriSocketCache.value(uri);
    if (!cached.isEmpty() && QFileInfo::exists(cached)) {
        list.append(cached);
    }

    const QFileInfoList entries = sockDir.entryInfoList(
        {QStringLiteral("*.sock")}, QDir::System | QDir::Files | QDir::NoDotAndDotDot, QDir::Time);
    for (const QFileInfo &fi : entries) {
        const QString p = fi.absoluteFilePath();
        if (!list.contains(p)) {
            list.append(p);
        }
    }
    return list;
}

int SemanticTokenClient::requestTokens(const QString &uri)
{
    cancel();
    const int reqId = m_nextReqId++;
    if (uri.isEmpty()) {
        return reqId;
    }

    m_pendingSockets = discoverSocketPaths(uri);
    if (m_pendingSockets.isEmpty()) {
        QTimer::singleShot(0, this, [this, reqId, uri]() {
            Q_EMIT tokensReady(reqId, uri, false, QStringLiteral("utf-16"), {});
        });
        return reqId;
    }

    m_activeReqId = reqId;
    m_activeUri = uri;
    tryNextSocket();
    return reqId;
}

void SemanticTokenClient::tryNextSocket()
{
    if (m_activeReqId < 0) {
        return;
    }
    if (m_pendingSockets.isEmpty()) {
        const int finishedId = m_activeReqId;
        const QString finishedUri = m_activeUri;
        m_activeReqId = -1;
        Q_EMIT tokensReady(finishedId, finishedUri, false, QStringLiteral("utf-16"), {});
        return;
    }

    m_currentSocketPath = m_pendingSockets.takeFirst();
    m_readBuf.clear();

    auto *sock = new QLocalSocket(this);
    m_socket = sock;
    const int reqId = m_activeReqId;

    connect(sock, &QLocalSocket::connected, this, [this, sock, reqId]() {
        if (reqId != m_activeReqId || m_socket != sock) {
            return;
        }
        QJsonObject req;
        req.insert(QStringLiteral("method"), QStringLiteral("semanticTokens"));
        req.insert(QStringLiteral("uri"), m_activeUri);
        QByteArray payload = QJsonDocument(req).toJson(QJsonDocument::Compact);
        payload.append('\n');
        sock->write(payload);
        sock->flush();
    });

    connect(sock, &QLocalSocket::readyRead, this, [this, sock, reqId]() {
        if (reqId != m_activeReqId || m_socket != sock) {
            return;
        }
        m_readBuf.append(sock->readAll());
        const int nl = m_readBuf.indexOf('\n');
        if (nl < 0) {
            return;
        }
        const QByteArray lineBytes = m_readBuf.left(nl);
        const QString sockPath = m_currentSocketPath;
        const QString uri = m_activeUri;
        sock->disconnect(this);
        sock->abort();
        sock->deleteLater();
        m_socket = nullptr;

        const QJsonObject obj = QJsonDocument::fromJson(lineBytes).object();
        const bool matched = obj.value(QStringLiteral("matched")).toBool(false);
        if (!matched) {
            tryNextSocket();
            return;
        }

        m_uriSocketCache.insert(uri, sockPath);
        const bool supported = obj.value(QStringLiteral("supported")).toBool(false);
        const QString posEncoding = obj.value(QStringLiteral("positionEncoding")).toString(QStringLiteral("utf-16"));
        QVector<SemanticToken> decoded;
        if (supported && obj.value(QStringLiteral("result")).isObject()) {
            decoded = SemanticTokensDecoder::decode(
                obj.value(QStringLiteral("legend")).toObject(),
                obj.value(QStringLiteral("result")).toObject());
        }
        m_activeReqId = -1;
        m_pendingSockets.clear();
        Q_EMIT tokensReady(reqId, uri, supported, posEncoding, decoded);
    });

    connect(sock, &QLocalSocket::errorOccurred, this, [this, sock, reqId](QLocalSocket::LocalSocketError) {
        if (reqId != m_activeReqId || m_socket != sock) {
            return;
        }
        sock->disconnect(this);
        sock->abort();
        sock->deleteLater();
        m_socket = nullptr;
        tryNextSocket();
    });

    connect(sock, &QLocalSocket::disconnected, this, [this, sock, reqId]() {
        if (reqId != m_activeReqId || m_socket != sock) {
            return;
        }
        sock->disconnect(this);
        sock->deleteLater();
        m_socket = nullptr;
        tryNextSocket();
    });

    sock->connectToServer(m_currentSocketPath);
}
