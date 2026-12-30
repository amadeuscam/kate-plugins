#include "codingtracker.h"
#include "dashboardwidget.h"
#include "welcomesettings.h"
#include "welcomestorage.h"

#include <KActionCollection>
#include <KPluginFactory>
#include <KTextEditor/Application>
#include <KTextEditor/ConfigPage>
#include <KTextEditor/Document>
#include <KTextEditor/Editor>
#include <KTextEditor/MainWindow>
#include <KTextEditor/Plugin>
#include <KTextEditor/View>
#include <KXMLGUIClient>
#include <KXMLGUIFactory>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHash>
#include <QIcon>
#include <QKeySequence>
#include <QLabel>
#include <QMainWindow>
#include <QMessageBox>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

namespace {

bool isKateDefaultWelcomeWidget(const QObject *obj)
{
    if (!obj || !obj->isWidgetType()) {
        return false;
    }
    const char *cls = obj->metaObject()->className();
    return cls && (qstrcmp(cls, "WelcomeView") == 0 || obj->inherits("WelcomeView"));
}

QAction *findKateAction(KTextEditor::MainWindow *mainWindow, const QStringList &names)
{
    if (!mainWindow || !mainWindow->guiFactory()) {
        return nullptr;
    }
    const auto clients = mainWindow->guiFactory()->clients();
    for (const QString &name : names) {
        for (KXMLGUIClient *client : clients) {
            if (!client || !client->actionCollection()) {
                continue;
            }
            if (QAction *act = client->actionCollection()->action(name)) {
                return act;
            }
        }
    }
    return nullptr;
}

QString findGitRootUpward(const QString &startPath)
{
    QFileInfo fi(startPath);
    QDir d(fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath());
    if (!d.exists()) {
        return {};
    }
    const QString home = QDir::cleanPath(QDir::homePath());
    for (int depth = 0; depth < 12; ++depth) {
        if (d.exists(QStringLiteral(".git"))) {
            return QDir::cleanPath(d.absolutePath());
        }
        const QString cur = QDir::cleanPath(d.absolutePath());
        if (cur == home || !d.cdUp()) {
            break;
        }
    }
    return {};
}

} // namespace

class WelcomePlugin;
class WelcomePluginView;

class WelcomeConfigPage : public KTextEditor::ConfigPage {
    Q_OBJECT
public:
    WelcomeConfigPage(WelcomePlugin *plugin, QWidget *parent = nullptr);

    QString name() const override { return QStringLiteral("Welcome Dashboard"); }
    QString fullName() const override { return QStringLiteral("Kate Welcome Dashboard (Local, Zero Telemetry)"); }
    QIcon icon() const override { return QIcon::fromTheme(QStringLiteral("kate")); }

public Q_SLOTS:
    void apply() override;
    void reset() override;
    void defaults() override;

private:
    void loadToUi(const WelcomeSettings &s);

    WelcomePlugin *m_plugin = nullptr;
    bool m_loading = false;
    QCheckBox *m_chkReplace = nullptr;
    QCheckBox *m_chkTrackTime = nullptr;
    QSpinBox *m_spinIdle = nullptr;
    QSpinBox *m_spinTopProjects = nullptr;
    QCheckBox *m_chkEnvStatus = nullptr;
    QCheckBox *m_chkNotes = nullptr;
    QCheckBox *m_chkNews = nullptr;
    QCheckBox *m_chkHideTerminal = nullptr;
};

class WelcomePluginView : public QObject, public KXMLGUIClient {
    Q_OBJECT
public:
    WelcomePluginView(WelcomePlugin *plugin, KTextEditor::MainWindow *mainWindow);
    ~WelcomePluginView() override;

    void applySettings(const WelcomeSettings &settings);
    void openDashboardTab();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private Q_SLOTS:
    void onExplorerRootChanged(const QString &path);

private:
    void scanAndAttachWelcomeViews();
    void hideTerminalOnStartupIfVisible();
    void attachOverlayToWelcomeView(QWidget *welcomeView);
    void detachAllOverlays();
    void wireDashboardSignals(WelcomeDashboardWidget *dash);

    void onViewChanged(KTextEditor::View *view);
    void connectFileExplorerPlugin();
    void openFolderInKate(const QString &dirPath);
    void createNewNotebook();

