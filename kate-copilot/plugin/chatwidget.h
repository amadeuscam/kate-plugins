#pragma once

#include "chatsessions.h"
#include "copilotclient.h"

#include <KTextEditor/Range>
#include <QColor>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QPlainTextEdit>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QVector>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QProgressBar;
class QPushButton;
class QSplitter;
class QTextBrowser;
class QToolButton;
class QVBoxLayout;

class AgentReviewManager;
class CopilotClient;
class KateCopilotPlugin;

namespace KTextEditor
{
class Document;
class MainWindow;
class View;
}

class ChatInputEdit : public QPlainTextEdit
{
    Q_OBJECT

public:
    explicit ChatInputEdit(QWidget *parent = nullptr);

Q_SIGNALS:
    void submitRequested();

protected:
    void keyPressEvent(QKeyEvent *event) override;
};

class ChatWidget : public QWidget
{
    Q_OBJECT

public:
    explicit ChatWidget(KateCopilotPlugin *plugin,
                        KTextEditor::MainWindow *mainWindow,
                        CopilotClient *client,
                        QWidget *parent = nullptr);

    void sendPromptWithSelection(const QString &prompt);
    void focusInputWithSelection();
    void refreshHeaderFromConfig();
    void refreshSelectionStatus();
    void setFullPageMode(bool fullPage);
    bool isFullPageMode() const { return m_fullPageMode; }
    QString currentSessionTitle() const { return m_currentSessionTitle; }

Q_SIGNALS:
    void inlineEditRequested();
    void fullPageToggleRequested();
    void sessionTitleChanged(const QString &title);

protected:
    void changeEvent(QEvent *event) override;
    void showEvent(QShowEvent *event) override;

public Q_SLOTS:
    void onBackendStatusChanged(bool online, const QString &message);

private Q_SLOTS:
    void onSendOrStop();
    void onClearChat();
    void onOpenSettings();
    void onExplainSelection();
    void onRefactorSelection();
    void onTogglePinSelection(bool pinned);
    void onAddContextMenu();
    void onActiveViewChanged(KTextEditor::View *view);
    void onQuickProviderChanged(int index);
    void onQuickModelChanged(const QString &model);
    void onQuickReasoningChanged(int index);
    void onModelsReceived(const QString &provider, const QStringList &models);
    void onModelInfoReceived(const QString &provider, const QString &model, int contextWindow);
    void onChatDelta(const QString &delta);
    void onAgentEditReceived(const AgentFileEdit &edit);
    void onChatFinished();
    void onChatError(const QString &error);
    void onAnchorClicked(const QUrl &url);
    void onToggleSessionsPanel(bool visible);
    void onNewSession();
    void onSessionItemClicked(QListWidgetItem *item);
    void onSessionContextMenu(const QPoint &pos);
    void onRenameSession(const QString &sessionId);
    void onDeleteSession(const QString &sessionId);
    void refreshSessionsList();

private:
    struct SelectionSnapshot {
        QPointer<KTextEditor::Document> doc;
        KTextEditor::Range range = KTextEditor::Range::invalid();
        QString text;
        QString filename;
        QString path;
        QString language;
        int startLine = 0;
        int endLine = 0;

        bool isValid() const { return !text.isEmpty(); }
    };

    struct ContextBadgeItem {
        QString kind; // "file" | "selection" | "agent" | "none"
        QString label;
    };

    struct ChatTurn {
        QString role; // "user" | "assistant" | "error"
        QString content;
        QVector<ContextBadgeItem> contextItems;
        QString modelLabel;
        QVector<KateCopilotSessions::StoredFileDiff> fileDiffs;
        QString cachedHtml;
        QStringList cachedCodeBlocks;
        QString cachedThemeName;
        int cachedStartBlockIndex = -1;
        int cachedCopiedBlockIndex = -1;
        bool expandThinking = false;
    };

