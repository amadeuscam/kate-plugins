#pragma once

#include "semantictokens.h"

#include <QHash>
#include <QLocalSocket>
#include <QObject>
#include <QString>
#include <QStringList>

class SemanticTokenClient : public QObject
{
    Q_OBJECT

public:
    explicit SemanticTokenClient(QObject *parent = nullptr);
    ~SemanticTokenClient() override;

    int requestTokens(const QString &uri);
    void cancel();

Q_SIGNALS:
    // supported == true when an LSP server owns `uri` and advertises semanticTokensProvider.full.
    void tokensReady(int requestId,
                     const QString &uri,
                     bool supported,
                     const QString &positionEncoding,
                     const QVector<SemanticToken> &tokens);

private:
    QStringList discoverSocketPaths(const QString &uri) const;
    void tryNextSocket();

    QLocalSocket *m_socket = nullptr;
    QByteArray m_readBuf;
    QStringList m_pendingSockets;
    QString m_currentSocketPath;
    QString m_activeUri;
    int m_activeReqId = -1;
    int m_nextReqId = 1;
    QHash<QString, QString> m_uriSocketCache;
};
