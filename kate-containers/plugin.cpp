#include "composeutil.h"
#include "containerswidget.h"
#include "engine.h"
#include "logpanel.h"
#include "settings.h"

#include <KActionCollection>
#include <KPluginFactory>
#include <KTextEditor/ConfigPage>
#include <KTextEditor/Document>
#include <KTextEditor/MainWindow>
#include <KTextEditor/Plugin>
#include <KTextEditor/View>
#include <KXMLGUIClient>
#include <KXMLGUIFactory>

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QUrl>
#include <QVBoxLayout>

class ContainersPlugin;

class ContainersConfigPage : public KTextEditor::ConfigPage
{
    Q_OBJECT

public:
    ContainersConfigPage(ContainersPlugin *plugin, QWidget *parent);

    QString name() const override { return QStringLiteral("Contenedores"); }
    QString fullName() const override { return QStringLiteral("Contenedores (Podman / Docker)"); }
    QIcon icon() const override { return QIcon(QStringLiteral(":/icons/containers.svg")); }

public Q_SLOTS:
    void apply() override;
    void reset() override;
    void defaults() override;

private:
    void loadToUi(const ContainersSettings &s);
    ContainersSettings fromUi() const;
    void testConnection();

    ContainersPlugin *m_plugin = nullptr;
    bool m_loading = false;
    QComboBox *m_backend = nullptr;
    QLineEdit *m_socket = nullptr;
    QSpinBox *m_tail = nullptr;
    QSpinBox *m_maxLines = nullptr;
    QCheckBox *m_auto = nullptr;
    QLabel *m_testResult = nullptr;
};

class ContainersPlugin : public KTextEditor::Plugin
{
    Q_OBJECT

public:
    explicit ContainersPlugin(QObject *parent = nullptr, const QVariantList & = {})
        : KTextEditor::Plugin(parent)
        , m_settings(ContainersSettings::load())
    {
    }

    QObject *createView(KTextEditor::MainWindow *mainWindow) override;

    int configPages() const override { return 1; }
    KTextEditor::ConfigPage *configPage(int number, QWidget *parent) override
    {
        return number == 0 ? new ContainersConfigPage(this, parent) : nullptr;
    }

    const ContainersSettings &settings() const { return m_settings; }
    void applySettings(const ContainersSettings &s)
    {
        m_settings = s;
        m_settings.save();
        Q_EMIT settingsChanged(m_settings);
    }

Q_SIGNALS:
    void settingsChanged(const ContainersSettings &settings);

private:
    ContainersSettings m_settings;
};