    WelcomePlugin *m_plugin = nullptr;
    QPointer<KTextEditor::MainWindow> m_mainWindow;
    QPointer<QWidget> m_hostWindow;
    QPointer<KTextEditor::View> m_trackedView;
    QPointer<KTextEditor::Document> m_trackedDoc;

    // WelcomeView* -> overlay WelcomeDashboardWidget*
    QHash<QWidget *, QPointer<WelcomeDashboardWidget>> m_overlays;
    // Standalone tab opened via Alt+Shift+H
    QPointer<WelcomeDashboardWidget> m_tabDashboard;
    bool m_explorerConnected = false;
    bool m_didHideTerminalOnStartup = false;
};

class WelcomePlugin : public KTextEditor::Plugin {
    Q_OBJECT
public:
    explicit WelcomePlugin(QObject *parent, const KPluginMetaData &metaData, const QVariantList &args)
        : KTextEditor::Plugin(parent)
        , m_settings(WelcomeSettings::load())
        , m_tracker(new CodingTracker(this))
    {
        Q_UNUSED(metaData);
        Q_UNUSED(args);
        m_tracker->setEnabled(m_settings.trackCodingTime);
        m_tracker->setIdleTimeoutMinutes(m_settings.idleTimeoutMinutes);
    }

    ~WelcomePlugin() override
    {
        if (m_tracker) {
            m_tracker->flush();
        }
    }

    QObject *createView(KTextEditor::MainWindow *mainWindow) override
    {
        auto *v = new WelcomePluginView(this, mainWindow);
        m_views.append(v);
        connect(v, &QObject::destroyed, this, [this, v]() { m_views.removeAll(v); });
        return v;
    }

    int configPages() const override { return 1; }

    KTextEditor::ConfigPage *configPage(int number, QWidget *parent) override
    {
        if (number == 0) {
            return new WelcomeConfigPage(this, parent);
        }
        return nullptr;
    }

    const WelcomeSettings &settings() const { return m_settings; }
    CodingTracker *tracker() const { return m_tracker; }

    void applySettings(const WelcomeSettings &s)
    {
        m_settings = s;
        m_settings.save();
        if (m_tracker) {
            m_tracker->setEnabled(m_settings.trackCodingTime);
            m_tracker->setIdleTimeoutMinutes(m_settings.idleTimeoutMinutes);
        }
        for (const QPointer<WelcomePluginView> &v : std::as_const(m_views)) {
            if (v) {
                v->applySettings(m_settings);
            }
        }
    }

private:
    WelcomeSettings m_settings;
    CodingTracker *m_tracker = nullptr;
    QList<QPointer<WelcomePluginView>> m_views;
};

// ── WelcomeConfigPage ────────────────────────────────────────────────────────

