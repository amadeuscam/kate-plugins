#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QSet>
#include <QString>
#include <QStringList>

class QLocalServer;
class QLocalSocket;
class QSocketNotifier;

namespace LspBridge {

// Incremental LSP Content-Length message framer/encoder
class LspFramer {
public:
    void append(const QByteArray &chunk);
    bool takeMessage(QByteArray &payloadOut);
    static QByteArray encode(const QByteArray &payload);
    static QByteArray encodeJson(const QJsonObject &obj);

private:
    QByteArray m_buf;
};

// Pure helper functions (directly unit-testable)
bool rangesOverlap(const QJsonObject &r1, const QJsonObject &r2);
bool linesOverlap(const QJsonObject &r1, const QJsonObject &r2);
QJsonArray matchingRawDiagnostics(const QJsonArray &cachedDiags, const QJsonObject &reqRange);
QJsonObject enrichCodeActionParams(const QJsonObject &origParams,
                                   const QJsonArray &cachedDiags,
                                   bool *wantsSourceOut = nullptr);
QJsonArray filterNonSourceCodeActions(const QJsonArray &actions, bool wantsSource);
QJsonObject mergeCapabilities(const QList<QJsonObject> &serverCaps);
QJsonValue mergeHoverResponses(const QList<QJsonValue> &hovers);
QString resolveExecutable(const QString &program);
QString sigHelpSocketDir();

struct ServerSpec {
    QString program;
    QStringList args;
};

class LspBridgeApp : public QObject {
    Q_OBJECT
public:
    explicit LspBridgeApp(const QList<ServerSpec> &specs,
                          bool quietServer,
                          QObject *parent = nullptr);
    ~LspBridgeApp() override;

    bool start();
    void shutdownNow();

private:
    struct BackendServer {
        int index = 0;
        ServerSpec spec;
        QProcess *proc = nullptr;
        LspFramer framer;
        QJsonObject caps;
        QString positionEncoding = QStringLiteral("utf-16");
        QSet<QString> commands;
        bool initialized = false;
        bool exited = false;
    };

    struct PendingFanout {
        QJsonValue clientReqId;
        QString method;
        QString docUri;
        bool codeActionWantsSource = false;
        int remaining = 0;
        // serverIndex -> (isError, resultOrError)
        QHash<int, QPair<bool, QJsonValue>> responses;
    };

    struct PendingSingleRoute {
        QJsonValue clientReqId;
        QString method;
        QString docUri;
        int serverIndex = 0;
    };

    struct PendingInternal {
        QPointer<QLocalSocket> client;
        QString kind; // "signatureHelp" or "semanticTokens"
        QJsonObject legend;
        QString positionEncoding = QStringLiteral("utf-16");
        int serverIndex = 0;
    };

    struct PendingServerReq {
        int serverIndex = 0;
        QJsonValue origId;
    };

    bool isMuxMode() const { return m_servers.size() > 1; }
    void sendToClientRaw(const QByteArray &payload);
    void sendToClientJson(const QJsonObject &obj);
    void sendToServerRaw(int serverIdx, const QByteArray &payload);
    void sendToServerJson(int serverIdx, const QJsonObject &obj);

    void onStdinReadable();
    void onClientMessage(const QByteArray &payload);
    void onServerStdout(int serverIdx);
    void onServerMessage(int serverIdx, const QByteArray &payload);
    void onServerFinished(int serverIdx, int exitCode);

    // Multiplexed request routing & merging
    void handleMuxClientMessage(const QJsonObject &msg, const QByteArray &rawPayload);
    void finishFanout(qint64 fanoutKey);
    int selectServerForMethod(const QString &method, const QJsonObject &params) const;
    QList<int> serversWithCapability(const QString &capKey) const;
    void publishMergedDiagnostics(const QString &uri, const QJsonValue &version);

    // Side-channel Unix domain socket for kate-signature-help & kate-semantic-colors
    void startSideChannelSocket();
    void cleanupSideChannelSocket();
    void onSideChannelConnection();
    void handleSideChannelRequest(QLocalSocket *client, const QByteArray &lineBytes);
    void replySideChannel(QLocalSocket *client, const QJsonObject &obj);

    QList<ServerSpec> m_specs;
    bool m_quietServer = false;
    QList<BackendServer *> m_servers;

    LspFramer m_stdinFramer;
    QSocketNotifier *m_stdinNotifier = nullptr;
    bool m_shuttingDown = false;

    // Document & diagnostics state
    QSet<QString> m_openUris;
    // Key: QString::number(serverIdx) + '|' + uri
    QHash<QString, QJsonArray> m_rawDiags;
    // Key: title + '|' + kind -> serverIdx (for codeAction/resolve)
    QHash<QString, int> m_codeActionOwners;

    // Single-server initialize tracking
    bool m_hasSingleInitId = false;
    QJsonValue m_singleInitId;

    // Multiplexed request correlation
    qint64 m_nextMuxId = 1;
    qint64 m_nextFanoutKey = 1;
    // muxReqId -> fanoutKey
    QHash<qint64, QPair<qint64, int>> m_muxReqToFanout;
    QHash<qint64, PendingFanout> m_fanouts;
    QHash<qint64, PendingSingleRoute> m_singleRoutes;

    // Server -> Client request correlation
    qint64 m_nextServerReqSeq = 1;
    QHash<QString, PendingServerReq> m_pendingServerReqs;

    // Side-channel socket
    QLocalServer *m_localServer = nullptr;
    QString m_socketPath;
    qint64 m_nextInternalId = 1;
    QHash<QString, PendingInternal> m_pendingInternals;
};

} // namespace LspBridge