class ContainersPluginView : public QObject, public KXMLGUIClient
{
    Q_OBJECT

public:
    ContainersPluginView(ContainersPlugin *plugin, KTextEditor::MainWindow *mainWindow)
        : QObject(mainWindow)
        , m_plugin(plugin)
        , m_mainWindow(mainWindow)
    {
        const QIcon icon(QStringLiteral(":/icons/containers.svg"));
        const QIcon logsIcon(QStringLiteral(":/icons/logs.svg"));

        m_logToolView = m_mainWindow->createToolView(plugin,
                                                     QStringLiteral("kate_containers_logs"),
                                                     KTextEditor::MainWindow::Bottom,
                                                     logsIcon,
                                                     QStringLiteral("Logs de contenedores"));
        m_toolView = m_mainWindow->createToolView(plugin, QStringLiteral("kate_containers"), KTextEditor::MainWindow::Left, icon, QStringLiteral("Contenedores"));

        if (m_logToolView) {
            m_logs = new LogPanel(m_logToolView);
            attach(m_logToolView, m_logs);
            connect(m_logs, &LogPanel::activityRequested, this, [this]() {
                if (m_logToolView && m_mainWindow) {
                    m_mainWindow->showToolView(m_logToolView);
                }
            });
        }
        if (m_toolView) {
            m_widget = new ContainersWidget(m_mainWindow, m_logs, m_toolView);
            attach(m_toolView, m_widget);
            connect(m_widget, &ContainersWidget::configureRequested, this, [this]() {
                m_mainWindow->showPluginConfigPage(m_plugin, 0);
            });
            m_widget->applySettings(m_plugin->settings());
        }
        connect(m_plugin, &ContainersPlugin::settingsChanged, this, [this](const ContainersSettings &s) {
            if (m_widget) {
                m_widget->applySettings(s);
            }
        });

        auto addAction = [this](const QString &id, const QString &text, const std::function<void()> &fn, const QKeySequence &key = QKeySequence()) {
            QAction *a = actionCollection()->addAction(id);
            a->setText(text);
            if (!key.isEmpty()) {
                actionCollection()->setDefaultShortcut(a, key);
            }
            connect(a, &QAction::triggered, this, fn);
            return a;
        };

        addAction(QStringLiteral("kate_containers_show"), QStringLiteral("Contenedores: Mostrar panel"), [this]() {
            if (m_toolView) {
                m_mainWindow->showToolView(m_toolView);
            }
            if (m_widget) {
                m_widget->focusTree();
            }
        }, QKeySequence(Qt::ALT | Qt::SHIFT | Qt::Key_D));
        addAction(QStringLiteral("kate_containers_refresh"), QStringLiteral("Contenedores: Actualizar"), [this]() {
            if (m_widget) {
                m_widget->refreshNow();
            }
        });
        addAction(QStringLiteral("kate_containers_run"), QStringLiteral("Contenedores: Ejecutar imagen…"), [this]() {
            if (m_widget) {
                m_widget->runImageDialog();
            }
        });
        addAction(QStringLiteral("kate_containers_pull"), QStringLiteral("Contenedores: Descargar imagen…"), [this]() {
            if (m_widget) {
                m_widget->pullImageDialog();
            }
        });
        addAction(QStringLiteral("kate_containers_build"), QStringLiteral("Contenedores: Construir imagen del Dockerfile activo…"), [this]() {
            buildActive();
        });
        for (const auto &verb : {QStringLiteral("up"), QStringLiteral("down"), QStringLiteral("restart"), QStringLiteral("logs"), QStringLiteral("build")}) {
            addAction(QStringLiteral("kate_containers_compose_") + verb, QStringLiteral("Contenedores: Compose %1 (archivo activo)").arg(verb), [this, verb]() {
                composeActive(verb);
            });
        }

        const auto views = m_mainWindow->views();
        for (KTextEditor::View *v : views) {
            hookView(v);
        }
        connect(m_mainWindow, &KTextEditor::MainWindow::viewCreated, this, &ContainersPluginView::hookView);

        if (m_mainWindow->guiFactory()) {
            m_mainWindow->guiFactory()->addClient(this);
        }
    }

    ~ContainersPluginView() override
    {
        if (m_mainWindow && m_mainWindow->guiFactory()) {
            m_mainWindow->guiFactory()->removeClient(this);
        }
        delete m_toolView.data();
        delete m_logToolView.data();
    }

private:
    static void attach(QWidget *toolView, QWidget *content)
    {
        if (toolView->layout()) {
            toolView->layout()->addWidget(content);
        } else {
            auto *layout = new QVBoxLayout(toolView);
            layout->setContentsMargins(0, 0, 0, 0);
            layout->addWidget(content);
        }
    }

    QString activeFile(KTextEditor::View *view = nullptr) const
    {
        KTextEditor::View *v = view ? view : m_mainWindow->activeView();
        if (!v || !v->document() || !v->document()->url().isLocalFile()) {
            return QString();
        }
        return v->document()->url().toLocalFile();
    }

    void saveIfModified(KTextEditor::View *view)
    {
        KTextEditor::View *v = view ? view : m_mainWindow->activeView();
        if (v && v->document() && v->document()->isModified()) {
            v->document()->documentSave();
        }
    }

    void buildActive(KTextEditor::View *view = nullptr)
    {
        if (!m_widget) {
            return;
        }
        const QString file = activeFile(view);
        if (file.isEmpty() || !isDockerfileName(QFileInfo(file).fileName())) {
            m_widget->notify(QStringLiteral("El archivo activo no es un Dockerfile / Containerfile."), true);
            return;
        }
        saveIfModified(view);
        m_widget->buildDockerfile(file);
    }

    void composeActive(const QString &verb, KTextEditor::View *view = nullptr)
    {
        if (!m_widget) {
            return;
        }
        const QString file = activeFile(view);
        if (file.isEmpty() || !isComposeFileName(QFileInfo(file).fileName())) {
            m_widget->notify(QStringLiteral("El archivo activo no es un compose.yaml / docker-compose.yml."), true);
            return;
        }
        saveIfModified(view);
        m_widget->composeFile(file, verb);
    }