WelcomeConfigPage::WelcomeConfigPage(WelcomePlugin *plugin, QWidget *parent)
    : KTextEditor::ConfigPage(parent)
    , m_plugin(plugin)
{
    auto *root = new QVBoxLayout(this);
    root->setSpacing(12);

    auto *privacyBanner = new QLabel(
        QStringLiteral("<b>100% Local · Zero Telemetry</b><br>"
                       "All coding activity, top projects, pins, and quick notes are stored strictly on your disk "
                       "under <code>%1</code>. No external network requests are ever sent.")
            .arg(WelcomeStorage::dataDirPath().toHtmlEscaped()),
        this);
    privacyBanner->setWordWrap(true);
    privacyBanner->setStyleSheet(
        QStringLiteral("background-color: rgba(52,211,153,0.12); border: 1px solid rgba(52,211,153,0.35); "
                       "border-radius: 6px; padding: 10px 12px;"));
    root->addWidget(privacyBanner);

    auto *grp = new QGroupBox(QStringLiteral("Dashboard Behavior"), this);
    auto *form = new QFormLayout(grp);

    m_chkReplace = new QCheckBox(QStringLiteral("Replace Kate's default Welcome page automatically"), grp);
    form->addRow(m_chkReplace);

    m_chkTrackTime = new QCheckBox(QStringLiteral("Track local editor coding time & language breakdown"), grp);
    form->addRow(m_chkTrackTime);

    m_spinIdle = new QSpinBox(grp);
    m_spinIdle->setRange(1, 15);
    m_spinIdle->setSuffix(QStringLiteral(" min"));
    m_spinIdle->setToolTip(QStringLiteral("Pause the local activity timer automatically after this many minutes without editing or navigation."));
    form->addRow(QStringLiteral("Auto-pause when idle:"), m_spinIdle);

    m_spinTopProjects = new QSpinBox(grp);
    m_spinTopProjects->setRange(3, 10);
    form->addRow(QStringLiteral("Top Projects displayed:"), m_spinTopProjects);

    m_chkEnvStatus = new QCheckBox(QStringLiteral("Show local Kate Copilot & Containers status pills"), grp);
    form->addRow(m_chkEnvStatus);

    m_chkNotes = new QCheckBox(QStringLiteral("Show Quick Notes (local scratchpad) card"), grp);
    form->addRow(m_chkNotes);

    m_chkNews = new QCheckBox(QStringLiteral("Show AI & Programming News card (read-only public RSS, zero telemetry)"), grp);
    form->addRow(m_chkNews);

    m_chkHideTerminal = new QCheckBox(QStringLiteral("Keep embedded Terminal panel collapsed on Kate startup"), grp);
    form->addRow(m_chkHideTerminal);

    root->addWidget(grp);

    auto *dataRow = new QHBoxLayout();
    auto *openDirBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("folder-open")), QStringLiteral("Open Local Data Folder"), this);
    connect(openDirBtn, &QPushButton::clicked, this, []() {
        QDir().mkpath(WelcomeStorage::dataDirPath());
        QDesktopServices::openUrl(QUrl::fromLocalFile(WelcomeStorage::dataDirPath()));
    });
    dataRow->addWidget(openDirBtn);

    auto *resetStatsBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-clear")), QStringLiteral("Reset Coding Time Stats"), this);
    connect(resetStatsBtn, &QPushButton::clicked, this, [this]() {
        if (!m_plugin || !m_plugin->tracker()) {
            return;
        }
        if (QMessageBox::question(this,
                                  QStringLiteral("Reset Coding Time"),
                                  QStringLiteral("Clear all locally recorded coding time and language stats?"))
            == QMessageBox::Yes) {
            m_plugin->tracker()->resetCodingTime();
        }
    });
    dataRow->addWidget(resetStatsBtn);
    dataRow->addStretch(1);
    root->addLayout(dataRow);
    root->addStretch(1);

    auto markChanged = [this]() {
        if (!m_loading) {
            Q_EMIT changed();
        }
    };
    connect(m_chkReplace, &QCheckBox::toggled, this, markChanged);
    connect(m_chkTrackTime, &QCheckBox::toggled, this, markChanged);
    connect(m_spinIdle, QOverload<int>::of(&QSpinBox::valueChanged), this, markChanged);
    connect(m_spinTopProjects, QOverload<int>::of(&QSpinBox::valueChanged), this, markChanged);
    connect(m_chkEnvStatus, &QCheckBox::toggled, this, markChanged);
    connect(m_chkNotes, &QCheckBox::toggled, this, markChanged);
    connect(m_chkNews, &QCheckBox::toggled, this, markChanged);
    connect(m_chkHideTerminal, &QCheckBox::toggled, this, markChanged);

    reset();
}

void WelcomeConfigPage::loadToUi(const WelcomeSettings &s)
{
    m_loading = true;
    m_chkReplace->setChecked(s.replaceDefaultWelcome);
    m_chkTrackTime->setChecked(s.trackCodingTime);
    m_spinIdle->setValue(s.idleTimeoutMinutes);
    m_spinTopProjects->setValue(s.topProjectsCount);
    m_chkEnvStatus->setChecked(s.showEnvStatus);
    m_chkNotes->setChecked(s.showQuickNotes);
    m_chkNews->setChecked(s.showNewsFeed);
    m_chkHideTerminal->setChecked(s.hideTerminalOnStartup);
    m_loading = false;
}

