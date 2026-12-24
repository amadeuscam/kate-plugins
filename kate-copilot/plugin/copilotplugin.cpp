#include "copilotplugin.h"

#include "chatwidget.h"
#include "configpage.h"
#include "copilotclient.h"
#include "ghosttextprovider.h"
#include "inlineeditwidget.h"

#include <KActionCollection>
#include <KPluginFactory>
#include <KTextEditor/Document>
#include <KTextEditor/MainWindow>
#include <KTextEditor/Range>
#include <KTextEditor/View>
#include <KXMLGUIFactory>
#include <QAbstractButton>
#include <QAbstractItemModel>
#include <QAbstractProxyModel>
#include <QAction>
#include <QApplication>
#include <QBoxLayout>
#include <QCursor>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QIcon>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMainWindow>
#include <QMenu>
#include <QScreen>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTextEdit>
#include <QToolButton>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>

K_PLUGIN_FACTORY_WITH_JSON(KateCopilotPluginFactory, "katecopilotplugin.json", registerPlugin<KateCopilotPlugin>();)

KateCopilotPlugin::KateCopilotPlugin(QObject *parent, const QVariantList &)
    : KTextEditor::Plugin(parent)
{
    m_config = CopilotConfig::load();
    m_client = new CopilotClient(this);
    m_client->setConfig(m_config);
    m_client->checkHealthAndAutoStart();
}

KateCopilotPlugin::~KateCopilotPlugin() = default;

QObject *KateCopilotPlugin::createView(KTextEditor::MainWindow *mainWindow)
{
    return new KateCopilotView(this, mainWindow);
}

KTextEditor::ConfigPage *KateCopilotPlugin::configPage(int number, QWidget *parent)
{
    if (number == 0) {
        return new CopilotConfigPage(this, parent);
    }
    return nullptr;
}

void KateCopilotPlugin::applyConfig(const CopilotConfig &cfg)
{
    m_config = cfg;
    m_config.save();
    if (m_client) {
        m_client->setConfig(cfg);
    }
    Q_EMIT configChanged(cfg);
}

// ============================================================================
// KateCopilotView
// ============================================================================

KateCopilotView::KateCopilotView(KateCopilotPlugin *plugin, KTextEditor::MainWindow *mainWindow)
    : QObject(mainWindow)
    , m_plugin(plugin)
    , m_mainWindow(mainWindow)
{
    m_ghostProvider = new GhostTextProvider(this);
    connect(m_ghostProvider, &GhostTextProvider::suggestionAccepted, this, [this]() {
        m_suppressNextTextChange = false;
        if (m_plugin && m_plugin->client()) {
            m_plugin->client()->reportCompletionAccepted();
        }
    });

    // Create dockable Chat toolview on the right side of Kate
    m_toolView = m_mainWindow->createToolView(m_plugin,
                                              QStringLiteral("kate_copilot_chat"),
                                              KTextEditor::MainWindow::Right,
                                              QIcon(QStringLiteral(":/icons/kate-copilot.svg")),
                                              QStringLiteral("Copilot"));
    if (m_toolView) {
        m_chatWidget = new ChatWidget(m_plugin, m_mainWindow, m_plugin->client(), m_toolView);
        connect(m_chatWidget, &ChatWidget::inlineEditRequested, this, &KateCopilotView::openInlineEdit);
        if (m_toolView->layout()) {
            m_toolView->layout()->addWidget(m_chatWidget);
        } else {
            auto *layout = new QVBoxLayout(m_toolView);
            layout->setContentsMargins(0, 0, 0, 0);
            layout->addWidget(m_chatWidget);
        }
    }

    // Register Kate actions / keyboard shortcuts
    auto *triggerAction = actionCollection()->addAction(QStringLiteral("copilot_trigger_completion"));
    triggerAction->setText(QStringLiteral("Kate Copilot: Sugerir autocompletado (Ghost Text)"));
    actionCollection()->setDefaultShortcut(triggerAction, QKeySequence(Qt::ALT | Qt::Key_Backslash));
    connect(triggerAction, &QAction::triggered, this, &KateCopilotView::triggerCompletionNow);

    auto *acceptAction = actionCollection()->addAction(QStringLiteral("copilot_accept_completion"));
    acceptAction->setText(QStringLiteral("Kate Copilot: Aceptar sugerencia"));
    connect(acceptAction, &QAction::triggered, this, &KateCopilotView::acceptCompletionAction);

    auto *nextAction = actionCollection()->addAction(QStringLiteral("copilot_next_suggestion"));
    nextAction->setText(QStringLiteral("Kate Copilot: Siguiente sugerencia"));
    actionCollection()->setDefaultShortcut(nextAction, QKeySequence(Qt::ALT | Qt::Key_BracketRight));
    connect(nextAction, &QAction::triggered, this, &KateCopilotView::nextSuggestionAction);

    auto *prevAction = actionCollection()->addAction(QStringLiteral("copilot_prev_suggestion"));
    prevAction->setText(QStringLiteral("Kate Copilot: Sugerencia anterior"));
    actionCollection()->setDefaultShortcut(prevAction, QKeySequence(Qt::ALT | Qt::Key_BracketLeft));
    connect(prevAction, &QAction::triggered, this, &KateCopilotView::previousSuggestionAction);

    m_toggleGhostAction = actionCollection()->addAction(QStringLiteral("copilot_toggle_ghost"));
    m_toggleGhostAction->setText(QStringLiteral("Kate Copilot: Autocompletado automático (Ghost Text)"));
    m_toggleGhostAction->setCheckable(true);
    m_toggleGhostAction->setChecked(m_plugin->config().completionEnabled);
    connect(m_toggleGhostAction, &QAction::toggled, this, &KateCopilotView::toggleGhostCompletion);

    auto *askSelAction = actionCollection()->addAction(QStringLiteral("copilot_ask_selection"));
    askSelAction->setText(QStringLiteral("Kate Copilot: Preguntar sobre la selección"));
    actionCollection()->setDefaultShortcut(askSelAction, QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_C));
    connect(askSelAction, &QAction::triggered, this, &KateCopilotView::askCopilotAboutSelection);

    auto *inlineEditAction = actionCollection()->addAction(QStringLiteral("copilot_inline_edit"));
    inlineEditAction->setText(QStringLiteral("Kate Copilot: Edición inline (Inline Edit)"));
    actionCollection()->setDefaultShortcut(inlineEditAction, QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_I));
    connect(inlineEditAction, &QAction::triggered, this, &KateCopilotView::openInlineEdit);

    auto *fixDiagAction = actionCollection()->addAction(QStringLiteral("copilot_fix_diagnostic"));
    fixDiagAction->setText(QStringLiteral("Kate Copilot: Fix with AI (corregir diagnóstico)"));
    actionCollection()->setDefaultShortcut(fixDiagAction, QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Period));
    connect(fixDiagAction, &QAction::triggered, this, &KateCopilotView::fixCurrentDiagnosticWithAI);

    auto *openChatAction = actionCollection()->addAction(QStringLiteral("copilot_open_chat"));
    openChatAction->setText(QStringLiteral("Kate Copilot: Abrir panel de chat"));
    actionCollection()->setDefaultShortcut(openChatAction, QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_K));
    connect(openChatAction, &QAction::triggered, this, &KateCopilotView::openChatPanel);

    if (m_mainWindow->guiFactory()) {
        m_mainWindow->guiFactory()->addClient(this);
    }

    // Debounce timer for inline ghost completions
    m_debounceTimer.setSingleShot(true);
    m_debounceTimer.setInterval(m_plugin->config().debounceMs);
    connect(&m_debounceTimer, &QTimer::timeout, this, &KateCopilotView::onDebounceTimeout);

    connect(m_plugin, &KateCopilotPlugin::configChanged, this, &KateCopilotView::onConfigChanged);
    connect(m_plugin->client(), &CopilotClient::backendStatusChanged, this, &KateCopilotView::onBackendStatusChanged);
    connect(m_plugin->client(), &CopilotClient::usageUpdated, this, &KateCopilotView::onUsageUpdated);
    connect(m_plugin->client(), &CopilotClient::completionItemsReady, this, &KateCopilotView::onCompletionItemsReady);
    connect(m_plugin->client(), &CopilotClient::completionError, this, &KateCopilotView::onCompletionError);
    connect(m_plugin->client(), &CopilotClient::chatFinished, this, [this]() {
        updateStatusBarDisplay(false);
        if (m_plugin && m_plugin->client()) {
            m_plugin->client()->fetchUsage(true);
        }
    });
    connect(m_plugin->client(), &CopilotClient::inlineEditFinished, this, [this](const QString &) {
        updateStatusBarDisplay(false);
        if (m_plugin && m_plugin->client()) {
            m_plugin->client()->fetchUsage(true);
        }
    });

    connect(m_mainWindow, &KTextEditor::MainWindow::viewCreated, this, &KateCopilotView::onViewCreated);
    connect(m_mainWindow, &KTextEditor::MainWindow::viewChanged, this, &KateCopilotView::onViewChanged);

    // Attach to all currently open views
    const auto existingViews = m_mainWindow->views();
    for (KTextEditor::View *v : existingViews) {
        attachToView(v);
    }

    setupStatusBarWidget();
    setupDiagnosticsFixHook();
    QTimer::singleShot(250, this, &KateCopilotView::applyModernSidebarIcons);
    QTimer::singleShot(400, this, &KateCopilotView::setupDiagnosticsFixHook);
    QTimer::singleShot(1500, this, &KateCopilotView::applyModernSidebarIcons);
    QTimer::singleShot(1600, this, &KateCopilotView::setupDiagnosticsFixHook);
    QTimer::singleShot(350, this, &KateCopilotView::enhanceTerminalPanel);
    QTimer::singleShot(1800, this, &KateCopilotView::enhanceTerminalPanel);
    m_usageRefreshTimer.setInterval(5 * 60 * 1000); // refresh Copilot quota every 5 min
    connect(&m_usageRefreshTimer, &QTimer::timeout, this, [this]() {
        if (m_plugin && m_plugin->client() && m_plugin->client()->isBackendOnline()) {
            m_plugin->client()->fetchUsage(true);
        }
    });
    m_usageRefreshTimer.start();
    if (m_plugin->client()->isBackendOnline()) {
        m_backendOnline = true;
        m_plugin->client()->fetchUsage(true);
    }
}