    void hookView(KTextEditor::View *view)
    {
        if (!view) {
            return;
        }
        connect(view, &KTextEditor::View::contextMenuAboutToShow, this, &ContainersPluginView::onContextMenu, Qt::UniqueConnection);
    }

    void onContextMenu(KTextEditor::View *view, QMenu *menu)
    {
        if (!view || !menu) {
            return;
        }
        if (QMenu *old = menu->findChild<QMenu *>(QStringLiteral("kateContainersContextSubmenu"), Qt::FindDirectChildrenOnly)) {
            menu->removeAction(old->menuAction());
            old->deleteLater();
        }
        const QString file = activeFile(view);
        if (file.isEmpty()) {
            return;
        }
        const QString name = QFileInfo(file).fileName();
        const bool isDocker = isDockerfileName(name);
        const bool isCompose = isComposeFileName(name);
        if (!isDocker && !isCompose) {
            return;
        }
        auto *sub = new QMenu(QStringLiteral("Contenedores"), menu);
        sub->setObjectName(QStringLiteral("kateContainersContextSubmenu"));
        sub->setIcon(QIcon(QStringLiteral(":/icons/containers.svg")));
        QPointer<KTextEditor::View> safe(view);
        if (isDocker) {
            sub->addAction(QIcon::fromTheme(QStringLiteral("run-build")), QStringLiteral("Construir imagen…"), this, [this, safe]() {
                if (safe) {
                    buildActive(safe);
                }
            });
        } else {
            for (const auto &entry : {QPair<QString, QString>{QStringLiteral("up"), QStringLiteral("Compose Up (-d)")},
                                       QPair<QString, QString>{QStringLiteral("down"), QStringLiteral("Compose Down")},
                                       QPair<QString, QString>{QStringLiteral("restart"), QStringLiteral("Compose Restart")},
                                       QPair<QString, QString>{QStringLiteral("logs"), QStringLiteral("Compose Logs")},
                                       QPair<QString, QString>{QStringLiteral("build"), QStringLiteral("Compose Build")}}) {
                const QString verb = entry.first;
                sub->addAction(entry.second, this, [this, safe, verb]() {
                    if (safe) {
                        composeActive(verb, safe);
                    }
                });
            }
        }
        menu->addMenu(sub);
    }

    ContainersPlugin *m_plugin = nullptr;
    KTextEditor::MainWindow *m_mainWindow = nullptr;
    QPointer<QWidget> m_toolView;
    QPointer<QWidget> m_logToolView;
    QPointer<LogPanel> m_logs;
    QPointer<ContainersWidget> m_widget;
};

QObject *ContainersPlugin::createView(KTextEditor::MainWindow *mainWindow)
{
    return new ContainersPluginView(this, mainWindow);
}

// ---------------------------------------------------------------- config page