void WelcomeConfigPage::apply()
{
    if (!m_plugin) {
        return;
    }
    WelcomeSettings s;
    s.replaceDefaultWelcome = m_chkReplace->isChecked();
    s.trackCodingTime = m_chkTrackTime->isChecked();
    s.idleTimeoutMinutes = m_spinIdle->value();
    s.topProjectsCount = m_spinTopProjects->value();
    s.showEnvStatus = m_chkEnvStatus->isChecked();
    s.showQuickNotes = m_chkNotes->isChecked();
    s.showNewsFeed = m_chkNews->isChecked();
    s.hideTerminalOnStartup = m_chkHideTerminal->isChecked();
    m_plugin->applySettings(s);
}

void WelcomeConfigPage::reset()
{
    if (m_plugin) {
        loadToUi(m_plugin->settings());
    }
}

void WelcomeConfigPage::defaults()
{
    loadToUi(WelcomeSettings{});
    Q_EMIT changed();
}

// ── WelcomePluginView ────────────────────────────────────────────────────────

WelcomePluginView::WelcomePluginView(WelcomePlugin *plugin, KTextEditor::MainWindow *mainWindow)
    : QObject(mainWindow)
    , m_plugin(plugin)
    , m_mainWindow(mainWindow)
{
    setComponentName(QStringLiteral("katewelcomeplugin"), QStringLiteral("Kate Welcome Dashboard"));

    if (m_mainWindow) {
        m_hostWindow = m_mainWindow->window();

        auto *ac = actionCollection();
        auto *openDashAct = ac->addAction(QStringLiteral("kate_welcome_open_dashboard"));
        openDashAct->setText(QStringLiteral("Welcome Dashboard: Open Dashboard"));
        openDashAct->setIcon(QIcon::fromTheme(QStringLiteral("kate")));
        ac->setDefaultShortcut(openDashAct, QKeySequence(QStringLiteral("Alt+Shift+H")));
        connect(openDashAct, &QAction::triggered, this, &WelcomePluginView::openDashboardTab);

        if (m_mainWindow->guiFactory()) {
            m_mainWindow->guiFactory()->addClient(this);
        }

        connect(m_mainWindow, &KTextEditor::MainWindow::viewChanged, this, &WelcomePluginView::onViewChanged);
        connect(m_mainWindow, &KTextEditor::MainWindow::widgetRemoved, this, [this](QWidget *w) {
            if (w == m_tabDashboard) {
                m_tabDashboard = nullptr;
            }
            if (m_plugin && m_plugin->settings().replaceDefaultWelcome) {
                QTimer::singleShot(30, this, &WelcomePluginView::scanAndAttachWelcomeViews);
            }
        });

        if (m_hostWindow) {
            m_hostWindow->installEventFilter(this);
        }
    }

    if (qApp) {
        qApp->installEventFilter(this);
    }

    if (m_mainWindow && m_mainWindow->activeView()) {
        onViewChanged(m_mainWindow->activeView());
    }

    // Hook into File Explorer folder changes & catch initial WelcomeView created during Kate startup
    QTimer::singleShot(0, this, [this]() {
        connectFileExplorerPlugin();
        scanAndAttachWelcomeViews();
        hideTerminalOnStartupIfVisible();
    });
    QTimer::singleShot(200, this, [this]() {
        connectFileExplorerPlugin();
        scanAndAttachWelcomeViews();
        hideTerminalOnStartupIfVisible();
    });
    QTimer::singleShot(700, this, [this]() {
        scanAndAttachWelcomeViews();
        hideTerminalOnStartupIfVisible();
    });
}

WelcomePluginView::~WelcomePluginView()
{
    if (qApp) {
        qApp->removeEventFilter(this);
    }
    if (m_hostWindow) {
        m_hostWindow->removeEventFilter(this);
    }
    detachAllOverlays();
    if (m_tabDashboard && m_mainWindow) {
        m_mainWindow->removeWidget(m_tabDashboard);
        m_tabDashboard = nullptr;
    }
    if (m_mainWindow && m_mainWindow->guiFactory()) {
        m_mainWindow->guiFactory()->removeClient(this);
    }
}

void WelcomePluginView::applySettings(const WelcomeSettings &settings)
{
    if (settings.replaceDefaultWelcome) {
        scanAndAttachWelcomeViews();
        for (const QPointer<WelcomeDashboardWidget> &ov : std::as_const(m_overlays)) {
            if (ov) {
                ov->applySettings(settings);
            }
        }
    } else {
        // Restore Kate's native default Welcome page immediately
        detachAllOverlays();
    }

    if (m_tabDashboard) {
        m_tabDashboard->applySettings(settings);
    }
}

