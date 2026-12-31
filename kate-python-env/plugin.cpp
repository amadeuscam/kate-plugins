#include "envdetector.h"

#include <KActionCollection>
#include <KPluginFactory>
#include <KTextEditor/Document>
#include <KTextEditor/MainWindow>
#include <KTextEditor/Plugin>
#include <KTextEditor/View>
#include <KXMLGUIClient>
#include <KXMLGUIFactory>
#ifdef HAVE_KF6_TERMINAL_INTERFACE
#include <kde_terminal_interface.h>
#endif

#include <QAction>
#include <QApplication>
#include <QBoxLayout>
#include <QClipboard>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QIcon>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QtConcurrent/QtConcurrentRun>
#include <functional>
#include <memory>

class PythonEnvView : public QObject, public KXMLGUIClient
{
    Q_OBJECT

public:
    PythonEnvView(KTextEditor::Plugin *plugin, KTextEditor::MainWindow *mainWindow)
        : QObject(mainWindow)
        , m_mainWindow(mainWindow)
    {
        Q_UNUSED(plugin);

        auto *selectAct = actionCollection()->addAction(QStringLiteral("kate_python_env_select"));
        selectAct->setText(QStringLiteral("Python: Select Environment / Interpreter…"));
        connect(selectAct, &QAction::triggered, this, &PythonEnvView::showEnvMenu);

        auto *activateTermAct = actionCollection()->addAction(QStringLiteral("kate_python_env_activate_terminal"));
        activateTermAct->setText(QStringLiteral("Python: Activate Environment in Embedded Terminal"));
        connect(activateTermAct, &QAction::triggered, this, [this]() {
            activateInEmbeddedTerminal(true);
        });

        if (m_mainWindow->guiFactory()) {
            m_mainWindow->guiFactory()->addClient(this);
        }

        setupStatusBarWidget();

        connect(m_mainWindow, &KTextEditor::MainWindow::viewChanged, this, [this](KTextEditor::View *v) {
            connectToKateProjectPlugin();
            updateProjectFromContext(v);
        });

        connectToKateProjectPlugin();
        updateProjectFromContext(m_mainWindow->activeView());

        // Retry project plugin hook in case kateprojectplugin loads slightly after us
        QTimer::singleShot(350, this, [this]() {
            connectToKateProjectPlugin();
            onKateProjectChanged();
        });
        QTimer::singleShot(1400, this, [this]() {
            connectToKateProjectPlugin();
            onKateProjectChanged();
        });
    }

    ~PythonEnvView() override
    {
        if (m_mainWindow && m_mainWindow->guiFactory()) {
            m_mainWindow->guiFactory()->removeClient(this);
        }
        delete m_statusButton.data();
    }

private Q_SLOTS:
    void onKateProjectChanged()
    {
        connectToKateProjectPlugin();
        const QString projBase = activeKateProjectBaseDir();
        if (!projBase.isEmpty()) {
            setProjectRoot(projBase);
            return;
        }
        updateProjectFromContext(m_mainWindow ? m_mainWindow->activeView() : nullptr);
    }