ContainersConfigPage::ContainersConfigPage(ContainersPlugin *plugin, QWidget *parent)
    : KTextEditor::ConfigPage(parent)
    , m_plugin(plugin)
{
    auto *root = new QVBoxLayout(this);

    auto *conn = new QGroupBox(QStringLiteral("Conexión con el motor"), this);
    auto *cf = new QFormLayout(conn);
    m_backend = new QComboBox(conn);
    m_backend->addItem(QStringLiteral("Automático (Podman, luego Docker)"), QStringLiteral("auto"));
    m_backend->addItem(QStringLiteral("Podman"), QStringLiteral("podman"));
    m_backend->addItem(QStringLiteral("Docker"), QStringLiteral("docker"));
    cf->addRow(QStringLiteral("Motor:"), m_backend);
    m_socket = new QLineEdit(conn);
    m_socket->setPlaceholderText(QStringLiteral("automático (p. ej. $XDG_RUNTIME_DIR/podman/podman.sock)"));
    cf->addRow(QStringLiteral("Socket:"), m_socket);
    auto *testRow = new QHBoxLayout();
    auto *testBtn = new QPushButton(QStringLiteral("Probar conexión"), conn);
    m_testResult = new QLabel(conn);
    m_testResult->setWordWrap(true);
    testRow->addWidget(testBtn);
    testRow->addWidget(m_testResult, 1);
    cf->addRow(QString(), testRow);
    root->addWidget(conn);

    auto *beh = new QGroupBox(QStringLiteral("Comportamiento"), this);
    auto *bf = new QFormLayout(beh);
    m_auto = new QCheckBox(QStringLiteral("Actualizar el árbol automáticamente con los eventos del motor"), beh);
    bf->addRow(QString(), m_auto);
    m_tail = new QSpinBox(beh);
    m_tail->setRange(0, 100000);
    m_tail->setSpecialValueText(QStringLiteral("todo el historial"));
    m_tail->setSuffix(QStringLiteral(" líneas"));
    bf->addRow(QStringLiteral("Logs: líneas iniciales:"), m_tail);
    m_maxLines = new QSpinBox(beh);
    m_maxLines->setRange(1000, 500000);
    m_maxLines->setSingleStep(1000);
    m_maxLines->setSuffix(QStringLiteral(" líneas"));
    bf->addRow(QStringLiteral("Logs: máximo por pestaña:"), m_maxLines);
    root->addWidget(beh);
    root->addStretch();

    auto changed = [this]() {
        if (!m_loading) {
            Q_EMIT this->changed();
        }
    };
    connect(m_backend, &QComboBox::currentIndexChanged, this, changed);
    connect(m_socket, &QLineEdit::textChanged, this, changed);
    connect(m_auto, &QCheckBox::toggled, this, changed);
    connect(m_tail, &QSpinBox::valueChanged, this, changed);
    connect(m_maxLines, &QSpinBox::valueChanged, this, changed);
    connect(testBtn, &QPushButton::clicked, this, &ContainersConfigPage::testConnection);

    reset();
}

void ContainersConfigPage::loadToUi(const ContainersSettings &s)
{
    m_loading = true;
    m_backend->setCurrentIndex(qMax(0, m_backend->findData(s.backend)));
    m_socket->setText(s.socketPath);
    m_auto->setChecked(s.autoRefresh);
    m_tail->setValue(s.tailLines);
    m_maxLines->setValue(s.maxLogLines);
    m_loading = false;
}

ContainersSettings ContainersConfigPage::fromUi() const
{
    ContainersSettings s;
    s.backend = m_backend->currentData().toString();
    s.socketPath = m_socket->text().trimmed();
    s.autoRefresh = m_auto->isChecked();
    s.tailLines = m_tail->value();
    s.maxLogLines = m_maxLines->value();
    return s;
}

void ContainersConfigPage::apply()
{
    if (m_plugin) {
        m_plugin->applySettings(fromUi());
    }
}

void ContainersConfigPage::reset()
{
    loadToUi(m_plugin ? m_plugin->settings() : ContainersSettings::load());
}

void ContainersConfigPage::defaults()
{
    loadToUi(ContainersSettings::defaults());
    Q_EMIT changed();
}

void ContainersConfigPage::testConnection()
{
    const ContainersSettings s = fromUi();
    const EngineEndpoint ep = resolveEndpoint(backendFromId(s.backend), s.socketPath);
    if (!ep.available) {
        m_testResult->setStyleSheet(QStringLiteral("color: #ff7b72;"));
        m_testResult->setText(QStringLiteral("✗ No existe el socket %1").arg(ep.socketPath));
        return;
    }
    auto *engine = new ContainerEngine(this);
    engine->setEndpoint(ep);
    m_testResult->setStyleSheet(QString());
    m_testResult->setText(QStringLiteral("Conectando…"));
    engine->get(
        ContainerEngine::compat(QStringLiteral("/version")),
        [this, engine, ep](const ContainerEngine::Reply &r) {
            if (r.ok()) {
                m_testResult->setStyleSheet(QStringLiteral("color: #3fb950;"));
                m_testResult->setText(QStringLiteral("✓ %1 %2 (%3)")
                                          .arg(ep.backend == Backend::Docker ? QStringLiteral("Docker") : QStringLiteral("Podman"),
                                               r.json().object().value(QStringLiteral("Version")).toString(),
                                               ep.socketPath));
            } else {
                m_testResult->setStyleSheet(QStringLiteral("color: #ff7b72;"));
                m_testResult->setText(QStringLiteral("✗ %1").arg(r.message()));
            }
            engine->deleteLater();
        },
        engine);
}

K_PLUGIN_FACTORY_WITH_JSON(ContainersPluginFactory, "katecontainersplugin.json", registerPlugin<ContainersPlugin>();)

#include "plugin.moc"