KateCopilotView::~KateCopilotView()
{
    m_debounceTimer.stop();
    m_usageRefreshTimer.stop();
    if (m_diagMenuFilter && qApp) {
        qApp->removeEventFilter(m_diagMenuFilter);
        delete m_diagMenuFilter.data();
    }
    if (m_inlineEdit) {
        m_inlineEdit->closePanel(false);
        delete m_inlineEdit.data();
    }
    if (m_ghostProvider) {
        m_ghostProvider->clear();
    }
    const auto viewsCopy = m_attachedViews;
    for (KTextEditor::View *v : viewsCopy) {
        detachFromView(v);
    }
    if (m_terminalTabs && m_terminalTabs->tabBar()) {
        m_terminalTabs->tabBar()->removeEventFilter(this);
    }
    if (m_mainWindow && m_mainWindow->guiFactory()) {
        m_mainWindow->guiFactory()->removeClient(this);
    }
    delete m_statusButton.data();
    delete m_toolView.data();
}

void KateCopilotView::setupStatusBarWidget()
{
    if (!m_mainWindow || !m_mainWindow->window()) {
        return;
    }
    m_statusButton = new QToolButton(m_mainWindow->window());
    m_statusButton->setObjectName(QStringLiteral("kateCopilotStatusButton"));
    m_statusButton->setAutoRaise(true);
    m_statusButton->setFocusPolicy(Qt::NoFocus);
    m_statusButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_statusButton->setText(QStringLiteral("✦ AI"));
    m_statusButton->setFixedHeight(m_statusButton->sizeHint().height());
    m_statusButton->setToolTip(QStringLiteral("Kate Copilot — clic para ver uso de IA y opciones"));
    connect(m_statusButton, &QToolButton::clicked, this, &KateCopilotView::showStatusMenu);

    bool inserted = false;
    if (m_mainWindow->parent()) {
        inserted = QMetaObject::invokeMethod(m_mainWindow->parent(),
                                             "insertWidgetInStatusbar",
                                             Qt::DirectConnection,
                                             Q_ARG(QWidget *, m_statusButton.data()));
    }
    if (!inserted) {
        if (QWidget *sb = m_mainWindow->window()->findChild<QWidget *>(QStringLiteral("KateStatusBar"))) {
            if (auto *box = qobject_cast<QBoxLayout *>(sb->layout())) {
                box->insertWidget(0, m_statusButton);
                inserted = true;
            }
        }
    }
    if (!inserted) {
        if (auto *qm = qobject_cast<QMainWindow *>(m_mainWindow->window())) {
            if (qm->statusBar()) {
                qm->statusBar()->addPermanentWidget(m_statusButton);
                inserted = true;
            }
        }
    }
    if (inserted) {
        m_statusButton->show();
        updateStatusBarDisplay(false);
    } else {
        m_statusButton->hide();
    }
}

void KateCopilotView::onBackendStatusChanged(bool online, const QString &)
{
    m_backendOnline = online;
    updateStatusBarDisplay(false);
    if (online && m_plugin && m_plugin->client()) {
        m_plugin->client()->fetchUsage(true);
    }
}

void KateCopilotView::onUsageUpdated(const QJsonObject &usage)
{
    m_lastUsage = usage;
    updateStatusBarDisplay(false);
}

void KateCopilotView::updateStatusBarDisplay(bool busy)
{
    if (!m_statusButton) {
        return;
    }
    const CopilotConfig &cfg = m_plugin->config();
    const QJsonObject session = m_lastUsage.value(QStringLiteral("session")).toObject();
    const QJsonObject quota = m_lastUsage.value(QStringLiteral("copilot_quota")).toObject();

    const int compReq = session.value(QStringLiteral("completions_requested")).toInt();
    const int compAcc = session.value(QStringLiteral("completions_accepted")).toInt();
    const int chatReq = session.value(QStringLiteral("chat_requests")).toInt();
    const int totalTok = session.value(QStringLiteral("total_tokens")).toInt();
    const int totalReq = compReq + chatReq;

    auto fmtTokens = [](int n) -> QString {
        if (n >= 1000000) {
            return QStringLiteral("%1M").arg(QString::number(n / 1000000.0, 'f', 1));
        }
        if (n >= 1000) {
            return QStringLiteral("%1k").arg(QString::number(n / 1000.0, 'f', 1));
        }
        return QString::number(n);
    };

    QString labelText;
    QString style;
    const QString iconPrefix = busy ? QStringLiteral("⟳ ") : (cfg.completionEnabled ? QStringLiteral("✦ ") : QStringLiteral("◇ "));

    if (!m_backendOnline) {
        labelText = QStringLiteral("◇ AI: offline");
    } else if (quota.value(QStringLiteral("available")).toBool()) {
        if (quota.value(QStringLiteral("unlimited")).toBool()) {
            labelText = iconPrefix + QStringLiteral("Copilot: ∞");
        } else {
            const double pctUsed = quota.value(QStringLiteral("percent_used")).toDouble(0.0);
            labelText = iconPrefix + QStringLiteral("AI: %1%").arg(QString::number(pctUsed, 'f', 0));
            if (pctUsed >= 90.0) {
                style = QStringLiteral("QToolButton { color: #e74c3c; font-weight: bold; }");
            } else if (pctUsed >= 75.0) {
                style = QStringLiteral("QToolButton { color: #f39c12; }");
            }
        }
    } else if (totalReq > 0) {
        labelText = iconPrefix + QStringLiteral("AI: %1 req · %2 tok").arg(totalReq).arg(fmtTokens(totalTok));
    } else {
        const QString provLabel = (cfg.chatProvider == QStringLiteral("github-copilot") || cfg.completionProvider == QStringLiteral("github-copilot"))
            ? QStringLiteral("Copilot")
            : QStringLiteral("AI");
        labelText = iconPrefix + provLabel;
    }

    if (m_statusButton->text() != labelText) {
        m_statusButton->setText(labelText);
    }
    if (m_lastStatusStyle != style) {
        m_lastStatusStyle = style;
        m_statusButton->setStyleSheet(style);
    }

    // Rich tooltip
    QStringList tip;
    tip << QStringLiteral("<b>Kate Copilot — AI Usage</b>");
    tip << QStringLiteral("Ghost Text: %1 (%2 · %3)")
               .arg(cfg.completionEnabled ? QStringLiteral("activo") : QStringLiteral("pausado"),
                    cfg.completionProvider,
                    cfg.completionModel);
    tip << QStringLiteral("Chat: %1 · %2").arg(cfg.chatProvider, cfg.chatModel);

    if (quota.value(QStringLiteral("available")).toBool()) {
        const QString plan = quota.value(QStringLiteral("plan")).toString();
        if (!plan.isEmpty()) {
            tip << QStringLiteral("<br/><b>Plan GitHub Copilot:</b> %1").arg(plan.toHtmlEscaped());
        } else {
            tip << QStringLiteral("<br/><b>Cuota de GitHub Copilot:</b>");
        }
        const QJsonObject buckets = quota.value(QStringLiteral("buckets")).toObject();
        const QList<QPair<QString, QString>> names = {
            {QStringLiteral("premium"), QStringLiteral("Premium")},
            {QStringLiteral("chat"), QStringLiteral("Chat")},
            {QStringLiteral("completions"), QStringLiteral("Completions")},
        };
        for (const auto &pair : names) {
            if (!buckets.contains(pair.first)) {
                continue;
            }
            const QJsonObject b = buckets.value(pair.first).toObject();
            if (b.value(QStringLiteral("unlimited")).toBool()) {
                tip << QStringLiteral("• %1: ilimitado").arg(pair.second);
            } else {
                const double usedPct = b.value(QStringLiteral("percent_used")).toDouble();
                const double remPct = b.value(QStringLiteral("percent_remaining")).toDouble();
                const QJsonValue usedVal = b.value(QStringLiteral("used"));
                const QJsonValue entVal = b.value(QStringLiteral("entitlement"));
                if (!usedVal.isNull() && !entVal.isNull()) {
                    tip << QStringLiteral("• %1: %2% usado (%3/%4 · %5% restante)")
                               .arg(pair.second)
                               .arg(QString::number(usedPct, 'f', 1))
                               .arg(usedVal.toInt())
                               .arg(entVal.toInt())
                               .arg(QString::number(remPct, 'f', 1));
                } else {
                    tip << QStringLiteral("• %1: %2% usado (%3% restante)")
                               .arg(pair.second)
                               .arg(QString::number(usedPct, 'f', 1))
                               .arg(QString::number(remPct, 'f', 1));
                }
            }
        }
        const QString resetDate = quota.value(QStringLiteral("reset_date")).toString();
        if (!resetDate.isEmpty()) {
            tip << QStringLiteral("Reinicio de cuota: %1").arg(resetDate.toHtmlEscaped());
        }
    }

    tip << QStringLiteral("<br/><b>Esta sesión:</b>");
    tip << QStringLiteral("• Sugerencias: %1 aceptadas / %2 solicitadas").arg(compAcc).arg(compReq);
    tip << QStringLiteral("• Mensajes de chat: %1 · ~%2 tokens").arg(chatReq).arg(fmtTokens(totalTok));
    tip << QStringLiteral("<i>Clic para ver opciones o actualizar cuota</i>");

    m_statusButton->setToolTip(tip.join(QStringLiteral("<br/>")));
}