bool WelcomePluginView::eventFilter(QObject *watched, QEvent *event)
{
    if (!event) {
        return false;
    }

    // 1. Track window activation for accurate idle-aware local coding time
    if (watched == m_hostWindow && m_plugin && m_plugin->tracker()) {
        if (event->type() == QEvent::WindowActivate) {
            m_plugin->tracker()->setWindowActive(true);
            m_plugin->tracker()->recordActivity();
        } else if (event->type() == QEvent::WindowDeactivate) {
            m_plugin->tracker()->setWindowActive(false);
        }
    }

    // 2. Keep attached overlay perfectly sized over Kate's native WelcomeView
    if (auto *wv = qobject_cast<QWidget *>(watched); wv && m_overlays.contains(wv)) {
        const QPointer<WelcomeDashboardWidget> ov = m_overlays.value(wv);
        if (ov) {
            if (event->type() == QEvent::Resize) {
                ov->setGeometry(wv->rect());
                ov->raise();
            } else if (event->type() == QEvent::Show) {
                ov->setGeometry(wv->rect());
                ov->raise();
                ov->show();
                ov->refreshAll();
            }
        }
        return false;
    }

    // 3. Detect newly created or re-shown Kate WelcomeView widgets belonging to our window
    if (m_plugin && m_plugin->settings().replaceDefaultWelcome
        && (event->type() == QEvent::Show || event->type() == QEvent::ChildPolished)) {
        QObject *target = watched;
        if (event->type() == QEvent::ChildPolished) {
            target = static_cast<QChildEvent *>(event)->child();
        }
        if (isKateDefaultWelcomeWidget(target)) {
            auto *wv = static_cast<QWidget *>(target);
            if (!m_hostWindow || wv->window() == m_hostWindow) {
                QPointer<QWidget> wvPtr(wv);
                QTimer::singleShot(0, this, [this, wvPtr]() {
                    if (wvPtr && m_plugin && m_plugin->settings().replaceDefaultWelcome) {
                        attachOverlayToWelcomeView(wvPtr);
                    }
                });
            }
        }
    }

    // 4. Record keyboard/mouse activity inside our host window for CodingTracker
    if (m_plugin && m_plugin->tracker()
        && (event->type() == QEvent::KeyPress || event->type() == QEvent::MouseButtonPress)) {
        if (auto *w = qobject_cast<QWidget *>(watched)) {
            if (!m_hostWindow || w->window() == m_hostWindow) {
                m_plugin->tracker()->recordActivity();
            }
        }
    }

    return QObject::eventFilter(watched, event);
}

void WelcomePluginView::scanAndAttachWelcomeViews()
{
    if (!m_plugin || !m_plugin->settings().replaceDefaultWelcome || !m_mainWindow) {
        return;
    }
    if (QWidget *aw = m_mainWindow->activeWidget(); isKateDefaultWelcomeWidget(aw)) {
        attachOverlayToWelcomeView(aw);
    }
    if (m_hostWindow) {
        const auto children = m_hostWindow->findChildren<QWidget *>();
        for (QWidget *w : children) {
            if (isKateDefaultWelcomeWidget(w)) {
                attachOverlayToWelcomeView(w);
            }
        }
    }
}

void WelcomePluginView::hideTerminalOnStartupIfVisible()
{
    if (m_didHideTerminalOnStartup || !m_plugin || !m_plugin->settings().hideTerminalOnStartup || !m_hostWindow) {
        return;
    }

    // Check whether Kate's embedded Terminal (KateConsole) is visibly open right after startup
    bool terminalVisible = false;
    const auto children = m_hostWindow->findChildren<QWidget *>();
    for (QWidget *w : children) {
        if (!w || !w->isVisible()) {
            continue;
        }
        const QByteArray cls = w->metaObject()->className();
        const QString obj = w->objectName().toLower();
        if (cls.contains("KateConsole") || obj.contains(QStringLiteral("katekonsole"))) {
            terminalVisible = true;
            break;
        }
    }
    if (!terminalVisible) {
        return;
    }

    if (QAction *toggleVis = findKateAction(m_mainWindow, {QStringLiteral("katekonsole_tools_toggle_visibility")})) {
        m_didHideTerminalOnStartup = true;
        toggleVis->trigger();
    }
}

