#pragma once

#include "copilotconfig.h"

#include <KTextEditor/Cursor>
#include <KTextEditor/Plugin>
#include <KXMLGUIClient>
#include <QColor>
#include <QJsonObject>
#include <QPointer>
#include <QSet>
#include <QTimer>

class QAction;
class QEvent;
class QMenu;
class QTabWidget;
class QToolButton;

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
    void onCompletionError(int requestId, const QString &error);
    void triggerCompletionNow();
    void acceptCompletionAction();
    void nextSuggestionAction();
    void previousSuggestionAction();
    void toggleGhostCompletion(bool enabled);
    void askCopilotAboutSelection();
    void openChatPanel();
    void openInlineEdit();
    void onContextMenuAboutToShow(KTextEditor::View *view, QMenu *menu);

private:
    void attachToView(KTextEditor::View *view);
    void detachFromView(KTextEditor::View *view);
    void setupStatusBarWidget();
    void applyModernSidebarIcons();
    void enhanceTerminalPanel();
    void updateStatusBarDisplay(bool busy = false);
    void scheduleCompletionFor(KTextEditor::View *view);
    void sendCompletionRequest(bool manual);
    void clearGhostAndPending();
    static QString detectWorkspaceDir(const QString &filePath);

    KateCopilotPlugin *m_plugin = nullptr;
    KTextEditor::MainWindow *m_mainWindow = nullptr;
    QPointer<QWidget> m_toolView;
    ChatWidget *m_chatWidget = nullptr;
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
    QJsonObject m_lastUsage;
    bool m_backendOnline = false;

    QAction *m_toggleGhostAction = nullptr;
};
