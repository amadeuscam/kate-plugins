#include "sighelpclient.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTimer>

SigHelpClient::SigHelpClient(QObject *parent)
    : QObject(parent)
{
}

SigHelpClient::~SigHelpClient()
{
    cancel();
}

void SigHelpClient::cancel()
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

QStringList SigHelpClient::discoverSocketPaths(const QString &uri) const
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

    const QFileInfoList entries = sockDir.entryInfoList({QStringLiteral("*.sock")}, QDir::System | QDir::Files | QDir::NoDotAndDotDot, QDir::Time);
    for (const QFileInfo &fi : entries) {
        const QString p = fi.absoluteFilePath();
        if (!list.contains(p)) {
            list.append(p);
        }
    }
    return list;
}

int SigHelpClient::requestSignatureHelp(const QString &uri, int line, int character)
{
    cancel();
    const int reqId = m_nextReqId++;
    if (uri.isEmpty()) {
        return reqId;
    }

    m_pendingSockets = discoverSocketPaths(uri);
    if (m_pendingSockets.isEmpty()) {
        QTimer::singleShot(0, this, [this, reqId]() {
            Q_EMIT signatureHelpReady(reqId, SignatureHelpData{});
        });
        return reqId;
    }

    m_activeReqId = reqId;
    m_activeUri = uri;
    m_activeLine = line;
    m_activeChar = character;
    tryNextSocket();
    return reqId;
}

void SigHelpClient::tryNextSocket()
{
    if (m_activeReqId < 0) {
        return;
    }
    if (m_pendingSockets.isEmpty()) {
        const int finishedId = m_activeReqId;
        m_activeReqId = -1;
        Q_EMIT signatureHelpReady(finishedId, SignatureHelpData{});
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
        req.insert(QStringLiteral("uri"), m_activeUri);
        req.insert(QStringLiteral("line"), m_activeLine);
        req.insert(QStringLiteral("character"), m_activeChar);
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

        m_uriSocketCache.insert(m_activeUri, sockPath);
        const SignatureHelpData parsed = SignatureParser::parseJson(obj.value(QStringLiteral("result")).toObject());
        m_activeReqId = -1;
        m_pendingSockets.clear();
        Q_EMIT signatureHelpReady(reqId, parsed);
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
