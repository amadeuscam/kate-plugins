#pragma once

#include "signatureparser.h"

#include <QHash>
#include <QLocalSocket>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

class SigHelpClient : public QObject
{
    Q_OBJECT

public:
    explicit SigHelpClient(QObject *parent = nullptr);
    ~SigHelpClient() override;

    int requestSignatureHelp(const QString &uri, int line, int character);
    void cancel();

Q_SIGNALS:
    void signatureHelpReady(int requestId, const SignatureHelpData &data);

private:
    QStringList discoverSocketPaths(const QString &uri) const;
    void tryNextSocket();

    int m_nextReqId = 1;
    int m_activeReqId = -1;
    QString m_activeUri;
    int m_activeLine = 0;
    int m_activeChar = 0;
    QStringList m_pendingSockets;
    QString m_currentSocketPath;
    QHash<QString, QString> m_uriSocketCache;
    QPointer<QLocalSocket> m_socket;
    QByteArray m_readBuf;
};