void WelcomePluginView::attachOverlayToWelcomeView(QWidget *welcomeView)
{
    if (!welcomeView || !m_plugin || !m_plugin->settings().replaceDefaultWelcome) {
        return;
    }
    auto it = m_overlays.find(welcomeView);
    if (it != m_overlays.end() && it.value()) {
        it.value()->setGeometry(welcomeView->rect());
        it.value()->raise();
        it.value()->show();
        return;
    }

    auto *dash = new WelcomeDashboardWidget(m_plugin->tracker(), m_plugin->settings(), welcomeView);
    wireDashboardSignals(dash);
    dash->setGeometry(welcomeView->rect());
    dash->raise();
    dash->show();

    welcomeView->installEventFilter(this);
    m_overlays.insert(welcomeView, dash);

    connect(welcomeView, &QObject::destroyed, this, [this, welcomeView]() {
        m_overlays.remove(welcomeView);
    });
}

void WelcomePluginView::detachAllOverlays()
{
    const auto keys = m_overlays.keys();
    for (QWidget *wv : keys) {
        if (wv) {
            wv->removeEventFilter(this);
        }
        const QPointer<WelcomeDashboardWidget> ov = m_overlays.take(wv);
        if (ov) {
            ov->hide();
            ov->deleteLater();
        }
    }
}

void WelcomePluginView::openDashboardTab()
{
    if (!m_mainWindow || !m_plugin) {
        return;
    }
    if (m_tabDashboard) {
        m_mainWindow->activateWidget(m_tabDashboard);
        m_tabDashboard->refreshAll();
        return;
    }

    auto *dash = new WelcomeDashboardWidget(m_plugin->tracker(), m_plugin->settings());
    wireDashboardSignals(dash);
    m_tabDashboard = dash;
    if (m_mainWindow->addWidget(dash)) {
        m_mainWindow->activateWidget(dash);
        dash->refreshAll();
    } else {
        dash->deleteLater();
        m_tabDashboard = nullptr;
    }
}