    void showEnvMenu()
    {
        if (!m_statusButton) {
            return;
        }
        // Kick off an async background refresh without blocking menu open
        refreshEnvironments();

        QMenu menu(m_statusButton);

        QAction *hdr = menu.addAction(
            m_projectRoot.isEmpty()
                ? QStringLiteral("Python Environment (no project)")
                : QStringLiteral("Python Environment · %1").arg(QFileInfo(m_projectRoot).fileName()));
        hdr->setEnabled(false);
        menu.addSeparator();

        auto addEnvAction = [&](const PythonEnv &env) {
            const QString tag = env.kind.isEmpty() ? QString() : QStringLiteral(" [%1]").arg(env.kind);
            const QString label = QStringLiteral("%1%2").arg(env.displayLabel(), tag);
            QAction *act = menu.addAction(label);
            act->setCheckable(true);
            act->setChecked(EnvDetector::normalizePath(env.pythonPath) == EnvDetector::normalizePath(m_activeEnv.pythonPath));
            act->setToolTip(env.pythonPath);
            connect(act, &QAction::triggered, this, [this, env]() {
                selectEnvironment(env, true);
            });
        };

        bool hasProjectLocal = false;
        for (const auto &env : m_envs) {
            if (env.isProjectLocal) {
                hasProjectLocal = true;
                addEnvAction(env);
            }
        }
        if (hasProjectLocal) {
            menu.addSeparator();
        }
        for (const auto &env : m_envs) {
            if (!env.isProjectLocal) {
                addEnvAction(env);
            }
        }

        menu.addSeparator();

        if (!EnvDetector::activationCommand(m_activeEnv).isEmpty()) {
            QAction *termAct = menu.addAction(QIcon::fromTheme(QStringLiteral("utilities-terminal")),
                                              QStringLiteral("Activate in Embedded Terminal"));
            connect(termAct, &QAction::triggered, this, [this]() {
                activateInEmbeddedTerminal(true);
            });
        }

        if (QAction *restartLsp = findKateAction(QStringLiteral("lspclient_restart_server"))) {
            QAction *lspAct = menu.addAction(QIcon::fromTheme(QStringLiteral("view-refresh")),
                                             QStringLiteral("Restart LSP Server with This Environment"));
            connect(lspAct, &QAction::triggered, this, [restartLsp]() {
                restartLsp->trigger();
            });
        }

        if (!m_projectRoot.isEmpty()) {
            const bool hasUv = !QStandardPaths::findExecutable(QStringLiteral("uv")).isEmpty();
            QAction *createVenvAct = menu.addAction(
                QIcon::fromTheme(QStringLiteral("folder-new")),
                hasUv ? QStringLiteral("Create .venv here (with uv)…") : QStringLiteral("Create .venv here (python3 -m venv)…"));
            connect(createVenvAct, &QAction::triggered, this, &PythonEnvView::createProjectVenv);
        }

        QAction *browseAct = menu.addAction(QIcon::fromTheme(QStringLiteral("document-open")),
                                            QStringLiteral("Choose Interpreter Manually…"));
        connect(browseAct, &QAction::triggered, this, &PythonEnvView::chooseCustomInterpreter);

        if (!m_activeEnv.pythonPath.isEmpty()) {
            QAction *copyAct = menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy")),
                                              QStringLiteral("Copy Interpreter Path"));
            connect(copyAct, &QAction::triggered, this, [this]() {
                if (QApplication::clipboard()) {
                    QApplication::clipboard()->setText(m_activeEnv.pythonPath);
                }
            });
        }

        QAction *refreshAct = menu.addAction(QIcon::fromTheme(QStringLiteral("view-refresh")),
                                             QStringLiteral("Refresh Environments"));
        connect(refreshAct, &QAction::triggered, this, [this]() { refreshEnvironments(); });

        menu.exec(m_statusButton->mapToGlobal(QPoint(0, -menu.sizeHint().height())));
    }

