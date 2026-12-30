#pragma once

#include "gitengine.h"

#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QTimer>

class QNetworkReply;

class AiCommitGenerator : public QObject {
    Q_OBJECT
public:
    explicit AiCommitGenerator(QObject *parent = nullptr);
    ~AiCommitGenerator() override;

    bool isBusy() const { return m_busy; }
    void generate(const GitCommitContext &context);
    void cancel();

    // Pure helpers (unit-tested directly)
    static QString cleanCommitMessage(const QString &raw);
    static QString copilotConfigPath();

Q_SIGNALS:
    void generated(const QString &message, const QString &provider, const QString &model, bool stagedOnly);
    void failed(const QString &error);
    void busyChanged(bool busy);

private:
    struct CopilotEndpointConfig {
        QString backendHost = QStringLiteral("127.0.0.1");
        int backendPort = 17432;
        QString chatProvider = QStringLiteral("ollama");
        QString chatModel = QStringLiteral("qwen2.5-coder:7b");
        QString providerBaseUrl;
        QString providerApiKey;
        bool configExists = false;
    };

    static CopilotEndpointConfig loadCopilotConfig();
    static QString buildSystemPrompt();
    static QString buildUserPrompt(const GitCommitContext &ctx);

    void setBusy(bool busy);
    void sendToCopilotCommitEndpoint();
    void sendToCopilotChatFallback();
    void sendDirectProviderFallback();
    void finishSuccess(const QString &rawMsg, const QString &provider, const QString &model);
    void finishError(const QString &err);

    QNetworkAccessManager m_nam;
    QPointer<QNetworkReply> m_reply;
    QTimer m_timeout;
    GitCommitContext m_ctx;
    CopilotEndpointConfig m_cfg;
    bool m_busy = false;
};