void WelcomePluginView::wireDashboardSignals(WelcomeDashboardWidget *dash)
{
    if (!dash) {
        return;
    }
    connect(dash, &WelcomeDashboardWidget::newFileRequested, this, [this]() {
        if (QAction *a = findKateAction(m_mainWindow, {QStringLiteral("file_new")})) {
            a->trigger();
        } else if (m_mainWindow) {
            m_mainWindow->openUrl(QUrl());
        }
    });
    connect(dash, &WelcomeDashboardWidget::newNotebookRequested, this, &WelcomePluginView::createNewNotebook);
    connect(dash, &WelcomeDashboardWidget::openFileRequested, this, [this]() {
        if (QAction *a = findKateAction(m_mainWindow, {QStringLiteral("file_open")})) {
            a->trigger();
            return;
        }
        const QString file = QFileDialog::getOpenFileName(m_hostWindow, QStringLiteral("Open File"), QDir::homePath());
        if (!file.isEmpty() && m_mainWindow) {
            m_mainWindow->openUrl(QUrl::fromLocalFile(file));
        }
    });
    connect(dash, &WelcomeDashboardWidget::openFolderDialogRequested, this, [this]() {
        const QString startDir = QDir(QDir::homePath() + QStringLiteral("/Documents/repos")).exists()
            ? (QDir::homePath() + QStringLiteral("/Documents/repos"))
            : QDir::homePath();
        const QString picked = QFileDialog::getExistingDirectory(m_hostWindow, QStringLiteral("Open Project Folder"), startDir);
        if (!picked.isEmpty()) {
            openFolderInKate(picked);
        }
    });
    connect(dash, &WelcomeDashboardWidget::openFolderPathRequested, this, &WelcomePluginView::openFolderInKate);
    connect(dash, &WelcomeDashboardWidget::openFilePathRequested, this, [this](const QString &filePath) {
        if (!m_mainWindow || filePath.isEmpty()) {
            return;
        }
        if (m_plugin && m_plugin->tracker()) {
            WelcomeStorage::recordRecentFile(m_plugin->tracker()->stats(), filePath);
            const QString gitRoot = findGitRootUpward(filePath);
            if (!gitRoot.isEmpty()) {
                WelcomeStorage::recordProjectVisit(m_plugin->tracker()->stats(), gitRoot);
            }
            WelcomeStorage::saveStats(m_plugin->tracker()->stats());
        }
        m_mainWindow->openUrl(QUrl::fromLocalFile(filePath));
    });
    connect(dash, &WelcomeDashboardWidget::manageSessionsRequested, this, [this]() {
        if (QAction *a = findKateAction(m_mainWindow, {QStringLiteral("sessions_manage"), QStringLiteral("sessions_open")})) {
            a->trigger();
        }
    });
    connect(dash, &WelcomeDashboardWidget::openSessionRequested, this, [](const QString &sessionName) {
        if (!sessionName.isEmpty()) {
            QProcess::startDetached(QStringLiteral("kate"), {QStringLiteral("-s"), sessionName});
        }
    });
    connect(dash, &WelcomeDashboardWidget::openCopilotPanelRequested, this, [this]() {
        if (QAction *a = findKateAction(m_mainWindow,
                                        {QStringLiteral("kate_copilot_focus_chat"),
                                         QStringLiteral("kate_copilot_toggle_chat"),
                                         QStringLiteral("kate_copilot_open_chat")})) {
            a->trigger();
        }
    });
    connect(dash, &WelcomeDashboardWidget::openContainersPanelRequested, this, [this]() {
        if (QAction *a = findKateAction(m_mainWindow, {QStringLiteral("kate_containers_show")})) {
            a->trigger();
        }
    });
    connect(dash, &WelcomeDashboardWidget::openSettingsRequested, this, [this]() {
        if (QAction *a = findKateAction(m_mainWindow, {QStringLiteral("options_configure")})) {
            a->trigger();
        }
    });
}

void WelcomePluginView::onViewChanged(KTextEditor::View *view)
{
    if (m_trackedView && m_trackedView != view) {
        disconnect(m_trackedView, nullptr, this, nullptr);
    }
    if (m_trackedDoc) {
        disconnect(m_trackedDoc, nullptr, this, nullptr);
        m_trackedDoc = nullptr;
    }

    m_trackedView = view;
    if (!view || !m_plugin || !m_plugin->tracker()) {
        if (m_plugin && m_plugin->settings().replaceDefaultWelcome) {
            QTimer::singleShot(30, this, &WelcomePluginView::scanAndAttachWelcomeViews);
        }
        return;
    }

    KTextEditor::Document *doc = view->document();
    m_trackedDoc = doc;

    auto syncDocInfo = [this]() {
        if (!m_trackedDoc || !m_plugin || !m_plugin->tracker()) {
            return;
        }
        const QString filePath = m_trackedDoc->url().isLocalFile() ? m_trackedDoc->url().toLocalFile() : QString();
        m_plugin->tracker()->setActiveDocument(m_trackedDoc->highlightingMode(), filePath);
        if (!filePath.isEmpty()) {
            const QString gitRoot = findGitRootUpward(filePath);
            if (!gitRoot.isEmpty()) {
                WelcomeStorage::recordProjectVisit(m_plugin->tracker()->stats(), gitRoot);
            }
        }
    };
    syncDocInfo();

    connect(view, &KTextEditor::View::cursorPositionChanged, this, [this]() {
        if (m_plugin && m_plugin->tracker()) {
            m_plugin->tracker()->recordActivity();
        }
    });
    if (doc) {
        connect(doc, &KTextEditor::Document::textChanged, this, [this]() {
            if (m_plugin && m_plugin->tracker()) {
                m_plugin->tracker()->recordActivity();
            }
        });
        connect(doc, &KTextEditor::Document::documentUrlChanged, this, syncDocInfo);
        connect(doc, &KTextEditor::Document::highlightingModeChanged, this, syncDocInfo);
    }
}