void KateCopilotView::showStatusMenu()
{
    if (!m_statusButton) {
        return;
    }
    QMenu menu(m_statusButton);

    const QJsonObject quota = m_lastUsage.value(QStringLiteral("copilot_quota")).toObject();
    const QJsonObject session = m_lastUsage.value(QStringLiteral("session")).toObject();

    if (quota.value(QStringLiteral("available")).toBool()) {
        const QString header = quota.value(QStringLiteral("unlimited")).toBool()
            ? QStringLiteral("GitHub Copilot: Cuota ilimitada")
            : QStringLiteral("GitHub Copilot: %1% usado (%2% restante)")
                  .arg(QString::number(quota.value(QStringLiteral("percent_used")).toDouble(), 'f', 1))
                  .arg(QString::number(quota.value(QStringLiteral("percent_remaining")).toDouble(), 'f', 1));
        QAction *hdrAct = menu.addAction(header);
        hdrAct->setEnabled(false);
    }

    QAction *sessAct = menu.addAction(
        QStringLiteral("Sesión: %1/%2 ghost · %3 chats · ~%4 tok")
            .arg(session.value(QStringLiteral("completions_accepted")).toInt())
            .arg(session.value(QStringLiteral("completions_requested")).toInt())
            .arg(session.value(QStringLiteral("chat_requests")).toInt())
            .arg(session.value(QStringLiteral("total_tokens")).toInt()));
    sessAct->setEnabled(false);

    menu.addSeparator();

    QAction *refreshAct = menu.addAction(QIcon::fromTheme(QStringLiteral("view-refresh")), QStringLiteral("Actualizar cuota / uso ahora"));
    connect(refreshAct, &QAction::triggered, this, [this]() {
        updateStatusBarDisplay(true);
        if (m_plugin && m_plugin->client()) {
            m_plugin->client()->fetchUsage(true);
        }
    });

    if (m_toggleGhostAction) {
        menu.addAction(m_toggleGhostAction);
    }

    QAction *inlineAct = menu.addAction(QIcon(QStringLiteral(":/icons/kate-copilot-inline.svg")), QStringLiteral("Edición inline (Ctrl+Alt+I)"));
    connect(inlineAct, &QAction::triggered, this, &KateCopilotView::openInlineEdit);

    QAction *chatAct = menu.addAction(QIcon(QStringLiteral(":/icons/kate-copilot-chat.svg")), QStringLiteral("Abrir panel de Chat"));
    connect(chatAct, &QAction::triggered, this, &KateCopilotView::openChatPanel);

    QAction *cfgAct = menu.addAction(QIcon::fromTheme(QStringLiteral("configure")), QStringLiteral("Configurar Kate Copilot…"));
    connect(cfgAct, &QAction::triggered, this, [this]() {
        if (m_mainWindow && m_plugin) {
            m_mainWindow->showPluginConfigPage(m_plugin, 0);
        }
    });

    menu.exec(m_statusButton->mapToGlobal(QPoint(0, -menu.sizeHint().height())));
}

QString KateCopilotView::detectWorkspaceDir(const QString &filePath)
{
    if (filePath.isEmpty()) {
        return QString();
    }
    QDir dir = QFileInfo(filePath).absoluteDir();
    const QString fallback = dir.absolutePath();
    for (int depth = 0; depth < 8; ++depth) {
        if (dir.exists(QStringLiteral(".git"))
            || dir.exists(QStringLiteral("CMakeLists.txt"))
            || dir.exists(QStringLiteral("package.json"))
            || dir.exists(QStringLiteral("pyproject.toml"))
            || dir.exists(QStringLiteral("Cargo.toml"))) {
            return dir.absolutePath();
        }
        if (!dir.cdUp()) {
            break;
        }
    }
    return fallback;
}

void KateCopilotView::attachToView(KTextEditor::View *view)
{
    if (!view || m_attachedViews.contains(view)) {
        return;
    }
    m_attachedViews.insert(view);
    view->registerInlineNoteProvider(m_ghostProvider);
    view->installEventFilter(this);
    if (QWidget *proxy = view->focusProxy()) {
        proxy->installEventFilter(this);
    }

    connect(view, &QObject::destroyed, this, [this, view]() {
        m_attachedViews.remove(view);
        if (m_pendingView == view) {
            clearGhostAndPending();
        }
    });

    connect(view, &KTextEditor::View::cursorPositionChanged, this, [this](KTextEditor::View *v, const KTextEditor::Cursor &newPos) {
        if (m_ghostProvider->hasSuggestion() && !m_ghostProvider->hasSuggestionAt(v, newPos)) {
            m_ghostProvider->clear();
        }
    });

    connect(view, &KTextEditor::View::displayRangeChanged, this, [this](KTextEditor::View *v) {
        if (m_ghostProvider) {
            m_ghostProvider->onViewScrolled(v);
        }
    });

    connect(view, &KTextEditor::View::contextMenuAboutToShow, this, &KateCopilotView::onContextMenuAboutToShow);

    if (KTextEditor::Document *doc = view->document()) {
        QPointer<KateCopilotView> self(this);
        QPointer<KTextEditor::View> safeView(view);
        connect(doc, &KTextEditor::Document::textInserted, view, [self, safeView](KTextEditor::Document *, const KTextEditor::Cursor &, const QString &text) {
            if (!self || !safeView || self->m_suppressNextTextChange || self->m_ghostProvider->isAccepting()) {
                return;
            }
            if (self->m_mainWindow->activeView() != safeView.data()) {
                return;
            }
            // If user typed the exact prefix of current ghost text, trim seamlessly (preserving replace range).
            if (self->m_ghostProvider->hasSuggestion() && self->m_ghostProvider->targetView() == safeView.data()) {
                if (self->m_ghostProvider->advanceByTypedText(safeView.data(), safeView->cursorPosition(), text)) {
                    return;
                }
            }
            self->m_ghostProvider->clear();
            if (self->m_plugin->config().completionEnabled && !text.isEmpty()) {
                self->scheduleCompletionFor(safeView.data());
            }
        });

        connect(doc, &KTextEditor::Document::textRemoved, view, [self, safeView](KTextEditor::Document *, const KTextEditor::Range &, const QString &) {
            if (self && safeView && self->m_mainWindow->activeView() == safeView.data() && !self->m_ghostProvider->isAccepting()) {
                self->clearGhostAndPending();
            }
        });
    }
}