    SelectionSnapshot captureLiveSelection() const;
    SelectionSnapshot effectiveSelection() const;
    QJsonObject buildEditorContext(QVector<ContextBadgeItem> *contextItemsOut = nullptr,
                                   SelectionSnapshot *usedSelectionOut = nullptr) const;
    void refreshContextChips();
    void updateContextFooter();
    int estimateUsedTokens() const;
    void requestActiveModelInfo();
    void registerTranscriptIcons();
    QString currentWorkspaceDir() const;
    void renderConversation(bool forceScrollBottom = false);
    void initStreamingInDocument();
    void flushStreamingDelta();
    void resetStreamingState();
    void startSmoothScrollToBottom();
    bool isCurrentlyThinking() const;
    void scheduleStreamingRender();
    void onEditorThemeChanged();
    KTextEditor::View *contextEditorView() const;
    QString activeEditorLanguage() const;
    void saveCurrentSession();
    void loadSessionById(const QString &sessionId);
    void syncWorkspaceSessions(bool allowAutoSwitch);
    void updateSessionTitleDisplay();
    void refreshAgentReviewStrip();
    void snapshotOpenDocsForAgent();
    void reconcileExternalAgentEdits();
    void applyCodeBlockWithDiffApproval(int index);
    void openCitedFile(const QString &relOrAbsPath, int lineOneBased);
    void openCitedFileDiff(const QString &relOrAbsPath, int turnIdx);
    void insertCodeBlock(int index, bool replaceSelection);
    void copyCodeBlock(int index);
    void setStreamingUi(bool streaming);
    void applyThemePolish();
    bool isDarkTheme() const;
    static QString formatSelectionSummary(const SelectionSnapshot &sel);

    KateCopilotPlugin *m_plugin = nullptr;
    KTextEditor::MainWindow *m_mainWindow = nullptr;
    CopilotClient *m_client = nullptr;
    QPointer<KTextEditor::View> m_trackedView;
    QPointer<KTextEditor::Document> m_trackedDoc;

    QLabel *m_statusLabel = nullptr;
    QComboBox *m_providerCombo = nullptr;
    QComboBox *m_modelCombo = nullptr;
    QString m_lastLoadedModelsProvider;
    bool m_updatingCombo = false;
    QCheckBox *m_chkAgentWrite = nullptr;
    QComboBox *m_reasoningCombo = nullptr;

    QFrame *m_agentReviewStrip = nullptr;
    QVBoxLayout *m_agentReviewLayout = nullptr;
    AgentReviewManager *m_agentReview = nullptr;
    QHash<QString, QString> m_preAgentDocSnapshots;
    QSet<QString> m_agentTurnReportedPaths;

    QFrame *m_composerFrame = nullptr;
    QWidget *m_contextBar = nullptr;
    bool m_includeActiveFile = true;
    bool m_includeSelection = true;
    bool m_repoAccess = true;
    QStringList m_attachedFilePaths;
    bool m_selectionPinned = false;
    SelectionSnapshot m_pinnedSelection;
    SelectionSnapshot m_lastSentSelection;
    QTimer m_selectionRefreshTimer;
    QTimer m_renderTimer;
    QTimer m_copyFeedbackTimer;
    int m_copiedBlockIndex = -1;
    QString m_lastContextSignature;
    bool m_applyingTheme = false;
    bool m_themeUpdateQueued = false;
    QString m_lastEditorThemeName;
    QColor m_lastWindowBg;

    QTextBrowser *m_transcript = nullptr;
    ChatInputEdit *m_input = nullptr;
    QPushButton *m_sendBtn = nullptr;
    QLabel *m_contextFooterLabel = nullptr;
    QProgressBar *m_contextProgress = nullptr;
    QTimer m_contextFooterTimer;
    int m_modelContextWindow = 0;
    QString m_lastModelInfoKey;

    QToolButton *m_sessionsBtn = nullptr;
    QToolButton *m_fullPageBtn = nullptr;
    QSplitter *m_bodySplitter = nullptr;
    QFrame *m_sessionsPanel = nullptr;
    QLabel *m_sessionsHeadingLabel = nullptr;
    QToolButton *m_allReposBtn = nullptr;
    QLineEdit *m_sessionFilterEdit = nullptr;
    QListWidget *m_sessionsList = nullptr;
    QLabel *m_sessionsEmptyLabel = nullptr;
    QWidget *m_chatPane = nullptr;
    QVBoxLayout *m_chatPaneLayout = nullptr;
    QLabel *m_sessionTitleLabel = nullptr;

    KateCopilotSessions::SessionStore m_sessionStore;
    QString m_currentSessionId;
    QString m_currentSessionTitle;
    QString m_currentSessionWorkspace;
    QString m_activeWorkspaceKey;
    qint64 m_currentSessionCreatedAt = 0;
    bool m_showAllReposSessions = false;
    bool m_fullPageMode = false;

    QVector<ChatTurn> m_history;
    QStringList m_codeBlocks;
    bool m_streaming = false;
    bool m_streamDocReady = false;
    int m_streamCommittedChars = 0;
    int m_streamLiveRow = -1;
    QString m_streamLastTailHtml;
    QTimer m_smoothScrollTimer;
    bool m_smoothScrollActive = false;
    bool m_programmaticScroll = false;
    QTimer m_thinkAnimTimer;
    int m_thinkAnimFrame = 0;
};