private:
    void setupStatusBarWidget()
    {
        if (!m_mainWindow || !m_mainWindow->window()) {
            return;
        }
        m_statusButton = new QToolButton(m_mainWindow->window());
        m_statusButton->setObjectName(QStringLiteral("katePythonEnvStatusButton"));
        m_statusButton->setAutoRaise(true);
        m_statusButton->setFocusPolicy(Qt::NoFocus);
        m_statusButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
        m_statusButton->setText(QStringLiteral("Py: —"));
        m_statusButton->setFixedHeight(m_statusButton->sizeHint().height());
        connect(m_statusButton, &QToolButton::clicked, this, &PythonEnvView::showEnvMenu);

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
        m_statusButton->setVisible(inserted);
    }

    void connectToKateProjectPlugin()
    {
        if (!m_mainWindow || m_kateProjectView) {
            return;
        }
        QObject *projView = m_mainWindow->pluginView(QStringLiteral("kateprojectplugin"));
        if (!projView) {
            return;
        }
        m_kateProjectView = projView;
        const QMetaObject *mo = projView->metaObject();
        if (mo->indexOfSignal("projectFileNameChanged()") >= 0) {
            connect(projView, SIGNAL(projectFileNameChanged()), this, SLOT(onKateProjectChanged()));
        }
        if (mo->indexOfSignal("projectMapChanged()") >= 0) {
            connect(projView, SIGNAL(projectMapChanged()), this, SLOT(onKateProjectChanged()));
        }
        if (mo->indexOfSignal("pluginProjectAdded(QString,QString)") >= 0) {
            connect(projView, SIGNAL(pluginProjectAdded(QString,QString)), this, SLOT(onKateProjectChanged()));
        }
    }

    QString activeKateProjectBaseDir() const
    {
        if (!m_kateProjectView) {
            return QString();
        }
        const QString baseDir = EnvDetector::normalizePath(m_kateProjectView->property("projectBaseDir").toString());
        return (!baseDir.isEmpty() && QFileInfo(baseDir).isDir()) ? baseDir : QString();
    }

    static QString detectProjectRootForFile(const QString &filePath)
    {
        if (filePath.isEmpty()) {
            return QString();
        }
        QDir dir = QFileInfo(filePath).absoluteDir();
        const QString fallback = dir.absolutePath();
        for (int depth = 0; depth < 8; ++depth) {
            if (dir.exists(QStringLiteral("pyproject.toml"))
                || dir.exists(QStringLiteral(".venv"))
                || dir.exists(QStringLiteral("venv"))
                || dir.exists(QStringLiteral(".git"))) {
                return dir.absolutePath();
            }
            if (!dir.cdUp()) {
                break;
            }
        }
        return fallback;
    }

    void updateProjectFromContext(KTextEditor::View *view)
    {
        const QString kateProj = activeKateProjectBaseDir();
        if (!kateProj.isEmpty()) {
            setProjectRoot(kateProj);
            return;
        }
        if (view && view->document() && view->document()->url().isLocalFile()) {
            const QString fileRoot = detectProjectRootForFile(view->document()->url().toLocalFile());
            if (!fileRoot.isEmpty()) {
                setProjectRoot(fileRoot);
                return;
            }
        }
        if (m_envs.isEmpty()) {
            refreshEnvironments();
        }
    }

    void setProjectRoot(const QString &root)
    {
        const QString clean = EnvDetector::normalizePath(root);
        if (clean.isEmpty() || clean == m_projectRoot) {
            return;
        }
        m_projectRoot = clean;
        refreshEnvironments();
    }

    void refreshEnvironments(const QString &selectVenvAfter = QString())
    {
        QSettings settings(QStringLiteral("kate-plugins"), QStringLiteral("kate-python-env"));
        const QStringList customPaths = settings.value(QStringLiteral("customInterpreters")).toStringList();
        const QString projectRoot = m_projectRoot;
        const quint64 gen = ++m_discoverGen;
        QPointer<PythonEnvView> self(this);

        (void)QtConcurrent::run([self, gen, projectRoot, customPaths, selectVenvAfter]() {
            const QList<PythonEnv> discovered = EnvDetector::discoverEnvironments(projectRoot, customPaths);
            if (!self) {
                return;
            }
            QMetaObject::invokeMethod(
                self,
                [self, gen, projectRoot, discovered, selectVenvAfter]() {
                    if (!self || gen != self->m_discoverGen) {
                        return;
                    }
                    self->applyDiscoveredEnvironments(projectRoot, discovered, selectVenvAfter);
                },
                Qt::QueuedConnection);
        });
    }

    void applyDiscoveredEnvironments(const QString &projectRoot,
                                     const QList<PythonEnv> &discovered,
                                     const QString &selectVenvAfter)
    {
        m_envs = discovered;

        if (!selectVenvAfter.isEmpty()) {
            const QString normTarget = EnvDetector::normalizePath(selectVenvAfter);
            for (const auto &env : m_envs) {
                if (EnvDetector::normalizePath(env.venvDir) == normTarget) {
                    selectEnvironment(env, true);
                    return;
                }
            }
        }

        // Restore saved selection for this project, otherwise pick first project-local venv, else first env
        QSettings settings(QStringLiteral("kate-plugins"), QStringLiteral("kate-python-env"));
        const QString savedKey = projectRoot.isEmpty() ? QStringLiteral("global") : projectRoot;
        const QString savedPy = settings.value(QStringLiteral("selected/") + savedKey).toString();

        PythonEnv chosen;
        if (!savedPy.isEmpty()) {
            const QString cleanSaved = EnvDetector::normalizePath(savedPy);
            for (const auto &env : m_envs) {
                if (EnvDetector::normalizePath(env.pythonPath) == cleanSaved) {
                    chosen = env;
                    break;
                }
            }
        }
        if (chosen.pythonPath.isEmpty() && !m_envs.isEmpty()) {
            chosen = m_envs.first();
        }
        if (!chosen.pythonPath.isEmpty()) {
            selectEnvironment(chosen, false);
        } else {
            updateStatusButton();
        }
    }

    void selectEnvironment(const PythonEnv &env, bool userInitiated)
    {
        m_activeEnv = env;

        // Export VIRTUAL_ENV in Kate's process so new terminal tabs and LSP servers inherit it
        if (!env.venvDir.isEmpty()) {
            qputenv("VIRTUAL_ENV", env.venvDir.toUtf8());
        } else {
            qunsetenv("VIRTUAL_ENV");
        }

        if (m_mainWindow) {
            m_mainWindow->setProperty("_katePythonInterpreter", env.pythonPath);
            m_mainWindow->setProperty("_katePythonVenvDir", env.venvDir);
        }

        QSettings settings(QStringLiteral("kate-plugins"), QStringLiteral("kate-python-env"));
        const QString savedKey = m_projectRoot.isEmpty() ? QStringLiteral("global") : m_projectRoot;
        settings.setValue(QStringLiteral("selected/") + savedKey, env.pythonPath);

        updateStatusButton();

        if (userInitiated) {
            // If Kate's embedded terminal is already open and idle, activate the venv there automatically
            activateInEmbeddedTerminal(false);
        }
    }

    void updateStatusButton()
    {
        if (!m_statusButton) {
            return;
        }
        if (m_activeEnv.pythonPath.isEmpty()) {
            m_statusButton->setText(QStringLiteral("Py: —"));
            m_statusButton->setToolTip(QStringLiteral("Python Environment Selector — click to choose interpreter"));
            return;
        }

        const QString label = QStringLiteral("Py %1").arg(m_activeEnv.displayLabel());
        m_statusButton->setText(label);

        QStringList tip;
        tip << QStringLiteral("<b>Active Python Environment</b>");
        tip << QStringLiteral("Interpreter: <code>%1</code>").arg(m_activeEnv.pythonPath.toHtmlEscaped());
        tip << QStringLiteral("Type: %1").arg(m_activeEnv.kind.toHtmlEscaped());
        if (!m_projectRoot.isEmpty()) {
            tip << QStringLiteral("Project: <code>%1</code>").arg(m_projectRoot.toHtmlEscaped());
        }
        tip << QStringLiteral("<i>Click to switch environment or activate in terminal</i>");
        m_statusButton->setToolTip(tip.join(QStringLiteral("<br/>")));
    }

    QAction *findKateAction(const QString &name) const
    {
        if (!m_mainWindow || !m_mainWindow->guiFactory()) {
            return nullptr;
        }
        const auto clients = m_mainWindow->guiFactory()->clients();
        for (KXMLGUIClient *client : clients) {
            if (!client || !client->actionCollection()) {
                continue;
            }
            if (QAction *act = client->actionCollection()->action(name)) {
                return act;
            }
        }
        return nullptr;
    }

    void activateInEmbeddedTerminal(bool openIfHidden)
    {
#ifdef HAVE_KF6_TERMINAL_INTERFACE
        const QString cmd = EnvDetector::activationCommand(m_activeEnv);
        if (cmd.isEmpty() || !m_mainWindow || !m_mainWindow->window()) {
            return;
        }

        // Konsole::Part (which implements TerminalInterface) is a direct QObject child of
        // KateConsole (inside KateMainWindow), NOT a child of Konsole's internal QTabWidget.
        auto findTerminal = [this]() -> QPair<TerminalInterface *, QWidget *> {
            if (!m_mainWindow || !m_mainWindow->window()) {
                return {nullptr, nullptr};
            }
            const auto objs = m_mainWindow->window()->findChildren<QObject *>();
            TerminalInterface *fallbackTi = nullptr;
            QWidget *fallbackHost = nullptr;
            for (QObject *obj : objs) {
                if (auto *ti = qobject_cast<TerminalInterface *>(obj)) {
                    QWidget *host = qobject_cast<QWidget *>(obj->parent());
                    if (host && host->isVisible()) {
                        return {ti, host};
                    }
                    if (!fallbackTi) {
                        fallbackTi = ti;
                        fallbackHost = host;
                    }
                }
            }
            return {fallbackTi, fallbackHost};
        };

        auto trySendWhenReady = [this, findTerminal, cmd](int attemptsLeft, bool forceSend) {
            auto runner = std::make_shared<std::function<void(int)>>();
            *runner = [this, findTerminal, cmd, forceSend, runner](int remaining) {
                auto [ti, host] = findTerminal();
                if (ti && ti->terminalProcessId() > 0) {
                    const bool idle = (ti->foregroundProcessId() <= 0);
                    if (idle || forceSend) {
                        ti->sendInput(QStringLiteral(" %1\n").arg(cmd));
                        if (host) {
                            host->setFocus();
                        }
                    } else if (QAction *newTabAct = findKateAction(QStringLiteral("katekonsole_tools_new_tab"))) {
                        newTabAct->trigger();
                        QTimer::singleShot(300, this, [findTerminal, cmd]() {
                            auto [ti2, host2] = findTerminal();
                            if (ti2) {
                                ti2->sendInput(QStringLiteral(" %1\n").arg(cmd));
                                if (host2) {
                                    host2->setFocus();
                                }
                            }
                        });
                    }
                    return;
                }
                if (remaining > 0) {
                    QTimer::singleShot(150, this, [runner, remaining]() {
                        (*runner)(remaining - 1);
                    });
                }
            };
            (*runner)(attemptsLeft);
        };

        auto [ti, host] = findTerminal();
        const bool isVisible = (host && host->isVisible());

        if (!isVisible) {
            if (!openIfHidden) {
                return;
            }
            QAction *showAct = findKateAction(QStringLiteral("katekonsole_tools_toggle_focus"));
            if (!showAct) {
                showAct = findKateAction(QStringLiteral("katekonsole_tools_toggle_visibility"));
            }
            if (showAct) {
                showAct->trigger();
                QTimer::singleShot(180, this, [trySendWhenReady]() {
                    trySendWhenReady(12, false);
                });
            }
            return;
        }

        if (ti && ti->terminalProcessId() > 0) {
            if (ti->foregroundProcessId() > 0 && openIfHidden) {
                if (QAction *newTabAct = findKateAction(QStringLiteral("katekonsole_tools_new_tab"))) {
                    newTabAct->trigger();
                    QTimer::singleShot(300, this, [findTerminal, cmd]() {
                        auto [ti2, host2] = findTerminal();
                        if (ti2) {
                            ti2->sendInput(QStringLiteral(" %1\n").arg(cmd));
                            if (host2) {
                                host2->setFocus();
                            }
                        }
                    });
                    return;
                }
            }
            if (ti->foregroundProcessId() <= 0) {
                ti->sendInput(QStringLiteral(" %1\n").arg(cmd));
                if (host && openIfHidden) {
                    host->setFocus();
                }
            }
        } else if (openIfHidden) {
            trySendWhenReady(10, false);
        }
#else
        Q_UNUSED(openIfHidden);
#endif
    }

    void chooseCustomInterpreter()
    {
        const QString startDir = m_projectRoot.isEmpty() ? QDir::homePath() : m_projectRoot;
        const QString chosen = QFileDialog::getOpenFileName(
            m_mainWindow ? m_mainWindow->window() : nullptr,
            QStringLiteral("Select Python Executable"),
            startDir);
        if (chosen.isEmpty()) {
            return;
        }
        const QString clean = EnvDetector::normalizePath(chosen);
        QSettings settings(QStringLiteral("kate-plugins"), QStringLiteral("kate-python-env"));
        QStringList custom = settings.value(QStringLiteral("customInterpreters")).toStringList();
        if (!custom.contains(clean)) {
            custom.append(clean);
            settings.setValue(QStringLiteral("customInterpreters"), custom);
        }
        PythonEnv env = EnvDetector::inspectInterpreter(clean, m_projectRoot, QStringLiteral("custom"));
        if (env.version.isEmpty()) {
            env.version = EnvDetector::detectVersionExact(clean);
        }
        selectEnvironment(env, true);
        refreshEnvironments();
    }

    void createProjectVenv()
    {
        if (m_projectRoot.isEmpty()) {
            return;
        }
        const QString targetVenv = QDir(m_projectRoot).filePath(QStringLiteral(".venv"));
        if (QFileInfo::exists(targetVenv)) {
            QMessageBox::information(m_mainWindow ? m_mainWindow->window() : nullptr,
                                     QStringLiteral("Create .venv"),
                                     QStringLiteral("An environment already exists at %1.").arg(targetVenv));
            return;
        }

        const QString uvBin = QStandardPaths::findExecutable(QStringLiteral("uv"));
        const QString prog = uvBin.isEmpty() ? QStringLiteral("python3") : uvBin;
        const QStringList args = uvBin.isEmpty()
            ? QStringList{QStringLiteral("-m"), QStringLiteral("venv"), targetVenv}
            : QStringList{QStringLiteral("venv"), targetVenv};

        if (m_statusButton) {
            m_statusButton->setText(QStringLiteral("Py: creating .venv…"));
        }

        auto *proc = new QProcess(this);
        proc->setWorkingDirectory(m_projectRoot);
        connect(proc, &QProcess::finished, this, [this, proc, targetVenv](int exitCode, QProcess::ExitStatus exitStatus) {
            const QString errOut = QString::fromUtf8(proc->readAllStandardError()).trimmed();
            proc->deleteLater();
            if (exitStatus == QProcess::NormalExit && exitCode == 0) {
                refreshEnvironments(targetVenv);
            } else {
                updateStatusButton();
                QMessageBox::warning(m_mainWindow ? m_mainWindow->window() : nullptr,
                                     QStringLiteral("Error Creating .venv"),
                                     errOut.isEmpty() ? QStringLiteral("Could not create .venv.") : errOut);
            }
        });
        proc->start(prog, args);
    }

    KTextEditor::MainWindow *m_mainWindow = nullptr;
    QPointer<QObject> m_kateProjectView;
    QPointer<QToolButton> m_statusButton;
    QString m_projectRoot;
    QList<PythonEnv> m_envs;
    PythonEnv m_activeEnv;
    quint64 m_discoverGen = 0;
};

class PythonEnvPlugin : public KTextEditor::Plugin
{
    Q_OBJECT

public:
    explicit PythonEnvPlugin(QObject *parent = nullptr, const QVariantList & = {})
        : KTextEditor::Plugin(parent)
    {
    }

    QObject *createView(KTextEditor::MainWindow *mainWindow) override
    {
        return new PythonEnvView(this, mainWindow);
    }
};

K_PLUGIN_FACTORY_WITH_JSON(PythonEnvPluginFactory, "katepythonenvplugin.json", registerPlugin<PythonEnvPlugin>();)

#include "plugin.moc"