void KateCopilotView::detachFromView(KTextEditor::View *view)
{
    if (!view || !m_attachedViews.contains(view)) {
        return;
    }
    m_attachedViews.remove(view);
    if (m_ghostProvider && m_ghostProvider->targetView() == view) {
        m_ghostProvider->clear();
    }
    view->unregisterInlineNoteProvider(m_ghostProvider);
    view->removeEventFilter(this);
    if (QWidget *proxy = view->focusProxy()) {
        proxy->removeEventFilter(this);
    }
}

void KateCopilotView::onViewCreated(KTextEditor::View *view)
{
    attachToView(view);
}

void KateCopilotView::onViewChanged(KTextEditor::View *view)
{
    clearGhostAndPending();
    if (m_inlineEdit && m_inlineEdit->isVisible() && !m_inlineEdit->isActiveForView(view)) {
        m_inlineEdit->closePanel(false);
    }
    if (view) {
        attachToView(view);
    }
}

void KateCopilotView::onConfigChanged(const CopilotConfig &cfg)
{
    m_debounceTimer.setInterval(cfg.debounceMs);
    if (m_toggleGhostAction) {
        m_toggleGhostAction->setChecked(cfg.completionEnabled);
    }
    if (!cfg.completionEnabled) {
        clearGhostAndPending();
    }
    if (m_chatWidget) {
        m_chatWidget->refreshHeaderFromConfig();
    }
    if (cfg.modernSidebarIcons) {
        applyModernSidebarIcons();
        enhanceTerminalPanel();
    }
    updateStatusBarDisplay(false);
    if (m_plugin && m_plugin->client() && m_plugin->client()->isBackendOnline()) {
        m_plugin->client()->fetchUsage(true);
    }
}

void KateCopilotView::scheduleCompletionFor(KTextEditor::View *view)
{
    if (!view || !view->document() || view->selection()) {
        return;
    }
    m_pendingView = view;
    m_pendingCursor = view->cursorPosition();
    m_debounceTimer.start(m_plugin->config().debounceMs);
}

void KateCopilotView::clearGhostAndPending()
{
    m_debounceTimer.stop();
    m_pendingRequestId = -1;
    m_pendingView = nullptr;
    m_pendingCursor = KTextEditor::Cursor::invalid();
    if (m_ghostProvider) {
        m_ghostProvider->clear();
    }
    if (m_plugin && m_plugin->client()) {
        m_plugin->client()->cancelCompletion();
    }
}

void KateCopilotView::onDebounceTimeout()
{
    sendCompletionRequest(false);
}

void KateCopilotView::sendCompletionRequest(bool manual)
{
    KTextEditor::View *view = m_pendingView.data();
    if (!view || view != m_mainWindow->activeView() || !view->document() || view->selection()) {
        return;
    }
    KTextEditor::Document *doc = view->document();
    const KTextEditor::Cursor cur = view->cursorPosition();
    m_pendingCursor = cur;

    const int totalLines = qMax(1, doc->lines());
    const int startLine = qMax(0, cur.line() - 250);
    const int endLine = qMin(totalLines - 1, cur.line() + 100);

    CompletionPayload req;
    req.prefix = doc->text(KTextEditor::Range(KTextEditor::Cursor(startLine, 0), cur));
    const KTextEditor::Cursor suffixEnd(endLine, doc->lineLength(endLine));
    req.suffix = doc->text(KTextEditor::Range(cur, suffixEnd));

    // Include top-of-file imports / headers when cursor is deep in the file
    if (startLine > 0) {
        const int headerEnd = qMin(119, startLine - 1);
        req.headerText = doc->text(KTextEditor::Range(KTextEditor::Cursor(0, 0),
                                                      KTextEditor::Cursor(headerEnd, doc->lineLength(headerEnd))));
    }

    // Full text (capped at ~200 KB) for GitHub Copilot LSP exact synchronization
    const QString fullText = doc->text();
    req.fullText = fullText.size() <= 200000 ? fullText : (req.headerText + QLatin1Char('\n') + req.prefix + req.suffix);

    req.language = doc->highlightingMode();
    req.filename = doc->documentName();
    req.filePath = doc->url().toLocalFile();
    req.workspaceDir = detectWorkspaceDir(req.filePath);
    req.cursorLine = cur.line();
    req.cursorCol = cur.column();
    req.tabSize = doc->configValue(QStringLiteral("tab-width")).toInt();
    if (req.tabSize <= 0) {
        req.tabSize = 4;
    }
    req.insertSpaces = doc->configValue(QStringLiteral("replace-tabs")).toBool();
    req.triggerKind = manual ? 1 : 2;

    if (req.prefix.trimmed().isEmpty() && req.suffix.trimmed().isEmpty() && !manual) {
        return;
    }

    // Gather up to 4 related open documents (prioritizing same stem like foo.h / foo.cpp, and same language)
    struct NeighborCandidate {
        KTextEditor::Document *doc;
        int score;
    };
    QList<NeighborCandidate> neighbors;
    QSet<KTextEditor::Document *> seen;
    seen.insert(doc);
    const QString activeStem = QFileInfo(req.filename).completeBaseName().toLower();
    const QString activeLang = req.language.toLower();

    const auto allViews = m_mainWindow->views();
    for (KTextEditor::View *v : allViews) {
        KTextEditor::Document *d = v ? v->document() : nullptr;
        if (!d || seen.contains(d)) {
            continue;
        }
        seen.insert(d);
        int score = 0;
        if (!activeStem.isEmpty() && QFileInfo(d->documentName()).completeBaseName().toLower() == activeStem) {
            score += 100;
        }
        if (!activeLang.isEmpty() && d->highlightingMode().toLower() == activeLang) {
            score += 30;
        }
        neighbors.append({d, score});
    }
    std::stable_sort(neighbors.begin(), neighbors.end(), [](const NeighborCandidate &a, const NeighborCandidate &b) {
        return a.score > b.score;
    });

    for (int i = 0; i < qMin(4, static_cast<int>(neighbors.size())); ++i) {
        KTextEditor::Document *nd = neighbors.at(i).doc;
        QJsonObject obj;
        obj.insert(QStringLiteral("filename"), nd->documentName());
        obj.insert(QStringLiteral("path"), nd->url().toLocalFile());
        obj.insert(QStringLiteral("language"), nd->highlightingMode());
        obj.insert(QStringLiteral("content"), nd->text().left(16000));
        req.extraFiles.append(obj);
    }

    updateStatusBarDisplay(true);
    m_pendingRequestId = m_plugin->client()->requestCompletion(req);
}

void KateCopilotView::onCompletionsReady(int requestId, const QStringList &completions)
{
    QList<CompletionItem> items;
    items.reserve(completions.size());
    for (const QString &c : completions) {
        CompletionItem ci;
        ci.text = c;
        items.append(ci);
    }
    onCompletionItemsReady(requestId, items);
}

void KateCopilotView::onCompletionItemsReady(int requestId, const QList<CompletionItem> &items)
{
    updateStatusBarDisplay(false);
    if (m_plugin && m_plugin->client()) {
        m_plugin->client()->fetchUsage(false);
    }
    if (requestId != m_pendingRequestId || items.isEmpty()) {
        return;
    }
    KTextEditor::View *view = m_pendingView.data();
    if (!view || view != m_mainWindow->activeView()) {
        return;
    }
    if (view->cursorPosition() != m_pendingCursor) {
        return;
    }
    QList<GhostSuggestion> ghosts;
    ghosts.reserve(items.size());
    for (const CompletionItem &ci : items) {
        if (ci.text.isEmpty()) {
            continue;
        }
        GhostSuggestion gs;
        gs.text = ci.text;
        if (ci.hasReplaceRange()) {
            gs.replaceRange = KTextEditor::Range(KTextEditor::Cursor(ci.replaceStartLine, ci.replaceStartCol),
                                                 KTextEditor::Cursor(ci.replaceEndLine, ci.replaceEndCol));
        }
        ghosts.append(gs);
    }
    m_ghostProvider->setSuggestions(view, m_pendingCursor, ghosts);
}