void WelcomePluginView::connectFileExplorerPlugin()
{
    if (m_explorerConnected || !m_mainWindow) {
        return;
    }
    QObject *feView = m_mainWindow->pluginView(QStringLiteral("katefileexplorerplugin"));
    if (!feView) {
        return;
    }
    m_explorerConnected = true;
    const QString curRoot = feView->property("rootPath").toString();
    if (!curRoot.isEmpty() && m_plugin && m_plugin->tracker()) {
        WelcomeStorage::recordProjectVisit(m_plugin->tracker()->stats(), curRoot);
    }
    connect(feView, SIGNAL(rootPathChanged(QString)), this, SLOT(onExplorerRootChanged(QString)), Qt::UniqueConnection);
}

void WelcomePluginView::onExplorerRootChanged(const QString &path)
{
    if (path.isEmpty() || !m_plugin || !m_plugin->tracker()) {
        return;
    }
    WelcomeStorage::recordProjectVisit(m_plugin->tracker()->stats(), path);
    WelcomeStorage::saveStats(m_plugin->tracker()->stats());
}

void WelcomePluginView::openFolderInKate(const QString &dirPath)
{
    const QString clean = QDir::cleanPath(dirPath.trimmed());
    if (clean.isEmpty() || !QDir(clean).exists()) {
        return;
    }

    if (m_plugin && m_plugin->tracker()) {
        WelcomeStorage::recordProjectVisit(m_plugin->tracker()->stats(), clean);
        WelcomeStorage::saveStats(m_plugin->tracker()->stats());
    }

    bool openedInExplorer = false;
    if (m_mainWindow) {
        if (QObject *feView = m_mainWindow->pluginView(QStringLiteral("katefileexplorerplugin"))) {
            openedInExplorer = QMetaObject::invokeMethod(feView, "openFolder", Qt::DirectConnection, Q_ARG(QString, clean));
        }
        if (!openedInExplorer) {
            // Fall back to Kate's native folder opening
            m_mainWindow->openUrl(QUrl::fromLocalFile(clean));
        }
    }

    for (const QPointer<WelcomeDashboardWidget> &ov : std::as_const(m_overlays)) {
        if (ov) {
            ov->refreshAll();
        }
    }
    if (m_tabDashboard) {
        m_tabDashboard->refreshAll();
    }
}

void WelcomePluginView::createNewNotebook()
{
    const QString startDir = QDir(QDir::homePath() + QStringLiteral("/Documents/repos")).exists()
        ? (QDir::homePath() + QStringLiteral("/Documents/repos"))
        : QDir::homePath();
    QString target = QFileDialog::getSaveFileName(
        m_hostWindow,
        QStringLiteral("Create New Jupyter Notebook"),
        QDir(startDir).filePath(QStringLiteral("untitled.ipynb")),
        QStringLiteral("Jupyter Notebooks (*.ipynb)"));
    if (target.isEmpty()) {
        return;
    }
    if (!target.endsWith(QStringLiteral(".ipynb"), Qt::CaseInsensitive)) {
        target += QStringLiteral(".ipynb");
    }

    QFile f(target);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(m_hostWindow, QStringLiteral("New Notebook"), QStringLiteral("Could not create '%1'.").arg(target));
        return;
    }
    const QByteArray emptyNb =
        "{\n"
        " \"cells\": [\n"
        "  {\n"
        "   \"cell_type\": \"code\",\n"
        "   \"execution_count\": null,\n"
        "   \"metadata\": {},\n"
        "   \"outputs\": [],\n"
        "   \"source\": []\n"
        "  }\n"
        " ],\n"
        " \"metadata\": {\n"
        "  \"kernelspec\": {\n"
        "   \"display_name\": \"Python 3\",\n"
        "   \"language\": \"python\",\n"
        "   \"name\": \"python3\"\n"
        "  },\n"
        "  \"language_info\": {\n"
        "   \"name\": \"python\"\n"
        "  }\n"
        " },\n"
        " \"nbformat\": 4,\n"
        " \"nbformat_minor\": 5\n"
        "}\n";
    f.write(emptyNb);
    f.close();

    if (m_mainWindow) {
        m_mainWindow->openUrl(QUrl::fromLocalFile(target));
    }
}

K_PLUGIN_FACTORY_WITH_JSON(WelcomePluginFactory, "katewelcomeplugin.json", registerPlugin<WelcomePlugin>();)

#include "plugin.moc"
