#pragma once

#include "copilotconfig.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QStringList>

class QNetworkReply;

struct CompletionPayload {
    QString prefix;
    QString suffix;
    QString fullText;
    QString headerText;
    QString language;
    QString filename;
    QString filePath;
    QString workspaceDir;
    int cursorLine = 0;
    int cursorCol = 0;
    int tabSize = 4;
    bool insertSpaces = true;
    int triggerKind = 2; // 1 = manual, 2 = automatic
    QJsonArray extraFiles;
};

struct CompletionItem {
    QString text;
    int replaceStartLine = -1;
    int replaceStartCol = -1;
    int replaceEndLine = -1;
    int replaceEndCol = -1;

    bool hasReplaceRange() const
    {
        return replaceStartLine >= 0 && replaceStartCol >= 0 && replaceEndLine >= 0 && replaceEndCol >= 0;
    }
};

struct InlineEditPayload {
    QString instruction;
    QString selectedText;
    QString prefix;
    QString suffix;
    QString language;
    QString filename;
    QString filePath;
    QString workspaceDir;
    int startLine = 1;
    int endLine = 1;
};

struct AgentFileEdit {
    QString path;
    QString relPath;
    bool existedBefore = true;
    QString originalText;
    QString updatedText;
    int addedLines = 0;
    int removedLines = 0;
    int startLine = 1;
    int endLine = 1;
};

class CopilotClient : public QObject
{
    Q_OBJECT

public:
    explicit CopilotClient(QObject *parent = nullptr);
    ~CopilotClient() override;

    void setConfig(const CopilotConfig &config);
    const CopilotConfig &config() const { return m_config; }

    void ensureStarted();
    void checkHealthAndAutoStart();
    bool isBackendOnline() const { return m_online; }

    int requestCompletion(const CompletionPayload &payload);
    void cancelCompletion();

    void startChatStream(const QJsonArray &messages, const QJsonObject &context);
    void cancelChatStream();
    bool isChatStreaming() const { return m_chatReply != nullptr; }

    void startInlineEditStream(const InlineEditPayload &edit);
    void cancelInlineEditStream();
    bool isInlineEditStreaming() const { return m_editReply != nullptr; }

    void pushConfigToBackend();
    void fetchModels(const QString &provider);
    void fetchModelInfo(const QString &provider, const QString &model);

    // GitHub Copilot official auth & usage endpoints
    void checkCopilotAuthStatus();
    void startCopilotSignIn();
    void signOutCopilot();
    void fetchUsage(bool refresh = false);
    void reportCompletionAccepted();

Q_SIGNALS:
    void backendStatusChanged(bool online, const QString &message);
    void completionsReady(int requestId, const QStringList &completions);
    void completionItemsReady(int requestId, const QList<CompletionItem> &items);
    void completionError(int requestId, const QString &error);
    void chatDelta(const QString &text);
    void agentEditReceived(const AgentFileEdit &edit);
    void chatFinished();
    void chatError(const QString &error);
    void inlineEditDelta(const QString &text);
    void inlineEditFinished(const QString &cleanedCode);
    void inlineEditError(const QString &error);
    void modelsReceived(const QString &provider, const QStringList &models);
    void modelInfoReceived(const QString &provider, const QString &model, int contextWindow);
    void copilotAuthStatus(bool signedIn,
                           const QString &user,
                           const QString &status,
                           const QString &message,
                           bool lspAvailable,
                           bool cliAvailable);
    void copilotSignInStarted(const QString &userCode,
                              const QString &verificationUri,
                              const QString &status,
                              const QString &error);
    void usageUpdated(const QJsonObject &usage);

private:
    QString findBackendScript() const;
    void startBackendProcess();
    void scheduleHealthRetry();
    void processSseBuffer();
    void processEditSseBuffer();

    CopilotConfig m_config;
    QNetworkAccessManager m_nam;
    QProcess *m_process = nullptr;
    bool m_online = false;
    bool m_startRequested = false;
    int m_startRetries = 0;

    int m_nextCompletionId = 1;
    QPointer<QNetworkReply> m_completionReply;

    QPointer<QNetworkReply> m_chatReply;
    QByteArray m_sseBuffer;

    QPointer<QNetworkReply> m_editReply;
    QByteArray m_editSseBuffer;
    QString m_editCleanedCode;
    bool m_editHasCleaned = false;
};