void KateCopilotView::onCompletionError(int requestId, const QString &)
{
    updateStatusBarDisplay(false);
    if (requestId == m_pendingRequestId) {
        m_pendingRequestId = -1;
    }
}

void KateCopilotView::triggerCompletionNow()
{
    KTextEditor::View *view = m_mainWindow->activeView();
    if (!view) {
        return;
    }
    if (view->selection() && !view->selectionText().isEmpty()) {
        openInlineEdit();
        return;
    }
    attachToView(view);
    m_pendingView = view;
    m_pendingCursor = view->cursorPosition();
    m_debounceTimer.stop();
    sendCompletionRequest(true);
}

void KateCopilotView::acceptCompletionAction()
{
    if (m_ghostProvider->hasSuggestion()) {
        m_suppressNextTextChange = true;
        m_ghostProvider->acceptFull();
        m_suppressNextTextChange = false;
    }
}

void KateCopilotView::nextSuggestionAction()
{
    if (m_ghostProvider) {
        m_ghostProvider->nextSuggestion();
    }
}

void KateCopilotView::previousSuggestionAction()
{
    if (m_ghostProvider) {
        m_ghostProvider->previousSuggestion();
    }
}

void KateCopilotView::toggleGhostCompletion(bool enabled)
{
    CopilotConfig cfg = m_plugin->config();
    if (cfg.completionEnabled != enabled) {
        cfg.completionEnabled = enabled;
        m_plugin->applyConfig(cfg);
    }
}

void KateCopilotView::askCopilotAboutSelection()
{
    openChatPanel();
    if (m_chatWidget) {
        m_chatWidget->focusInputWithSelection();
    }
}

void KateCopilotView::openChatPanel()
{
    if (m_toolView) {
        m_mainWindow->showToolView(m_toolView);
    }
}

void KateCopilotView::openInlineEdit()
{
    KTextEditor::View *view = m_mainWindow ? m_mainWindow->activeView() : nullptr;
    if (!view || !view->document()) {
        return;
    }
    clearGhostAndPending();
    if (!m_inlineEdit) {
        m_inlineEdit = new InlineEditWidget(m_plugin->client(), view);
    }
    const QString ws = detectWorkspaceDir(view->document()->url().toLocalFile());
    m_inlineEdit->openForView(view, ws);
}

void KateCopilotView::setupDiagnosticsFixHook()
{
    if (!m_mainWindow) {
        return;
    }
    if (!m_diagnosticsView) {
        m_diagnosticsView = m_mainWindow->property("diagnosticsView").value<QObject *>();
    }
    if (!m_diagnosticsView) {
        return;
    }
    if (!m_diagnosticsTree) {
        m_diagnosticsTree = m_diagnosticsView->findChild<QTreeView *>();
    }
    if (!m_diagnosticsModel && m_diagnosticsTree) {
        QAbstractItemModel *model = m_diagnosticsTree->model();
        while (auto *proxy = qobject_cast<QAbstractProxyModel *>(model)) {
            model = proxy->sourceModel();
        }
        m_diagnosticsModel = model;
    }
    if (!m_diagMenuFilter && qApp) {
        class DiagnosticsMenuFilter final : public QObject
        {
        public:
            DiagnosticsMenuFilter(KateCopilotView *owner, QObject *diagView)
                : QObject(owner)
                , m_owner(owner)
                , m_diagView(diagView)
            {
            }

            bool eventFilter(QObject *watched, QEvent *event) override
            {
                const QEvent::Type et = event->type();
                if ((et == QEvent::Polish || et == QEvent::Show) && m_owner && m_diagView && watched && watched->parent() == m_diagView) {
                    if (auto *menu = qobject_cast<QMenu *>(watched)) {
                        m_owner->enhanceDiagnosticsFixMenu(menu);
                    }
                }
                return QObject::eventFilter(watched, event);
            }

        private:
            QPointer<KateCopilotView> m_owner;
            QPointer<QObject> m_diagView;
        };

        m_diagMenuFilter = new DiagnosticsMenuFilter(this, m_diagnosticsView);
        qApp->installEventFilter(m_diagMenuFilter);
    }
}

QList<KateCopilotView::DiagnosticEntry> KateCopilotView::readDiagnosticsForDocument(const QUrl &url) const
{
    QList<DiagnosticEntry> entries;
    if (!m_diagnosticsModel || url.isEmpty()) {
        return entries;
    }

    constexpr int rangeRole = Qt::UserRole + 2;
    constexpr int severityRole = Qt::UserRole + 3;

    for (int fileRow = 0; fileRow < m_diagnosticsModel->rowCount(); ++fileRow) {
        const QModelIndex fileIdx = m_diagnosticsModel->index(fileRow, 0);
        if (fileIdx.data(Qt::UserRole).toUrl() != url) {
            continue;
        }
        for (int row = 0; row < m_diagnosticsModel->rowCount(fileIdx); ++row) {
            const QModelIndex idx = m_diagnosticsModel->index(row, 0, fileIdx);
            if (!(m_diagnosticsModel->flags(idx) & Qt::ItemIsEnabled)) {
                continue;
            }
            const auto range = idx.data(rangeRole).value<KTextEditor::Range>();
            const QString fullMessage = idx.data(Qt::DisplayRole).toString().trimmed();
            if (!range.isValid() || fullMessage.isEmpty()) {
                continue;
            }
            QString details = fullMessage;
            for (int childRow = 0; childRow < m_diagnosticsModel->rowCount(idx); ++childRow) {
                const QModelIndex child = m_diagnosticsModel->index(childRow, 0, idx);
                const QString text = child.data(Qt::DisplayRole).toString().trimmed();
                if (!text.isEmpty()) {
                    details += QLatin1Char('\n') + text;
                }
            }
            DiagnosticEntry entry;
            entry.line = range.start().line();
            entry.range = range;
            entry.severity = idx.data(severityRole).toInt();
            entry.message = details;
            entries.append(entry);
        }
    }
    return entries;
}

KateCopilotView::DiagnosticEntry KateCopilotView::findDiagnosticForAction(KTextEditor::View *view, bool preferHintOrTree) const
{
    DiagnosticEntry best;
    if (!view || !view->document()) {
        return best;
    }

    const QList<DiagnosticEntry> entries = readDiagnosticsForDocument(view->document()->url());
    if (entries.isEmpty()) {
        return best;
    }

    // Helper to combine all diagnostics on a target line into one crisp entry
    auto combineForLine = [&entries](int targetLine) -> DiagnosticEntry {
        DiagnosticEntry combined;
        QStringList msgs;
        for (const auto &e : entries) {
            if (e.line != targetLine) {
                continue;
            }
            if (combined.line < 0) {
                combined = e;
            } else {
                if (e.range.isValid() && combined.range.isValid()) {
                    combined.range.expandToRange(e.range);
                }
                if (e.severity > 0 && (combined.severity == 0 || e.severity < combined.severity)) {
                    combined.severity = e.severity;
                }
            }
            if (!msgs.contains(e.message)) {
                msgs.append(e.message);
            }
        }
        if (!msgs.isEmpty()) {
            combined.message = msgs.join(QStringLiteral("\n---\n"));
        }
        return combined;
    };

    if (preferHintOrTree) {
        // 1. If Kate's hover tooltip (KateTextHintView) is currently visible, match its text
        //    so hovering line N while the cursor is on line M targets line N accurately.
        QString hintText;
        auto inspectWidgetForHint = [&hintText](QWidget *w) {
            if (!w || !w->isVisible()) {
                return;
            }
            const QByteArray cls = w->metaObject()->className();
            if (!cls.contains("KateTextHintView")) {
                return;
            }
            if (auto *te = w->findChild<QTextEdit *>()) {
                const QString plain = te->toPlainText().trimmed();
                if (!plain.isEmpty()) {
                    hintText = plain;
                }
            }
        };
        const auto tops = QApplication::topLevelWidgets();
        for (QWidget *w : tops) {
            inspectWidgetForHint(w);
            if (!hintText.isEmpty()) {
                break;
            }
        }
        if (hintText.isEmpty() && m_mainWindow && m_mainWindow->window()) {
            const auto children = m_mainWindow->window()->findChildren<QWidget *>();
            for (QWidget *w : children) {
                inspectWidgetForHint(w);
                if (!hintText.isEmpty()) {
                    break;
                }
            }
        }

        if (!hintText.isEmpty()) {
            const QString simplifiedHint = hintText.simplified();
            const KTextEditor::Cursor mouseCursor = view->coordinatesToCursor(view->mapFromGlobal(QCursor::pos()));
            const int refLine = mouseCursor.isValid() ? mouseCursor.line() : view->cursorPosition().line();
            int matchedLine = -1;
            int bestDist = 1 << 20;

            for (const auto &e : entries) {
                const QString firstLine = e.message.section(QLatin1Char('\n'), 0, 0).simplified();
                if (!firstLine.isEmpty() && simplifiedHint.contains(firstLine)) {
                    const int dist = qAbs(e.line - refLine);
                    if (dist < bestDist) {
                        bestDist = dist;
                        matchedLine = e.line;
                    }
                }
            }
            if (matchedLine >= 0) {
                return combineForLine(matchedLine);
            }
        }

        // 2. If the Diagnostics toolview tree currently has focus, use its selected diagnostic.
        if (m_diagnosticsTree && m_diagnosticsTree->hasFocus()) {
            const QModelIndex cur = m_diagnosticsTree->currentIndex();
            if (cur.isValid()) {
                constexpr int rangeRole = Qt::UserRole + 2;
                const auto range = cur.data(rangeRole).value<KTextEditor::Range>();
                if (range.isValid()) {
                    return combineForLine(range.start().line());
                }
            }
        }
    }

    // 3. Fallback: diagnostic on the active cursor line (or within +/-1 line).
    const int curLine = view->cursorPosition().line();
    DiagnosticEntry onCur = combineForLine(curLine);
    if (onCur.line >= 0) {
        return onCur;
    }
    for (int delta : {1, -1}) {
        DiagnosticEntry near = combineForLine(curLine + delta);
        if (near.line >= 0) {
            return near;
        }
    }
    return best;
}

