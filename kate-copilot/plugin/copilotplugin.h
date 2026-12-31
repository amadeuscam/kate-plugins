#pragma once

#include "copilotconfig.h"
#include "copilotclient.h"

#include <KTextEditor/Cursor>
#include <KTextEditor/Plugin>
#include <KTextEditor/Range>
#include <KXMLGUIClient>
#include <QColor>
#include <QJsonObject>
#include <QPointer>
#include <QSet>
#include <QTimer>

class QAbstractItemModel;
class QAction;
class QEvent;
class QMenu;
class QTabWidget;
class QToolButton;
class QTreeView;
class QUrl;

class ChatWidget;
class CopilotClient;
class GhostTextProvider;
class InlineEditWidget;

namespace KTextEditor
{
class MainWindow;
class View;
}

class KateCopilotPlugin : public KTextEditor::Plugin
{
    Q_OBJECT

public:
    explicit KateCopilotPlugin(QObject *parent = nullptr, const QVariantList &args = {});
    ~KateCopilotPlugin() override;

    QObject *createView(KTextEditor::MainWindow *mainWindow) override;

    int configPages() const override { return 1; }
    KTextEditor::ConfigPage *configPage(int number, QWidget *parent) override;

    const CopilotConfig &config() const { return m_config; }
    CopilotClient *client() const { return m_client; }
    void applyConfig(const CopilotConfig &cfg);

Q_SIGNALS:
    void configChanged(const CopilotConfig &cfg);

private:
    CopilotConfig m_config;
    CopilotClient *m_client = nullptr;
};

class KateCopilotView : public QObject, public KXMLGUIClient
{
    Q_OBJECT

public:
    KateCopilotView(KateCopilotPlugin *plugin, KTextEditor::MainWindow *mainWindow);
    ~KateCopilotView() override;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private Q_SLOTS:
    void onViewCreated(KTextEditor::View *view);
    void onViewChanged(KTextEditor::View *view);
    void onConfigChanged(const CopilotConfig &cfg);
    void onBackendStatusChanged(bool online, const QString &message);
    void onUsageUpdated(const QJsonObject &usage);
    void showStatusMenu();
    void onDebounceTimeout();
    void onCompletionsReady(int requestId, const QStringList &completions);
    void onCompletionItemsReady(int requestId, const QList<CompletionItem> &items);
    void onCompletionError(int requestId, const QString &error);
    void triggerCompletionNow();
    void acceptCompletionAction();
    void nextSuggestionAction();
    void previousSuggestionAction();
    void toggleGhostCompletion(bool enabled);
    void askCopilotAboutSelection();
    void openChatPanel();
    void toggleFullPageChat();
    void openInlineEdit();
    void fixCurrentDiagnosticWithAI();
    void onContextMenuAboutToShow(KTextEditor::View *view, QMenu *menu);

private:
    struct DiagnosticEntry {
        int line = -1;
        KTextEditor::Range range = KTextEditor::Range::invalid();
        int severity = 0;
        QString message;
    };

    void attachToView(KTextEditor::View *view);
    void detachFromView(KTextEditor::View *view);
    void setupStatusBarWidget();
    void setupDiagnosticsFixHook();
    void enhanceDiagnosticsFixMenu(QMenu *menu);
    QList<DiagnosticEntry> readDiagnosticsForDocument(const QUrl &url) const;
    DiagnosticEntry findDiagnosticForAction(KTextEditor::View *view, bool preferHintOrTree = true) const;
    void fixDiagnosticWithAI(KTextEditor::View *view, const DiagnosticEntry &diag);
    void explainDiagnosticInChat(KTextEditor::View *view, const DiagnosticEntry &diag);
    void applyModernSidebarIcons();
    void enhanceTerminalPanel();
    void updateStatusBarDisplay(bool busy = false);
    void openChatInFullPage();
    void dockChatToSidebar(bool showSidebar);
    void reattachChatToSidebar(bool showSidebar);
    void updateFullPageTabTitle(const QString &sessionTitle);
    void scheduleCompletionFor(KTextEditor::View *view);
    void sendCompletionRequest(bool manual);
    void clearGhostAndPending();
    static QString detectWorkspaceDir(const QString &filePath);

    KateCopilotPlugin *m_plugin = nullptr;
    KTextEditor::MainWindow *m_mainWindow = nullptr;
    QPointer<QWidget> m_toolView;
    QPointer<QWidget> m_sidebarPlaceholder;
    QPointer<QWidget> m_fullPageHost;
    QPointer<ChatWidget> m_chatWidget;
    bool m_destroying = false;
    GhostTextProvider *m_ghostProvider = nullptr;
    QPointer<InlineEditWidget> m_inlineEdit;

    QSet<KTextEditor::View *> m_attachedViews;
    QPointer<KTextEditor::View> m_pendingView;
    KTextEditor::Cursor m_pendingCursor = KTextEditor::Cursor::invalid();
    int m_pendingRequestId = -1;
    bool m_suppressNextTextChange = false;
    QTimer m_debounceTimer;
    QTimer m_usageRefreshTimer;
    QPointer<QToolButton> m_statusButton;
    QString m_lastStatusStyle;
    QPointer<QTabWidget> m_terminalTabs;
    bool m_terminalTriggersHooked = false;
    QPointer<QObject> m_diagnosticsView;
    QPointer<QTreeView> m_diagnosticsTree;
    QPointer<QAbstractItemModel> m_diagnosticsModel;
    QPointer<QObject> m_diagMenuFilter;
    QJsonObject m_lastUsage;
    bool m_backendOnline = false;

    QAction *m_toggleGhostAction = nullptr;
};