void KateCopilotView::fixDiagnosticWithAI(KTextEditor::View *view, const DiagnosticEntry &diag)
{
    if (!view || !view->document()) {
        return;
    }
    KTextEditor::Document *doc = view->document();
    const int totalLines = doc->lines();
    if (totalLines <= 0) {
        return;
    }

    int startLine = diag.range.isValid() ? diag.range.start().line() : diag.line;
    int endLine = diag.range.isValid() ? diag.range.end().line() : diag.line;
    if (startLine < 0 || startLine >= totalLines) {
        startLine = view->cursorPosition().line();
        endLine = startLine;
    }
    endLine = qBound(startLine, endLine, totalLines - 1);

    // Keep an existing explicit multi-line selection if it covers the diagnostic line;
    // otherwise select the full line(s) containing the diagnostic so Inline Edit replaces cleanly.
    const bool keepSelection = view->selection()
        && !view->selectionText().isEmpty()
        && view->selectionRange().start().line() <= startLine
        && view->selectionRange().end().line() >= endLine;
    if (!keepSelection) {
        const KTextEditor::Range lineRange(KTextEditor::Cursor(startLine, 0),
                                           KTextEditor::Cursor(endLine, doc->lineLength(endLine)));
        view->setCursorPosition(lineRange.start());
        view->setSelection(lineRange);
    }

    QString instruction;
    if (!diag.message.isEmpty()) {
        instruction = QStringLiteral("Corrige el siguiente diagnóstico en la línea %1 manteniendo la lógica y el estilo del código:\n%2")
                          .arg(startLine + 1)
                          .arg(diag.message);
    } else {
        instruction = QStringLiteral("Corrige cualquier error de tipos, sintaxis o linter en esta línea manteniendo la lógica y el estilo.");
    }

    clearGhostAndPending();
    if (!m_inlineEdit) {
        m_inlineEdit = new InlineEditWidget(m_plugin->client(), view);
    }
    const QString ws = detectWorkspaceDir(doc->url().toLocalFile());
    m_inlineEdit->openForView(view, ws, instruction);
}

void KateCopilotView::explainDiagnosticInChat(KTextEditor::View *view, const DiagnosticEntry &diag)
{
    if (!view || !view->document()) {
        return;
    }
    KTextEditor::Document *doc = view->document();
    const int totalLines = doc->lines();
    if (diag.line >= 0 && diag.line < totalLines) {
        const int endLine = diag.range.isValid() ? qBound(diag.line, diag.range.end().line(), totalLines - 1) : diag.line;
        const KTextEditor::Range lineRange(KTextEditor::Cursor(diag.line, 0),
                                           KTextEditor::Cursor(endLine, doc->lineLength(endLine)));
        view->setCursorPosition(lineRange.start());
        view->setSelection(lineRange);
    }
    openChatPanel();
    if (m_chatWidget) {
        const QString prompt = diag.message.isEmpty()
            ? QStringLiteral("Explica el error en esta línea y propón cómo corregirlo.")
            : QStringLiteral("Explica este error en la línea %1 y muestra cómo corregirlo:\n%2")
                  .arg(diag.line + 1)
                  .arg(diag.message);
        m_chatWidget->sendPromptWithSelection(prompt);
    }
}

void KateCopilotView::fixCurrentDiagnosticWithAI()
{
    setupDiagnosticsFixHook();
    KTextEditor::View *view = m_mainWindow ? m_mainWindow->activeView() : nullptr;
    if (!view || !view->document()) {
        return;
    }
    const DiagnosticEntry diag = findDiagnosticForAction(view, true);
    fixDiagnosticWithAI(view, diag);
}

void KateCopilotView::enhanceDiagnosticsFixMenu(QMenu *menu)
{
    if (!menu) {
        return;
    }
    KTextEditor::View *view = m_mainWindow ? m_mainWindow->activeView() : nullptr;
    if (!view || !view->document()) {
        return;
    }
    // Wait until Kate has populated its fix actions before injecting, and avoid duplicates.
    const auto existingActions = menu->actions();
    if (existingActions.isEmpty()) {
        return;
    }
    for (QAction *act : existingActions) {
        if (act && act->property("kateCopilotFixAction").toBool()) {
            return;
        }
    }

    const DiagnosticEntry diag = findDiagnosticForAction(view, true);
    QPointer<KTextEditor::View> safeView(view);

    menu->addSeparator();

    QAction *fixAiAct = menu->addAction(
        QIcon(QStringLiteral(":/icons/kate-copilot.svg")),
        QStringLiteral("✦ Fix with AI"));
    fixAiAct->setProperty("kateCopilotFixAction", true);
    connect(fixAiAct, &QAction::triggered, this, [this, safeView, diag]() {
        // Defer one event loop tick so QMenu::exec() exits cleanly before InlineEdit grabs focus.
        QTimer::singleShot(0, this, [this, safeView, diag]() {
            if (safeView) {
                fixDiagnosticWithAI(safeView.data(), diag);
            }
        });
    });

    QAction *explainAiAct = menu->addAction(
        QIcon(QStringLiteral(":/icons/kate-copilot-chat.svg")),
        QStringLiteral("✦ Explicar error en Chat"));
    connect(explainAiAct, &QAction::triggered, this, [this, safeView, diag]() {
        QTimer::singleShot(0, this, [this, safeView, diag]() {
            if (safeView) {
                explainDiagnosticInChat(safeView.data(), diag);
            }
        });
    });

    menu->adjustSize();
    if (QScreen *scr = menu->screen()) {
        const QRect avail = scr->availableGeometry();
        QPoint pos = menu->pos();
        if (pos.x() + menu->width() > avail.right()) {
            pos.setX(qMax(avail.left(), avail.right() - menu->width()));
        }
        if (pos.y() + menu->height() > avail.bottom()) {
            pos.setY(qMax(avail.top(), avail.bottom() - menu->height()));
        }
        if (pos != menu->pos()) {
            menu->move(pos);
        }
    }
}

void KateCopilotView::onContextMenuAboutToShow(KTextEditor::View *view, QMenu *menu)
{
    if (!view || !menu) {
        return;
    }
    // Remove previous Kate Copilot submenu instance if menu is reused by KTextEditor
    if (QMenu *oldSub = menu->findChild<QMenu *>(QStringLiteral("kateCopilotContextSubmenu"), Qt::FindDirectChildrenOnly)) {
        menu->removeAction(oldSub->menuAction());
        oldSub->deleteLater();
    }

    const bool hasSel = view->selection() && !view->selectionText().isEmpty();
    auto *subMenu = new QMenu(QStringLiteral("Kate Copilot"), menu);
    subMenu->setObjectName(QStringLiteral("kateCopilotContextSubmenu"));
    subMenu->setIcon(QIcon(QStringLiteral(":/icons/kate-copilot.svg")));

    setupDiagnosticsFixHook();
    const DiagnosticEntry lineDiag = findDiagnosticForAction(view, false);
    if (lineDiag.line >= 0) {
        QPointer<KTextEditor::View> safeView(view);
        QAction *fixDiagAct = subMenu->addAction(
            QIcon(QStringLiteral(":/icons/kate-copilot.svg")),
            QStringLiteral("✦ Fix with AI (L%1)…").arg(lineDiag.line + 1));
        connect(fixDiagAct, &QAction::triggered, this, [this, safeView, lineDiag]() {
            if (safeView) {
                fixDiagnosticWithAI(safeView.data(), lineDiag);
            }
        });
        subMenu->addSeparator();
    }

    QAction *inlineAct = subMenu->addAction(
        QIcon(QStringLiteral(":/icons/kate-copilot-inline.svg")),
        hasSel ? QStringLiteral("Edición inline sobre selección… (Ctrl+Alt+I)")
               : QStringLiteral("Generar código inline aquí… (Ctrl+Alt+I)"));
    connect(inlineAct, &QAction::triggered, this, &KateCopilotView::openInlineEdit);

    subMenu->addSeparator();

    QAction *askAct = subMenu->addAction(
        QIcon(QStringLiteral(":/icons/kate-copilot-chat.svg")),
        hasSel ? QStringLiteral("Preguntar en el chat sobre la selección…")
               : QStringLiteral("Preguntar en el chat sobre este archivo…"));
    connect(askAct, &QAction::triggered, this, [this]() {
        openChatPanel();
        if (m_chatWidget) {
            m_chatWidget->focusInputWithSelection();
        }
    });

    QAction *explainAct = subMenu->addAction(
        QIcon::fromTheme(QStringLiteral("help-about")),
        hasSel ? QStringLiteral("Explicar selección") : QStringLiteral("Explicar archivo"));
    connect(explainAct, &QAction::triggered, this, [this]() {
        openChatPanel();
        if (m_chatWidget) {
            m_chatWidget->sendPromptWithSelection(QStringLiteral("Explica qué hace este código paso a paso y señala posibles problemas."));
        }
    });

    QAction *fixAct = subMenu->addAction(
        QIcon::fromTheme(QStringLiteral("tools-wizard")),
        hasSel ? QStringLiteral("Mejorar / Corregir selección") : QStringLiteral("Revisar y mejorar archivo"));
    connect(fixAct, &QAction::triggered, this, [this]() {
        openChatPanel();
        if (m_chatWidget) {
            m_chatWidget->sendPromptWithSelection(QStringLiteral("Revisa este código, corrige cualquier bug y propón una versión más limpia."));
        }
    });

    menu->addMenu(subMenu);
}

void KateCopilotView::applyModernSidebarIcons()
{
    if (!m_plugin || !m_plugin->config().modernSidebarIcons || !m_mainWindow || !m_mainWindow->window()) {
        return;
    }

    auto iconForLabel = [](const QString &raw) -> QString {
        QString label = raw;
        label.remove(QLatin1Char('&'));
        label = label.trimmed().toLower();
        if (label.isEmpty()) {
            return QString();
        }
        if (label.contains(QStringLiteral("copilot"))) {
            return QStringLiteral(":/icons/kate-copilot.svg");
        }
        if (label == QStringLiteral("git") || label.startsWith(QStringLiteral("git ")) || label.contains(QStringLiteral("versión"))
            || label.contains(QStringLiteral("version"))) {
            return QStringLiteral(":/icons/sidebar-git.svg");
        }
        if (label.contains(QStringLiteral("project")) || label.contains(QStringLiteral("proyecto"))) {
            return QStringLiteral(":/icons/sidebar-projects.svg");
        }
        if (label.contains(QStringLiteral("document")) || label.contains(QStringLiteral("documento"))) {
            return QStringLiteral(":/icons/sidebar-documents.svg");
        }
        if (label.contains(QStringLiteral("diagnostic")) || label.contains(QStringLiteral("diagnóstico"))
            || label.contains(QStringLiteral("diagnostico")) || label.contains(QStringLiteral("output"))
            || label.contains(QStringLiteral("salida"))) {
            return QStringLiteral(":/icons/sidebar-diagnostics.svg");
        }
        if (label.contains(QStringLiteral("lsp")) || label.contains(QStringLiteral("snippet"))
            || label.contains(QStringLiteral("fragmento")) || label.contains(QStringLiteral("external"))
            || label.contains(QStringLiteral("externa")) || label.contains(QStringLiteral("action"))
            || label.contains(QStringLiteral("acción"))) {
            return QStringLiteral(":/icons/sidebar-lsp.svg");
        }
        if (label.contains(QStringLiteral("search")) || label.contains(QStringLiteral("buscar"))) {
            return QStringLiteral(":/icons/sidebar-search.svg");
        }
        if (label.contains(QStringLiteral("terminal")) || label.contains(QStringLiteral("konsole"))) {
            return QStringLiteral(":/icons/sidebar-terminal.svg");
        }
        if (label.contains(QStringLiteral("build")) || label.contains(QStringLiteral("compilar"))
            || label.contains(QStringLiteral("construir"))) {
            return QStringLiteral(":/icons/sidebar-build.svg");
        }
        if (label.contains(QStringLiteral("symbol")) || label.contains(QStringLiteral("símbolo"))
            || label.contains(QStringLiteral("simbolo")) || label.contains(QStringLiteral("outline"))
            || label.contains(QStringLiteral("esquema"))) {
            return QStringLiteral(":/icons/sidebar-symbols.svg");
        }
        if (label.contains(QStringLiteral("filesystem")) || label.contains(QStringLiteral("sistema de archivos"))
            || label.contains(QStringLiteral("explorador"))) {
            return QStringLiteral(":/icons/sidebar-files.svg");
        }
        return QString();
    };

    const auto buttons = m_mainWindow->window()->findChildren<QAbstractButton *>();
    for (QAbstractButton *btn : buttons) {
        if (!btn || btn->property("kateCopilotIconSet").toBool()) {
            continue;
        }
        const QByteArray cls = btn->metaObject()->className();
        QWidget *parentW = btn->parentWidget();
        const QByteArray pCls = parentW ? parentW->metaObject()->className() : QByteArray();
        const bool isSidebarTab = cls.contains("MultiTabBar") || cls.contains("Sidebar") || pCls.contains("MultiTabBar") || pCls.contains("Sidebar");
        if (!isSidebarTab) {
            continue;
        }

        QString iconRes = iconForLabel(btn->text());
        if (iconRes.isEmpty()) {
            iconRes = iconForLabel(btn->toolTip());
        }
        if (iconRes.isEmpty()) {
            iconRes = iconForLabel(btn->objectName());
        }
        if (!iconRes.isEmpty()) {
            btn->setProperty("kateCopilotIconSet", true);
            btn->setIcon(QIcon(iconRes));
            if (iconRes == QStringLiteral(":/icons/sidebar-terminal.svg")) {
                connect(btn, &QAbstractButton::clicked, this, [this]() {
                    if (!m_terminalTabs) {
                        QTimer::singleShot(150, this, &KateCopilotView::enhanceTerminalPanel);
                        QTimer::singleShot(650, this, &KateCopilotView::enhanceTerminalPanel);
                    }
                });
            }
        }
    }
}

void KateCopilotView::enhanceTerminalPanel()
{
    if (m_terminalTabs || !m_mainWindow || !m_mainWindow->window() || !m_mainWindow->guiFactory()) {
        return;
    }

    KXMLGUIClient *konsoleClient = nullptr;
    auto findKateAction = [this, &konsoleClient](const QString &name) -> QAction * {
        const auto clients = m_mainWindow->guiFactory()->clients();
        for (KXMLGUIClient *client : clients) {
            if (!client || !client->actionCollection()) {
                continue;
            }
            if (QAction *act = client->actionCollection()->action(name)) {
                if (!konsoleClient) {
                    konsoleClient = client;
                }
                return act;
            }
        }
        return nullptr;
    };

    QPointer<QAction> newTabAct = findKateAction(QStringLiteral("katekonsole_tools_new_tab"));
    if (!newTabAct) {
        return; // Terminal plugin is not loaded
    }
    QPointer<QAction> splitVertAct = findKateAction(QStringLiteral("katekonsole_tools_split_view_vertical"));
    QPointer<QAction> splitHorizAct = findKateAction(QStringLiteral("katekonsole_tools_split_view_horizontal"));

    // Hook F4 / toggle actions once so opening Terminal via shortcut also triggers enhancement
    if (!m_terminalTriggersHooked) {
        m_terminalTriggersHooked = true;
        for (const QString &actName : {QStringLiteral("katekonsole_tools_toggle_focus"),
                                       QStringLiteral("katekonsole_tools_toggle_visibility")}) {
            if (QAction *toggleAct = findKateAction(actName)) {
                connect(toggleAct, &QAction::triggered, this, [this]() {
                    if (!m_terminalTabs) {
                        QTimer::singleShot(150, this, &KateCopilotView::enhanceTerminalPanel);
                        QTimer::singleShot(650, this, &KateCopilotView::enhanceTerminalPanel);
                    }
                });
            }
        }
    }

    QTabWidget *terminalTabs = nullptr;
    // 1. Direct lookup via the KateKonsolePluginView QObject if it owns the QTabWidget
    if (auto *konsoleObj = dynamic_cast<QObject *>(konsoleClient)) {
        terminalTabs = konsoleObj->findChild<QTabWidget *>();
    }
    // 2. Fallback: scan QTabWidgets in main window for Konsole / KateConsole descendants or ancestors
    if (!terminalTabs) {
        const auto allTabs = m_mainWindow->window()->findChildren<QTabWidget *>();
        for (QTabWidget *tw : allTabs) {
            if (!tw) {
                continue;
            }
            bool isKonsole = false;
            QWidget *anc = tw;
            for (int depth = 0; anc && depth < 5; ++depth, anc = anc->parentWidget()) {
                const QString obj = anc->objectName().toLower();
                const QString title = anc->windowTitle().toLower();
                const QByteArray cls = anc->metaObject()->className();
                if (obj.contains(QStringLiteral("katekonsole")) || cls.contains("KateKonsole") || cls.contains("KateConsole")) {
                    isKonsole = true;
                    break;
                }
                if (cls.contains("ToolView") && (title.contains(QStringLiteral("terminal")) || title.contains(QStringLiteral("konsole")))) {
                    isKonsole = true;
                    break;
                }
            }
            if (!isKonsole) {
                const auto kids = tw->findChildren<QWidget *>();
                for (QWidget *k : kids) {
                    const QByteArray kCls = k->metaObject()->className();
                    if (kCls.contains("KateConsole") || kCls.contains("Konsole") || kCls.contains("TerminalDisplay")) {
                        isKonsole = true;
                        break;
                    }
                }
            }
            if (isKonsole) {
                terminalTabs = tw;
                break;
            }
        }
    }

    if (!terminalTabs) {
        return;
    }

    m_terminalTabs = terminalTabs;
    if (terminalTabs->property("kateCopilotTerminalHooked").toBool()) {
        return;
    }

    terminalTabs->setProperty("kateCopilotTerminalHooked", true);
    terminalTabs->setTabBarAutoHide(false);
    if (terminalTabs->tabBar()) {
        terminalTabs->tabBar()->show();
        terminalTabs->tabBar()->installEventFilter(this);
    }

    QPointer<QTabWidget> safeTabs(terminalTabs);
    connect(terminalTabs, &QTabWidget::currentChanged, this, [safeTabs](int) {
        if (safeTabs && safeTabs->tabBarAutoHide()) {
            safeTabs->setTabBarAutoHide(false);
        }
    });

    auto *bar = new QWidget(terminalTabs);
    bar->setObjectName(QStringLiteral("kateCopilotTerminalBar"));
    auto *layout = new QHBoxLayout(bar);
    layout->setContentsMargins(2, 0, 2, 0);
    layout->setSpacing(2);

    auto *addBtn = new QToolButton(bar);
    addBtn->setIcon(QIcon::fromTheme(QStringLiteral("list-add")));
    addBtn->setText(QStringLiteral("+"));
    addBtn->setToolButtonStyle(addBtn->icon().isNull() ? Qt::ToolButtonTextOnly : Qt::ToolButtonIconOnly);
    addBtn->setAutoRaise(true);
    addBtn->setFocusPolicy(Qt::NoFocus);
    addBtn->setToolTip(QStringLiteral("Nueva pestaña de terminal"));
    connect(addBtn, &QToolButton::clicked, this, [newTabAct, safeTabs]() {
        if (newTabAct) {
            newTabAct->trigger();
        }
        if (safeTabs) {
            safeTabs->setTabBarAutoHide(false);
        }
    });
    layout->addWidget(addBtn);

    if (splitVertAct) {
        auto *splitVBtn = new QToolButton(bar);
        splitVBtn->setIcon(QIcon::fromTheme(QStringLiteral("view-split-left-right")));
        splitVBtn->setAutoRaise(true);
        splitVBtn->setFocusPolicy(Qt::NoFocus);
        splitVBtn->setToolTip(QStringLiteral("Dividir terminal verticalmente"));
        connect(splitVBtn, &QToolButton::clicked, this, [splitVertAct]() {
            if (splitVertAct) {
                splitVertAct->trigger();
            }
        });
        layout->addWidget(splitVBtn);
    }

    if (splitHorizAct) {
        auto *splitHBtn = new QToolButton(bar);
        splitHBtn->setIcon(QIcon::fromTheme(QStringLiteral("view-split-top-bottom")));
        splitHBtn->setAutoRaise(true);
        splitHBtn->setFocusPolicy(Qt::NoFocus);
        splitHBtn->setToolTip(QStringLiteral("Dividir terminal horizontalmente"));
        connect(splitHBtn, &QToolButton::clicked, this, [splitHorizAct]() {
            if (splitHorizAct) {
                splitHorizAct->trigger();
            }
        });
        layout->addWidget(splitHBtn);
    }

    terminalTabs->setCornerWidget(bar, Qt::TopRightCorner);
    bar->show();
}

bool KateCopilotView::eventFilter(QObject *watched, QEvent *event)
{
    if (m_terminalTabs && watched == m_terminalTabs->tabBar() && event->type() == QEvent::Hide) {
        if (m_terminalTabs->isVisible()) {
            QPointer<QTabWidget> safeTabs(m_terminalTabs);
            QTimer::singleShot(0, this, [safeTabs]() {
                if (safeTabs && safeTabs->isVisible()) {
                    safeTabs->setTabBarAutoHide(false);
                    if (safeTabs->tabBar()) {
                        safeTabs->tabBar()->show();
                    }
                }
            });
        }
        return QObject::eventFilter(watched, event);
    }

    if (!m_ghostProvider || !m_ghostProvider->hasSuggestion()) {
        return QObject::eventFilter(watched, event);
    }

    if (event->type() == QEvent::FocusOut) {
        m_ghostProvider->clear();
        return QObject::eventFilter(watched, event);
    }

    if (event->type() == QEvent::KeyPress || event->type() == QEvent::ShortcutOverride) {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        KTextEditor::View *activeView = m_mainWindow->activeView();
        if (!activeView || !m_ghostProvider->hasSuggestionAt(activeView, activeView->cursorPosition())) {
            return QObject::eventFilter(watched, event);
        }

        // Tab accepts full ghost suggestion
        if (keyEvent->key() == Qt::Key_Tab && keyEvent->modifiers() == Qt::NoModifier) {
            if (event->type() == QEvent::KeyPress) {
                m_suppressNextTextChange = true;
                m_ghostProvider->acceptFull();
                m_suppressNextTextChange = false;
            }
            event->accept();
            return true;
        }

        // Ctrl+Right accepts next word of ghost suggestion
        if (keyEvent->key() == Qt::Key_Right && keyEvent->modifiers() == Qt::ControlModifier) {
            if (event->type() == QEvent::KeyPress) {
                m_suppressNextTextChange = true;
                m_ghostProvider->acceptNextWord();
                m_suppressNextTextChange = false;
            }
            event->accept();
            return true;
        }

        // Alt+] / Alt+[ cycles between Copilot completion candidates
        if (keyEvent->key() == Qt::Key_BracketRight && keyEvent->modifiers() == Qt::AltModifier) {
            if (event->type() == QEvent::KeyPress) {
                m_ghostProvider->nextSuggestion();
            }
            event->accept();
            return true;
        }
        if (keyEvent->key() == Qt::Key_BracketLeft && keyEvent->modifiers() == Qt::AltModifier) {
            if (event->type() == QEvent::KeyPress) {
                m_ghostProvider->previousSuggestion();
            }
            event->accept();
            return true;
        }

        // Escape dismisses ghost suggestion
        if (keyEvent->key() == Qt::Key_Escape && keyEvent->modifiers() == Qt::NoModifier) {
            if (event->type() == QEvent::KeyPress) {
                clearGhostAndPending();
            }
            event->accept();
            return true;
        }
    }

    return QObject::eventFilter(watched, event);
}

#include "copilotplugin.moc"
