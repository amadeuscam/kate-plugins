#include "containerswidget.h"

#include "terminalrunner.h"

#include <KTextEditor/MainWindow>

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QShortcut>
#include <QStandardPaths>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>

namespace
{
QIcon svgIcon(const QString &name)
{
    static QHash<QString, QIcon> cache;
    auto it = cache.constFind(name);
    if (it != cache.constEnd()) {
        return it.value();
    }
    const QIcon ic(QStringLiteral(":/icons/%1.svg").arg(name));
    cache.insert(name, ic);
    return ic;
}

QIcon containerStateIcon(const ContainerInfo &c)
{
    if (c.isUnhealthy() || c.state == QLatin1String("dead")) {
        return svgIcon(QStringLiteral("container-unhealthy"));
    }
    if (c.isRunning()) {
        return svgIcon(QStringLiteral("container-running"));
    }
    if (c.isPaused()) {
        return svgIcon(QStringLiteral("container-paused"));
    }
    if (c.state == QLatin1String("restarting") || c.state == QLatin1String("created")) {
        return svgIcon(QStringLiteral("container-starting"));
    }
    return svgIcon(QStringLiteral("container-stopped"));
}

QIcon themed(const QString &name, const QString &fallback = QString())
{
    QIcon ic = QIcon::fromTheme(name);
    if (ic.isNull() && !fallback.isEmpty()) {
        ic = QIcon::fromTheme(fallback);
    }
    return ic;
}

QString imageDisplay(const ImageInfo &im, const QString &tag)
{
    return tag.isEmpty() ? QStringLiteral("<none> (%1)").arg(im.shortId()) : tag;
}

QString sanitizeFileName(QString s)
{
    s.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9._-]+")), QStringLiteral("_"));
    return s.isEmpty() ? QStringLiteral("item") : s;
}

QString defaultTagForDir(const QString &dir)
{
    QString name = QFileInfo(dir).fileName().toLower();
    name.replace(QRegularExpression(QStringLiteral("[^a-z0-9_.-]+")), QStringLiteral("-"));
    if (name.isEmpty()) {
        name = QStringLiteral("image");
    }
    return name + QStringLiteral(":latest");
}
} // namespace

// ---------------------------------------------------------------- construction

ContainersWidget::ContainersWidget(KTextEditor::MainWindow *mainWindow, LogPanel *logs, QWidget *parent)
    : QWidget(parent)
    , m_mainWindow(mainWindow)
    , m_logs(logs)
{
    setObjectName(QStringLiteral("kateContainersWidget"));
    m_engine = new ContainerEngine(this);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(4);

    auto *header = new QHBoxLayout();
    header->setContentsMargins(2, 0, 2, 0);
    header->setSpacing(2);
    m_engineLabel = new QLabel(QStringLiteral("Contenedores"), this);
    QFont f = m_engineLabel->font();
    f.setBold(true);
    m_engineLabel->setFont(f);
    m_engineLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    header->addWidget(m_engineLabel, 1);

    auto addBtn = [this, header](const QString &svgName, const QString &fallback, const QString &tip) {
        auto *b = new QToolButton(this);
        const QIcon ic = svgIcon(svgName);
        if (!ic.isNull()) {
            b->setIcon(ic);
            b->setIconSize(QSize(16, 16));
        } else {
            b->setText(fallback);
        }
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setToolTip(tip);
        header->addWidget(b);
        return b;
    };
    auto *runBtn = addBtn(QStringLiteral("action-run"), QStringLiteral("▶"), QStringLiteral("Ejecutar una imagen…"));
    connect(runBtn, &QToolButton::clicked, this, [this]() {
        runImageDialog();
    });
    auto *pullBtn = addBtn(QStringLiteral("action-pull"), QStringLiteral("⤓"), QStringLiteral("Descargar imagen (pull)…"));
    connect(pullBtn, &QToolButton::clicked, this, &ContainersWidget::pullImageDialog);
    auto *pruneBtn = addBtn(QStringLiteral("action-prune"), QStringLiteral("🧹"), QStringLiteral("Limpiar recursos sin usar (prune)"));
    auto *pruneMenu = new QMenu(pruneBtn);
    pruneMenu->addAction(svgIcon(QStringLiteral("containers")), QStringLiteral("Contenedores detenidos"), this, [this]() {
        prune(QStringLiteral("containers"));
    });
    pruneMenu->addAction(svgIcon(QStringLiteral("image-dangling")), QStringLiteral("Imágenes sin etiqueta"), this, [this]() {
        prune(QStringLiteral("images"));
    });
    pruneMenu->addAction(svgIcon(QStringLiteral("volumes")), QStringLiteral("Volúmenes sin usar"), this, [this]() {
        prune(QStringLiteral("volumes"));
    });
    pruneMenu->addAction(svgIcon(QStringLiteral("networks")), QStringLiteral("Redes sin usar"), this, [this]() {
        prune(QStringLiteral("networks"));
    });
    pruneBtn->setMenu(pruneMenu);
    pruneBtn->setPopupMode(QToolButton::InstantPopup);
    auto *refreshBtn = addBtn(QStringLiteral("action-refresh"), QStringLiteral("↻"), QStringLiteral("Actualizar (F5)"));
    connect(refreshBtn, &QToolButton::clicked, this, &ContainersWidget::refreshNow);
    auto *cfgBtn = addBtn(QStringLiteral("action-settings"), QStringLiteral("⚙"), QStringLiteral("Configurar…"));
    connect(cfgBtn, &QToolButton::clicked, this, &ContainersWidget::configureRequested);
    root->addLayout(header);

    m_banner = new QWidget(this);
    auto *bl = new QHBoxLayout(m_banner);
    bl->setContentsMargins(6, 4, 6, 4);
    m_bannerText = new QLabel(m_banner);
    m_bannerText->setWordWrap(true);
    bl->addWidget(m_bannerText, 1);
    m_bannerBtn = new QToolButton(m_banner);
    m_bannerBtn->setText(QStringLiteral("Activar podman.socket"));
    bl->addWidget(m_bannerBtn);
    m_banner->setStyleSheet(QStringLiteral("QWidget#bannerBox { background: rgba(210,153,34,0.18); border: 1px solid rgba(210,153,34,0.6); border-radius: 4px; }"));
    m_banner->setObjectName(QStringLiteral("bannerBox"));
    m_banner->hide();
    root->addWidget(m_banner);
    connect(m_bannerBtn, &QToolButton::clicked, this, [this]() {
        auto *p = new QProcess(this);
        connect(p, &QProcess::finished, this, [this, p](int code, QProcess::ExitStatus) {
            p->deleteLater();
            if (code != 0) {
                showStatus(QStringLiteral("No se pudo activar podman.socket: %1").arg(QString::fromUtf8(p->readAllStandardError()).trimmed()), true);
            }
            QTimer::singleShot(800, this, &ContainersWidget::connectEngine);
        });
        p->start(QStringLiteral("systemctl"), {QStringLiteral("--user"), QStringLiteral("enable"), QStringLiteral("--now"), QStringLiteral("podman.socket")});
    });

    m_filter = new QLineEdit(this);
    m_filter->setPlaceholderText(QStringLiteral("Filtrar contenedores, imágenes…"));
    m_filter->setClearButtonEnabled(true);
    connect(m_filter, &QLineEdit::textChanged, this, &ContainersWidget::applyFilter);
    root->addWidget(m_filter);

    m_tree = new QTreeWidget(this);
    m_tree->setObjectName(QStringLiteral("kateContainersTree"));
    m_tree->setColumnCount(2);
    m_tree->setHeaderHidden(true);
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_tree->setIndentation(14);
    m_tree->setIconSize(QSize(17, 17));
    m_tree->setUniformRowHeights(true);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    root->addWidget(m_tree, 1);

    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_status->hide();
    root->addWidget(m_status);
    m_statusTimer.setSingleShot(true);
    connect(&m_statusTimer, &QTimer::timeout, m_status, &QWidget::hide);

    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, &ContainersWidget::onContextMenu);
    connect(m_tree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem *it) {
        if (!m_rebuilding) {
            m_expanded.insert(it->data(0, RoleKey).toString(), true);
        }
    });
    connect(m_tree, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem *it) {
        if (!m_rebuilding) {
            m_expanded.insert(it->data(0, RoleKey).toString(), false);
        }
    });
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *it, int) {
        if (it->data(0, RoleKind).toInt() == KindContainer && m_logs) {
            m_logs->openContainerLogs(m_engine, it->data(0, RoleId).toString(), it->data(0, Qt::UserRole + 9).toString());
        }
    });

    auto *delSc = new QShortcut(QKeySequence::Delete, m_tree, nullptr, nullptr, Qt::WidgetShortcut);
    connect(delSc, &QShortcut::activated, this, [this]() {
        QStringList ids;
        for (QTreeWidgetItem *it : m_tree->selectedItems()) {
            if (it->data(0, RoleKind).toInt() == KindContainer) {
                ids << it->data(0, RoleId).toString();
            }
        }
        if (!ids.isEmpty()) {
            removeContainers(ids);
        }
    });
    auto *f5 = new QShortcut(QKeySequence(Qt::Key_F5), m_tree, nullptr, nullptr, Qt::WidgetWithChildrenShortcut);
    connect(f5, &QShortcut::activated, this, &ContainersWidget::refreshNow);

    m_refreshTimer.setSingleShot(true);
    m_refreshTimer.setInterval(300);
    connect(&m_refreshTimer, &QTimer::timeout, this, &ContainersWidget::refreshAll);
    m_reconnectTimer.setSingleShot(true);
    m_reconnectTimer.setInterval(5000);
    connect(&m_reconnectTimer, &QTimer::timeout, this, &ContainersWidget::connectEngine);

    applySettings(ContainersSettings::load());
}

ContainersWidget::~ContainersWidget()
{
    stopEvents();
}

void ContainersWidget::applySettings(const ContainersSettings &settings)
{
    m_settings = settings;
    if (m_logs) {
        m_logs->setSettings(settings.tailLines, settings.maxLogLines);
    }
    stopEvents();
    connectEngine();
}

QString ContainersWidget::engineLabel() const
{
    return m_connectedLabel;
}

void ContainersWidget::focusTree()
{
    m_tree->setFocus();
}

void ContainersWidget::showStatus(const QString &text, bool error)
{
    m_status->setText(text);
    m_status->setStyleSheet(error ? QStringLiteral("color: #ff7b72;") : QStringLiteral("color: #3fb950;"));
    m_status->show();
    m_statusTimer.start(error ? 12000 : 5000);
}

// ---------------------------------------------------------------- connection / refresh

void ContainersWidget::connectEngine()
{
    m_reconnectTimer.stop();
    const Backend preferred = backendFromId(m_settings.backend);
    m_engine->setEndpoint(resolveEndpoint(preferred, m_settings.socketPath));
    const EngineEndpoint ep = m_engine->endpoint();

    if (!ep.available) {
        setDisconnected(QStringLiteral("No se encontró el socket de %1 (%2).").arg(ep.backend == Backend::Docker ? QStringLiteral("Docker") : QStringLiteral("Podman"), ep.socketPath),
                        true);
        scheduleReconnect();
        return;
    }

    m_engine->get(
        ContainerEngine::compat(QStringLiteral("/version")),
        [this, ep](const ContainerEngine::Reply &r) {
            if (!r.ok()) {
                setDisconnected(QStringLiteral("No se pudo conectar con el motor: %1").arg(r.message()), false);
                scheduleReconnect();
                return;
            }
            const QString version = r.json().object().value(QStringLiteral("Version")).toString();
            const bool rootless = ep.socketPath.startsWith(QStringLiteral("/run/user/")) || ep.socketPath.contains(QStringLiteral("/user/"));
            setConnected(QStringLiteral("%1 %2%3")
                             .arg(ep.backend == Backend::Docker ? QStringLiteral("Docker") : QStringLiteral("Podman"), version, rootless ? QStringLiteral(" · rootless") : QString()));
            refreshAll();
            if (m_settings.autoRefresh) {
                startEvents();
            }
        },
        this);
}

void ContainersWidget::scheduleReconnect()
{
    m_reconnectTimer.start();
}

void ContainersWidget::setConnected(const QString &label)
{
    const bool changed = !m_connected;
    m_connected = true;
    m_connectedLabel = label;
    m_engineLabel->setText(label);
    m_engineLabel->setToolTip(m_engine->endpoint().socketPath);
    m_banner->hide();
    if (changed) {
        Q_EMIT connectionChanged(true);
    }
}

void ContainersWidget::setDisconnected(const QString &reason, bool socketMissing)
{
    const bool changed = m_connected;
    m_connected = false;
    m_connectedLabel.clear();
    stopEvents();
    m_engineLabel->setText(QStringLiteral("Contenedores · sin conexión"));
    m_bannerText->setText(reason);
    m_bannerBtn->setVisible(socketMissing && m_engine->endpoint().backend == Backend::Podman);
    m_banner->show();

    m_rebuilding = true;
    m_tree->clear();
    m_rebuilding = false;
    m_containers.clear();
    m_images.clear();
    m_volumes.clear();
    m_networks.clear();
    m_pods.clear();
    if (changed) {
        Q_EMIT connectionChanged(false);
    }
}

void ContainersWidget::refreshNow()
{
    if (!m_connected) {
        connectEngine();
        return;
    }
    refreshAll();
}

void ContainersWidget::scheduleRefresh()
{
    m_refreshTimer.start();
}

void ContainersWidget::refreshAll()
{
    if (!m_connected) {
        return;
    }
    if (m_refreshing) {
        m_refreshQueued = true;
        return;
    }
    m_refreshing = true;

    auto snap = std::make_shared<EngineSnapshot>();
    auto transportError = std::make_shared<QString>();
    auto containersOk = std::make_shared<bool>(false);
    const bool podman = m_engine->isPodman();
    auto pending = std::make_shared<int>(podman ? 5 : 4);

    auto done = [this, snap, transportError, containersOk, pending]() {
        if (--*pending > 0) {
            return;
        }
        m_refreshing = false;
        if (!*containersOk) {
            if (!transportError->isEmpty()) {
                setDisconnected(QStringLiteral("Se perdió la conexión con el motor: %1").arg(*transportError), false);
                scheduleReconnect();
            }
        } else {
            applySnapshot(*snap);
        }
        if (m_refreshQueued) {
            m_refreshQueued = false;
            scheduleRefresh();
        }
    };

    m_engine->get(
        ContainerEngine::compat(QStringLiteral("/containers/json?all=1")),
        [snap, transportError, containersOk, done](const ContainerEngine::Reply &r) {
            if (r.ok()) {
                snap->containers = parseContainers(r.json().array());
                *containersOk = true;
            } else if (!r.error.isEmpty()) {
                *transportError = r.error;
            }
            done();
        },
        this);
    m_engine->get(
        ContainerEngine::compat(QStringLiteral("/images/json")),
        [snap, done](const ContainerEngine::Reply &r) {
            if (r.ok()) {
                snap->images = parseImages(r.json().array());
            }
            done();
        },
        this);
    m_engine->get(
        ContainerEngine::compat(QStringLiteral("/volumes")),
        [snap, done](const ContainerEngine::Reply &r) {
            if (r.ok()) {
                snap->volumes = parseVolumes(r.json().object());
            }
            done();
        },
        this);
    m_engine->get(
        ContainerEngine::compat(QStringLiteral("/networks")),
        [snap, done](const ContainerEngine::Reply &r) {
            if (r.ok()) {
                snap->networks = parseNetworks(r.json().array());
            }
            done();
        },
        this);
    if (podman) {
        m_engine->get(
            ContainerEngine::libpod(QStringLiteral("/pods/json")),
            [snap, done](const ContainerEngine::Reply &r) {
                if (r.ok()) {
                    snap->pods = parsePods(r.json().array());
                    snap->hasPods = true;
                }
                done();
            },
            this);
    }
}

void ContainersWidget::startEvents()
{
    stopEvents();
    m_eventBuffer.clear();
    ApiRequest *req = m_engine->stream("GET", ContainerEngine::compat(QStringLiteral("/events")));
    m_events = req;
    connect(req, &ApiRequest::dataReceived, this, &ContainersWidget::onEventData);
    connect(req, &ApiRequest::finished, this, [this, req](int, const QString &) {
        if (m_events == req) {
            m_events.clear();
            if (m_connected) {
                // stream dropped (engine restarted?): re-validate the connection shortly
                m_reconnectTimer.start(1500);
            }
        }
    });
}

void ContainersWidget::stopEvents()
{
    if (m_events) {
        m_events->abort();
        m_events.clear();
    }
}

void ContainersWidget::onEventData(const QByteArray &chunk)
{
    m_eventBuffer.append(chunk);
    int nl;
    while ((nl = m_eventBuffer.indexOf('\n')) >= 0) {
        const QByteArray line = m_eventBuffer.left(nl).trimmed();
        m_eventBuffer.remove(0, nl + 1);
        if (line.isEmpty()) {
            continue;
        }
        const QJsonObject o = QJsonDocument::fromJson(line).object();
        if (o.isEmpty()) {
            continue;
        }
        QString action = o.value(QStringLiteral("Action")).toString();
        if (action.isEmpty()) {
            action = o.value(QStringLiteral("status")).toString();
        }
        if (action.startsWith(QLatin1String("exec")) || action.startsWith(QLatin1String("attach")) || action.startsWith(QLatin1String("resize"))) {
            continue;
        }
        scheduleRefresh();
    }
    if (m_eventBuffer.size() > 1 << 20) {
        m_eventBuffer.clear();
    }
}

// ---------------------------------------------------------------- tree

QTreeWidgetItem *ContainersWidget::makeItem(QTreeWidgetItem *parent, Kind kind, const QString &id, const QString &text, const QString &col1, const QString &keySuffix)
{
    auto *item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_tree);
    item->setText(0, text);
    item->setText(1, col1);
    item->setData(0, RoleKind, int(kind));
    item->setData(0, RoleId, id);
    item->setData(0, RoleKey, QStringLiteral("%1:%2%3").arg(int(kind)).arg(id, keySuffix.isEmpty() ? QString() : QStringLiteral("|") + keySuffix));
    item->setData(0, RoleSearch, (text + QLatin1Char(' ') + col1).toLower());
    return item;
}

void ContainersWidget::applySnapshot(const EngineSnapshot &s)
{
    // remember view state
    QSet<QString> selected;
    for (QTreeWidgetItem *it : m_tree->selectedItems()) {
        selected.insert(it->data(0, RoleKey).toString());
    }
    const QString currentKey = m_tree->currentItem() ? m_tree->currentItem()->data(0, RoleKey).toString() : QString();
    const int scroll = m_tree->verticalScrollBar()->value();

    m_containers.clear();
    m_images.clear();
    m_volumes.clear();
    m_networks.clear();
    m_pods.clear();
    for (const auto &c : s.containers) {
        m_containers.insert(c.id, c);
    }
    for (const auto &i : s.images) {
        m_images.insert(i.id, i);
    }
    for (const auto &v : s.volumes) {
        m_volumes.insert(v.name, v);
    }
    for (const auto &n : s.networks) {
        m_networks.insert(n.id, n);
    }
    for (const auto &p : s.pods) {
        m_pods.insert(p.id, p);
    }

    m_rebuilding = true;
    m_tree->setUpdatesEnabled(false);
    m_tree->clear();
    QList<QPair<QTreeWidgetItem *, bool>> expandLater;
    const QColor dim = palette().color(QPalette::Disabled, QPalette::Text);
    const qint64 now = QDateTime::currentSecsSinceEpoch();

    auto section = [&](const QString &id, const QString &title, int count, const QString &svgName, bool defaultExpanded) {
        QTreeWidgetItem *it = makeItem(nullptr, KindSection, id, QStringLiteral("%1 (%2)").arg(title).arg(count), QString());
        it->setIcon(0, svgIcon(svgName));
        QFont f = it->font(0);
        f.setBold(true);
        it->setFont(0, f);
        expandLater.append({it, m_expanded.value(it->data(0, RoleKey).toString(), defaultExpanded)});
        return it;
    };

    // --- containers (grouped by compose project)
    QList<ContainerInfo> containers = s.containers;
    std::sort(containers.begin(), containers.end(), [](const ContainerInfo &a, const ContainerInfo &b) {
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    QTreeWidgetItem *secC = section(QStringLiteral("containers"), QStringLiteral("Contenedores"), int(containers.size()), QStringLiteral("containers"), true);

    auto addContainer = [&](QTreeWidgetItem *parent, const ContainerInfo &c) {
        const QString col1 = c.isRunning() ? portsSummary(c.ports) : c.state;
        QTreeWidgetItem *it = makeItem(parent, KindContainer, c.id, c.name, col1);
        it->setData(0, Qt::UserRole + 9, c.name);
        it->setData(0, RoleSearch, (c.name + QLatin1Char(' ') + c.image + QLatin1Char(' ') + c.project + QLatin1Char(' ') + c.service + QLatin1Char(' ') + c.state).toLower());
        it->setIcon(0, containerStateIcon(c));
        QStringList tip;
        tip << QStringLiteral("<b>%1</b>").arg(c.name.toHtmlEscaped());
        tip << QStringLiteral("Imagen: %1").arg(c.image.toHtmlEscaped());
        tip << QStringLiteral("ID: %1").arg(c.shortId());
        tip << QStringLiteral("Estado: %1").arg(c.status.toHtmlEscaped());
        const QString ports = portsSummary(c.ports);
        if (!ports.isEmpty()) {
            tip << QStringLiteral("Puertos: %1").arg(ports.toHtmlEscaped());
        }
        if (!c.project.isEmpty()) {
            tip << QStringLiteral("Compose: %1 / %2").arg(c.project.toHtmlEscaped(), c.service.toHtmlEscaped());
        }
        if (c.created > 0) {
            tip << QStringLiteral("Creado: %1").arg(humanAge(c.created, now));
        }
        it->setToolTip(0, tip.join(QStringLiteral("<br>")));
        it->setToolTip(1, it->toolTip(0));
        if (!c.isRunning()) {
            it->setForeground(0, dim);
        }
        it->setForeground(1, dim);
        return it;
    };

    QStringList projects;
    for (const auto &c : containers) {
        if (!c.project.isEmpty() && !projects.contains(c.project)) {
            projects << c.project;
        }
    }
    projects.sort(Qt::CaseInsensitive);
    for (const QString &project : projects) {
        int running = 0;
        int total = 0;
        for (const auto &c : containers) {
            if (c.project == project) {
                ++total;
                running += c.isRunning() ? 1 : 0;
            }
        }
        QTreeWidgetItem *pi = makeItem(secC, KindProject, project, project, QStringLiteral("%1/%2").arg(running).arg(total));
        pi->setIcon(0, svgIcon(QStringLiteral("compose")));
        pi->setForeground(1, dim);
        pi->setToolTip(0, QStringLiteral("Proyecto Compose <b>%1</b><br>%2 de %3 contenedores en marcha").arg(project.toHtmlEscaped()).arg(running).arg(total));
        for (const auto &c : containers) {
            if (c.project == project) {
                addContainer(pi, c);
            }
        }
        expandLater.append({pi, m_expanded.value(pi->data(0, RoleKey).toString(), true)});
    }
    for (const auto &c : containers) {
        if (c.project.isEmpty()) {
            addContainer(secC, c);
        }
    }

    // --- images (one row per tag)
    int imageRows = 0;
    QList<ImageInfo> images = s.images;
    std::sort(images.begin(), images.end(), [](const ImageInfo &a, const ImageInfo &b) {
        const QString an = a.tags.isEmpty() ? QStringLiteral("~") : a.tags.first();
        const QString bn = b.tags.isEmpty() ? QStringLiteral("~") : b.tags.first();
        return an.compare(bn, Qt::CaseInsensitive) < 0;
    });
    for (const auto &im : images) {
        imageRows += qMax<qsizetype>(1, im.tags.size());
    }
    QTreeWidgetItem *secI = section(QStringLiteral("images"), QStringLiteral("Imágenes"), imageRows, QStringLiteral("images"), false);
    for (const auto &im : images) {
        const QStringList tags = im.tags.isEmpty() ? QStringList{QString()} : im.tags;
        for (const QString &tag : tags) {
            QTreeWidgetItem *it = makeItem(secI, KindImage, im.id, imageDisplay(im, tag), humanSize(im.size), tag);
            it->setData(0, RoleRef, tag.isEmpty() ? im.id : tag);
            it->setIcon(0, svgIcon(tag.isEmpty() ? QStringLiteral("image-dangling") : QStringLiteral("images")));
            it->setForeground(1, dim);
            if (tag.isEmpty()) {
                it->setForeground(0, dim);
            }
            it->setToolTip(0, QStringLiteral("<b>%1</b><br>ID: %2<br>Tamaño: %3<br>Creada: %4")
                                  .arg(imageDisplay(im, tag).toHtmlEscaped(), im.shortId(), humanSize(im.size), humanAge(im.created, now)));
        }
    }

    // --- volumes
    QList<VolumeInfo> volumes = s.volumes;
    std::sort(volumes.begin(), volumes.end(), [](const VolumeInfo &a, const VolumeInfo &b) {
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    QTreeWidgetItem *secV = section(QStringLiteral("volumes"), QStringLiteral("Volúmenes"), int(volumes.size()), QStringLiteral("volumes"), false);
    for (const auto &v : volumes) {
        QTreeWidgetItem *it = makeItem(secV, KindVolume, v.name, v.name, v.driver);
        it->setIcon(0, svgIcon(QStringLiteral("volumes")));
        it->setForeground(1, dim);
        it->setToolTip(0, QStringLiteral("<b>%1</b><br>Driver: %2<br>%3").arg(v.name.toHtmlEscaped(), v.driver.toHtmlEscaped(), v.mountpoint.toHtmlEscaped()));
    }

    // --- networks
    QList<NetworkInfo> networks = s.networks;
    std::sort(networks.begin(), networks.end(), [](const NetworkInfo &a, const NetworkInfo &b) {
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    QTreeWidgetItem *secN = section(QStringLiteral("networks"), QStringLiteral("Redes"), int(networks.size()), QStringLiteral("networks"), false);
    for (const auto &n : networks) {
        QTreeWidgetItem *it = makeItem(secN, KindNetwork, n.id.isEmpty() ? n.name : n.id, n.name, n.driver);
        it->setData(0, Qt::UserRole + 9, n.name);
        it->setIcon(0, svgIcon(QStringLiteral("networks")));
        it->setForeground(1, dim);
        it->setToolTip(0, QStringLiteral("<b>%1</b><br>Driver: %2<br>Ámbito: %3").arg(n.name.toHtmlEscaped(), n.driver.toHtmlEscaped(), n.scope.toHtmlEscaped()));
    }

    // --- pods (Podman only)
    if (s.hasPods && !s.pods.isEmpty()) {
        QList<PodInfo> pods = s.pods;
        std::sort(pods.begin(), pods.end(), [](const PodInfo &a, const PodInfo &b) {
            return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
        });
        QTreeWidgetItem *secP = section(QStringLiteral("pods"), QStringLiteral("Pods"), int(pods.size()), QStringLiteral("pods"), false);
        for (const auto &p : pods) {
            QTreeWidgetItem *it = makeItem(secP, KindPod, p.id, p.name, QStringLiteral("%1 · %2").arg(p.status).arg(p.containerCount));
            it->setData(0, Qt::UserRole + 9, p.name);
            it->setIcon(0, svgIcon(p.status == QLatin1String("Running") ? QStringLiteral("pod-running") : QStringLiteral("pod-stopped")));
            it->setForeground(1, dim);
        }
    }

    for (const auto &e : expandLater) {
        e.first->setExpanded(e.second);
    }

    // restore selection / current / scroll
    QTreeWidgetItemIterator iter(m_tree);
    while (*iter) {
        const QString key = (*iter)->data(0, RoleKey).toString();
        if (selected.contains(key)) {
            (*iter)->setSelected(true);
        }
        if (!currentKey.isEmpty() && key == currentKey) {
            m_tree->setCurrentItem(*iter, 0, QItemSelectionModel::NoUpdate);
        }
        ++iter;
    }
    applyFilter();
    m_tree->setUpdatesEnabled(true);
    m_tree->verticalScrollBar()->setValue(scroll);
    m_rebuilding = false;
}

bool ContainersWidget::filterItem(QTreeWidgetItem *item, const QString &needle)
{
    bool anyChild = false;
    for (int i = 0; i < item->childCount(); ++i) {
        anyChild |= filterItem(item->child(i), needle);
    }
    const bool selfMatch = item->data(0, RoleSearch).toString().contains(needle);
    const bool isLeaf = item->childCount() == 0;
    const bool visible = needle.isEmpty() || (isLeaf ? selfMatch : (anyChild || selfMatch));
    item->setHidden(!visible);
    if (!needle.isEmpty() && anyChild) {
        item->setExpanded(true);
    }
    return visible;
}

void ContainersWidget::applyFilter()
{
    const QString needle = m_filter->text().trimmed().toLower();
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        filterItem(m_tree->topLevelItem(i), needle);
    }
}

// ---------------------------------------------------------------- context menus

QStringList ContainersWidget::idsOf(const QList<QTreeWidgetItem *> &items) const
{
    QStringList ids;
    for (QTreeWidgetItem *it : items) {
        ids << it->data(0, RoleId).toString();
    }
    return ids;
}

void ContainersWidget::onContextMenu(const QPoint &pos)
{
    QTreeWidgetItem *clicked = m_tree->itemAt(pos);
    QMenu menu(this);
    if (!clicked) {
        menu.addAction(themed(QStringLiteral("media-playback-start")), QStringLiteral("Ejecutar imagen…"), this, [this]() {
            runImageDialog();
        });
        menu.addAction(themed(QStringLiteral("download")), QStringLiteral("Descargar imagen…"), this, &ContainersWidget::pullImageDialog);
        menu.addAction(themed(QStringLiteral("view-refresh")), QStringLiteral("Actualizar"), this, &ContainersWidget::refreshNow);
        menu.exec(m_tree->viewport()->mapToGlobal(pos));
        return;
    }
    if (!clicked->isSelected()) {
        m_tree->clearSelection();
        clicked->setSelected(true);
    }
    const Kind kind = Kind(clicked->data(0, RoleKind).toInt());
    QList<QTreeWidgetItem *> sel;
    for (QTreeWidgetItem *it : m_tree->selectedItems()) {
        if (Kind(it->data(0, RoleKind).toInt()) == kind) {
            sel << it;
        }
    }

    switch (kind) {
    case KindContainer:
        buildContainerMenu(menu, idsOf(sel));
        break;
    case KindProject:
        buildProjectMenu(menu, clicked->data(0, RoleId).toString());
        break;
    case KindImage:
        buildImageMenu(menu, sel);
        break;
    case KindSection:
        buildSectionMenu(menu, clicked->data(0, RoleId).toString());
        break;
    default: {
        QStringList names;
        for (QTreeWidgetItem *it : sel) {
            const QString n = it->data(0, Qt::UserRole + 9).toString();
            names << (n.isEmpty() ? it->data(0, RoleId).toString() : n);
        }
        buildSimpleMenu(menu, kind, idsOf(sel), names);
        break;
    }
    }
    if (!menu.isEmpty()) {
        menu.exec(m_tree->viewport()->mapToGlobal(pos));
    }
}

void ContainersWidget::buildContainerMenu(QMenu &menu, const QStringList &ids)
{
    QList<ContainerInfo> cs;
    for (const QString &id : ids) {
        if (m_containers.contains(id)) {
            cs << m_containers.value(id);
        }
    }
    if (cs.isEmpty()) {
        return;
    }
    bool anyRunning = false;
    bool anyStopped = false;
    bool anyPaused = false;
    bool anyActive = false;
    for (const auto &c : cs) {
        anyRunning |= c.isRunning();
        anyStopped |= !c.isRunning() && !c.isPaused();
        anyPaused |= c.isPaused();
        anyActive |= c.isRunning() || c.isPaused();
    }
    if (anyStopped) {
        menu.addAction(themed(QStringLiteral("media-playback-start")), QStringLiteral("Iniciar"), this, [this, ids]() {
            runLifecycle(ids, QStringLiteral("start"));
        });
    }
    if (anyActive) {
        menu.addAction(themed(QStringLiteral("media-playback-stop")), QStringLiteral("Detener"), this, [this, ids]() {
            runLifecycle(ids, QStringLiteral("stop"));
        });
    }
    menu.addAction(themed(QStringLiteral("view-refresh")), QStringLiteral("Reiniciar"), this, [this, ids]() {
        runLifecycle(ids, QStringLiteral("restart"));
    });
    if (anyRunning) {
        menu.addAction(themed(QStringLiteral("media-playback-pause")), QStringLiteral("Pausar"), this, [this, ids]() {
            runLifecycle(ids, QStringLiteral("pause"));
        });
    }
    if (anyPaused) {
        menu.addAction(themed(QStringLiteral("media-playback-start")), QStringLiteral("Reanudar"), this, [this, ids]() {
            runLifecycle(ids, QStringLiteral("unpause"));
        });
    }
    if (anyActive) {
        menu.addAction(themed(QStringLiteral("process-stop")), QStringLiteral("Forzar parada (kill)"), this, [this, ids]() {
            runLifecycle(ids, QStringLiteral("kill"));
        });
    }
    menu.addSeparator();

    const ContainerInfo first = cs.first();
    menu.addAction(svgIcon(QStringLiteral("logs")), QStringLiteral("Ver logs"), this, [this, cs]() {
        if (m_logs) {
            for (const auto &c : cs) {
                m_logs->openContainerLogs(m_engine, c.id, c.name);
            }
        }
    });
    if (cs.size() == 1) {
        if (first.isRunning()) {
            menu.addAction(svgIcon(QStringLiteral("action-shell")), QStringLiteral("Abrir shell en el contenedor"), this, [this, first]() {
                openShell(first);
            });
        }
        menu.addAction(themed(QStringLiteral("document-properties")), QStringLiteral("Inspeccionar (JSON)"), this, [this, first]() {
            inspectTarget(KindContainer, first.id, first.name);
        });
        const QStringList urls = publishedUrls(first.ports);
        if (first.isRunning() && !urls.isEmpty()) {
            if (urls.size() == 1) {
                menu.addAction(themed(QStringLiteral("internet-web-browser")), QStringLiteral("Abrir en el navegador (%1)").arg(urls.first()), this, [urls]() {
                    QDesktopServices::openUrl(QUrl(urls.first()));
                });
            } else {
                QMenu *sub = menu.addMenu(themed(QStringLiteral("internet-web-browser")), QStringLiteral("Abrir en el navegador"));
                for (const QString &u : urls) {
                    sub->addAction(u, this, [u]() {
                        QDesktopServices::openUrl(QUrl(u));
                    });
                }
            }
        }
    }
    menu.addSeparator();
    menu.addAction(themed(QStringLiteral("edit-copy")), QStringLiteral("Copiar ID"), this, [cs]() {
        QStringList l;
        for (const auto &c : cs) {
            l << c.id;
        }
        QApplication::clipboard()->setText(l.join(QLatin1Char('\n')));
    });
    menu.addAction(themed(QStringLiteral("edit-copy")), QStringLiteral("Copiar nombre"), this, [cs]() {
        QStringList l;
        for (const auto &c : cs) {
            l << c.name;
        }
        QApplication::clipboard()->setText(l.join(QLatin1Char('\n')));
    });
    menu.addSeparator();
    menu.addAction(themed(QStringLiteral("edit-delete")), QStringLiteral("Eliminar…"), this, [this, ids]() {
        removeContainers(ids);
    });
}

void ContainersWidget::buildProjectMenu(QMenu &menu, const QString &project)
{
    menu.addAction(themed(QStringLiteral("media-playback-start")), QStringLiteral("Compose Up (-d)"), this, [this, project]() {
        composeProject(project, QStringLiteral("up"));
    });
    menu.addAction(themed(QStringLiteral("media-playback-stop")), QStringLiteral("Compose Down…"), this, [this, project]() {
        composeProject(project, QStringLiteral("down"));
    });
    menu.addSeparator();
    menu.addAction(QStringLiteral("Iniciar servicios"), this, [this, project]() {
        composeProject(project, QStringLiteral("start"));
    });
    menu.addAction(QStringLiteral("Detener servicios"), this, [this, project]() {
        composeProject(project, QStringLiteral("stop"));
    });
    menu.addAction(themed(QStringLiteral("view-refresh")), QStringLiteral("Reiniciar servicios"), this, [this, project]() {
        composeProject(project, QStringLiteral("restart"));
    });
    menu.addSeparator();
    menu.addAction(themed(QStringLiteral("text-x-log"), QStringLiteral("view-list-text")), QStringLiteral("Logs del proyecto (compose logs -f)"), this, [this, project]() {
        composeProject(project, QStringLiteral("logs"));
    });
    menu.addAction(QStringLiteral("Build"), this, [this, project]() {
        composeProject(project, QStringLiteral("build"));
    });
    menu.addAction(QStringLiteral("Pull de imágenes"), this, [this, project]() {
        composeProject(project, QStringLiteral("pull"));
    });
    menu.addSeparator();
    menu.addAction(themed(QStringLiteral("document-open")), QStringLiteral("Abrir archivo compose"), this, [this, project]() {
        const ResolvedComposeProject resolved = resolveProjectCompose(project, true);
        if (resolved.valid() && QFileInfo(resolved.files.first()).isFile()) {
            if (m_mainWindow) {
                m_mainWindow->openUrl(QUrl::fromLocalFile(resolved.files.first()));
            }
            return;
        }
        showStatus(QStringLiteral("No se encontró el archivo compose de este proyecto en disco."), true);
    });
    menu.addAction(themed(QStringLiteral("document-edit")), QStringLiteral("Asociar archivo compose…"), this, [this, project]() {
        const ResolvedComposeProject cur = resolveProjectCompose(project, false);
        const QString chosen = promptComposeFile(project, cur.workDir);
        if (!chosen.isEmpty()) {
            showStatus(QStringLiteral("Compose asociado para «%1»: %2").arg(project, chosen));
        }
    });
}

void ContainersWidget::buildImageMenu(QMenu &menu, const QList<QTreeWidgetItem *> &items)
{
    QStringList refs;
    for (QTreeWidgetItem *it : items) {
        refs << it->data(0, RoleRef).toString();
    }
    const QString first = refs.first();
    const bool tagged = items.first()->data(0, RoleKey).toString().contains(QLatin1Char('|'));
    if (items.size() == 1) {
        menu.addAction(themed(QStringLiteral("media-playback-start")), QStringLiteral("Ejecutar…"), this, [this, first]() {
            runImageDialog(first);
        });
        if (tagged) {
            menu.addAction(themed(QStringLiteral("download")), QStringLiteral("Pull (actualizar)"), this, [this, first]() {
                pull(first);
            });
            menu.addAction(themed(QStringLiteral("tag")), QStringLiteral("Añadir etiqueta…"), this, [this, first]() {
                tagImage(first);
            });
            menu.addAction(themed(QStringLiteral("go-up")), QStringLiteral("Push…"), this, [this, first]() {
                pushImage(first);
            });
        }
        menu.addAction(themed(QStringLiteral("document-properties")), QStringLiteral("Inspeccionar (JSON)"), this, [this, first]() {
            inspectTarget(KindImage, first, first);
        });
        menu.addAction(themed(QStringLiteral("edit-copy")), QStringLiteral("Copiar nombre"), this, [first]() {
            QApplication::clipboard()->setText(first);
        });
        menu.addSeparator();
    }
    menu.addAction(themed(QStringLiteral("edit-delete")), QStringLiteral("Eliminar…"), this, [this, refs]() {
        removeImages(refs, false);
    });
    menu.addAction(themed(QStringLiteral("edit-delete")), QStringLiteral("Eliminar (forzar)…"), this, [this, refs]() {
        removeImages(refs, true);
    });
}

void ContainersWidget::buildSimpleMenu(QMenu &menu, Kind kind, const QStringList &ids, const QStringList &names)
{
    if (kind == KindPod) {
        menu.addAction(themed(QStringLiteral("media-playback-start")), QStringLiteral("Iniciar pod"), this, [this, ids]() {
            podAction(ids, QStringLiteral("start"));
        });
        menu.addAction(themed(QStringLiteral("media-playback-stop")), QStringLiteral("Detener pod"), this, [this, ids]() {
            podAction(ids, QStringLiteral("stop"));
        });
        menu.addAction(themed(QStringLiteral("view-refresh")), QStringLiteral("Reiniciar pod"), this, [this, ids]() {
            podAction(ids, QStringLiteral("restart"));
        });
        menu.addSeparator();
    }
    if (ids.size() == 1) {
        menu.addAction(themed(QStringLiteral("document-properties")), QStringLiteral("Inspeccionar (JSON)"), this, [this, kind, ids, names]() {
            inspectTarget(kind, ids.first(), names.first());
        });
    }
    menu.addAction(themed(QStringLiteral("edit-copy")), QStringLiteral("Copiar nombre"), this, [names]() {
        QApplication::clipboard()->setText(names.join(QLatin1Char('\n')));
    });
    bool deletable = true;
    if (kind == KindNetwork) {
        for (const QString &id : ids) {
            deletable &= !m_networks.value(id).builtin();
        }
    }
    menu.addSeparator();
    QAction *del = menu.addAction(themed(QStringLiteral("edit-delete")), QStringLiteral("Eliminar…"), this, [this, kind, ids, names]() {
        removeSimple(kind, ids, names);
    });
    del->setEnabled(deletable);
}

void ContainersWidget::buildSectionMenu(QMenu &menu, const QString &section)
{
    if (section == QLatin1String("containers")) {
        menu.addAction(themed(QStringLiteral("media-playback-start")), QStringLiteral("Ejecutar imagen…"), this, [this]() {
            runImageDialog();
        });
        menu.addAction(themed(QStringLiteral("edit-clear-history")), QStringLiteral("Eliminar contenedores detenidos…"), this, [this]() {
            prune(QStringLiteral("containers"));
        });
    } else if (section == QLatin1String("images")) {
        menu.addAction(themed(QStringLiteral("download")), QStringLiteral("Descargar imagen…"), this, &ContainersWidget::pullImageDialog);
        menu.addAction(themed(QStringLiteral("edit-clear-history")), QStringLiteral("Eliminar imágenes sin etiqueta…"), this, [this]() {
            prune(QStringLiteral("images"));
        });
    } else if (section == QLatin1String("volumes")) {
        menu.addAction(themed(QStringLiteral("edit-clear-history")), QStringLiteral("Eliminar volúmenes sin usar…"), this, [this]() {
            prune(QStringLiteral("volumes"));
        });
    } else if (section == QLatin1String("networks")) {
        menu.addAction(themed(QStringLiteral("edit-clear-history")), QStringLiteral("Eliminar redes sin usar…"), this, [this]() {
            prune(QStringLiteral("networks"));
        });
    }
    menu.addAction(themed(QStringLiteral("view-refresh")), QStringLiteral("Actualizar"), this, &ContainersWidget::refreshNow);
}

// ---------------------------------------------------------------- actions

void ContainersWidget::runLifecycle(const QStringList &ids, const QString &verb)
{
    if (ids.isEmpty()) {
        return;
    }
    static const QHash<QString, QString> gerund = {
        {QStringLiteral("start"), QStringLiteral("Iniciando")},
        {QStringLiteral("stop"), QStringLiteral("Deteniendo")},
        {QStringLiteral("restart"), QStringLiteral("Reiniciando")},
        {QStringLiteral("pause"), QStringLiteral("Pausando")},
        {QStringLiteral("unpause"), QStringLiteral("Reanudando")},
        {QStringLiteral("kill"), QStringLiteral("Enviando kill a")},
    };
    showStatus(QStringLiteral("%1 %2 contenedor(es)…").arg(gerund.value(verb, verb)).arg(ids.size()));
    auto remaining = std::make_shared<int>(ids.size());
    auto errors = std::make_shared<QStringList>();
    for (const QString &id : ids) {
        m_engine->post(
            ContainerEngine::compat(QStringLiteral("/containers/%1/%2").arg(ContainerEngine::enc(id), verb)),
            [this, remaining, errors](const ContainerEngine::Reply &r) {
                if (!r.ok()) {
                    errors->append(r.message());
                }
                if (--*remaining == 0) {
                    if (errors->isEmpty()) {
                        showStatus(QStringLiteral("Hecho."));
                    } else {
                        showStatus(errors->join(QStringLiteral("; ")), true);
                    }
                    scheduleRefresh();
                }
            },
            this);
    }
}

void ContainersWidget::removeContainers(const QStringList &ids)
{
    QStringList names;
    bool anyRunning = false;
    for (const QString &id : ids) {
        const ContainerInfo c = m_containers.value(id);
        names << (c.name.isEmpty() ? id.left(12) : c.name);
        anyRunning |= c.isRunning() || c.isPaused();
    }
    QString text = QStringLiteral("¿Eliminar %1 contenedor(es)?\n\n%2").arg(ids.size()).arg(names.join(QStringLiteral("\n")));
    if (anyRunning) {
        text += QStringLiteral("\n\nLos que están en marcha se detendrán de forma forzada.");
    }
    if (QMessageBox::question(this, QStringLiteral("Eliminar contenedores"), text) != QMessageBox::Yes) {
        return;
    }
    auto remaining = std::make_shared<int>(ids.size());
    auto errors = std::make_shared<QStringList>();
    for (const QString &id : ids) {
        m_engine->del(
            ContainerEngine::compat(QStringLiteral("/containers/%1?force=1&v=0").arg(ContainerEngine::enc(id))),
            [this, remaining, errors](const ContainerEngine::Reply &r) {
                if (!r.ok()) {
                    errors->append(r.message());
                }
                if (--*remaining == 0) {
                    errors->isEmpty() ? showStatus(QStringLiteral("Contenedor(es) eliminado(s).")) : showStatus(errors->join(QStringLiteral("; ")), true);
                    scheduleRefresh();
                }
            },
            this);
    }
}

void ContainersWidget::removeImages(const QStringList &refs, bool force)
{
    const QString text = QStringLiteral("¿Eliminar %1 imagen(es)%2?\n\n%3")
                             .arg(refs.size())
                             .arg(force ? QStringLiteral(" de forma forzada") : QString())
                             .arg(refs.join(QStringLiteral("\n")));
    if (QMessageBox::question(this, QStringLiteral("Eliminar imágenes"), text) != QMessageBox::Yes) {
        return;
    }
    auto remaining = std::make_shared<int>(refs.size());
    auto errors = std::make_shared<QStringList>();
    for (const QString &ref : refs) {
        m_engine->del(
            ContainerEngine::compat(QStringLiteral("/images/%1?force=%2").arg(ContainerEngine::enc(ref)).arg(force ? 1 : 0)),
            [this, remaining, errors](const ContainerEngine::Reply &r) {
                if (!r.ok()) {
                    errors->append(r.message());
                }
                if (--*remaining == 0) {
                    errors->isEmpty() ? showStatus(QStringLiteral("Imagen(es) eliminada(s).")) : showStatus(errors->join(QStringLiteral("; ")), true);
                    scheduleRefresh();
                }
            },
            this);
    }
}

void ContainersWidget::removeSimple(Kind kind, const QStringList &ids, const QStringList &names)
{
    const QString what = kind == KindVolume ? QStringLiteral("volumen(es)") : (kind == KindNetwork ? QStringLiteral("red(es)") : QStringLiteral("pod(s)"));
    if (QMessageBox::question(this, QStringLiteral("Eliminar"), QStringLiteral("¿Eliminar %1 %2?\n\n%3").arg(ids.size()).arg(what, names.join(QStringLiteral("\n")))) != QMessageBox::Yes) {
        return;
    }
    auto remaining = std::make_shared<int>(ids.size());
    auto errors = std::make_shared<QStringList>();
    for (const QString &id : ids) {
        QString path;
        if (kind == KindVolume) {
            path = ContainerEngine::compat(QStringLiteral("/volumes/%1").arg(ContainerEngine::enc(id)));
        } else if (kind == KindNetwork) {
            path = ContainerEngine::compat(QStringLiteral("/networks/%1").arg(ContainerEngine::enc(id)));
        } else {
            path = ContainerEngine::libpod(QStringLiteral("/pods/%1?force=true").arg(ContainerEngine::enc(id)));
        }
        m_engine->del(
            path,
            [this, remaining, errors](const ContainerEngine::Reply &r) {
                if (!r.ok()) {
                    errors->append(r.message());
                }
                if (--*remaining == 0) {
                    errors->isEmpty() ? showStatus(QStringLiteral("Eliminado.")) : showStatus(errors->join(QStringLiteral("; ")), true);
                    scheduleRefresh();
                }
            },
            this);
    }
}

void ContainersWidget::podAction(const QStringList &ids, const QString &verb)
{
    auto remaining = std::make_shared<int>(ids.size());
    auto errors = std::make_shared<QStringList>();
    for (const QString &id : ids) {
        m_engine->post(
            ContainerEngine::libpod(QStringLiteral("/pods/%1/%2").arg(ContainerEngine::enc(id), verb)),
            [this, remaining, errors](const ContainerEngine::Reply &r) {
                if (!r.ok()) {
                    errors->append(r.message());
                }
                if (--*remaining == 0) {
                    errors->isEmpty() ? showStatus(QStringLiteral("Hecho.")) : showStatus(errors->join(QStringLiteral("; ")), true);
                    scheduleRefresh();
                }
            },
            this);
    }
}

void ContainersWidget::inspectTarget(int kind, const QString &id, const QString &name)
{
    QString path;
    switch (kind) {
    case KindContainer:
        path = ContainerEngine::compat(QStringLiteral("/containers/%1/json").arg(ContainerEngine::enc(id)));
        break;
    case KindImage:
        path = ContainerEngine::compat(QStringLiteral("/images/%1/json").arg(ContainerEngine::enc(id)));
        break;
    case KindVolume:
        path = ContainerEngine::compat(QStringLiteral("/volumes/%1").arg(ContainerEngine::enc(id)));
        break;
    case KindNetwork:
        path = ContainerEngine::compat(QStringLiteral("/networks/%1").arg(ContainerEngine::enc(id)));
        break;
    case KindPod:
        path = ContainerEngine::libpod(QStringLiteral("/pods/%1/json").arg(ContainerEngine::enc(id)));
        break;
    default:
        return;
    }
    m_engine->get(
        path,
        [this, name](const ContainerEngine::Reply &r) {
            if (!r.ok()) {
                showStatus(r.message(), true);
                return;
            }
            openJsonInEditor(QStringLiteral("inspect-") + name, r.body);
        },
        this);
}

void ContainersWidget::openJsonInEditor(const QString &title, const QByteArray &json)
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::TempLocation) + QStringLiteral("/kate-containers");
    QDir().mkpath(dir);
    const QString file = dir + QLatin1Char('/') + sanitizeFileName(title) + QStringLiteral(".json");
    QFile f(file);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        showStatus(QStringLiteral("No se pudo escribir %1").arg(file), true);
        return;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(json);
    f.write(doc.isNull() ? json : doc.toJson(QJsonDocument::Indented));
    f.close();
    if (m_mainWindow) {
        m_mainWindow->openUrl(QUrl::fromLocalFile(file));
    }
}

void ContainersWidget::openShell(const ContainerInfo &c)
{
    const QString inner = QStringLiteral("command -v bash >/dev/null 2>&1 && exec bash || exec sh");
    const QString cmd = QStringLiteral("%1 exec -it %2 sh -c %3").arg(cli(), shellQuote(c.id), shellQuote(inner));
    if (!runInKateTerminal(m_mainWindow, cmd)) {
        showStatus(QStringLiteral("No se encontró un terminal (activa el plugin Terminal de Kate o instala konsole)."), true);
    }
}

void ContainersWidget::tagImage(const QString &ref)
{
    bool ok = false;
    const QString target = QInputDialog::getText(this, QStringLiteral("Añadir etiqueta"), QStringLiteral("Nuevo nombre para %1 (repo:tag):").arg(ref), QLineEdit::Normal, ref, &ok).trimmed();
    if (!ok || target.isEmpty()) {
        return;
    }
    const int slash = target.lastIndexOf(QLatin1Char('/'));
    const int colon = target.lastIndexOf(QLatin1Char(':'));
    const bool hasTag = colon > slash;
    const QString repo = hasTag ? target.left(colon) : target;
    const QString tag = hasTag ? target.mid(colon + 1) : QStringLiteral("latest");
    m_engine->post(
        ContainerEngine::compat(QStringLiteral("/images/%1/tag?repo=%2&tag=%3").arg(ContainerEngine::enc(ref), ContainerEngine::enc(repo), ContainerEngine::enc(tag))),
        [this](const ContainerEngine::Reply &r) {
            r.ok() ? showStatus(QStringLiteral("Etiqueta añadida.")) : showStatus(r.message(), true);
            scheduleRefresh();
        },
        this);
}

void ContainersWidget::pushImage(const QString &ref)
{
    if (QMessageBox::question(this, QStringLiteral("Push"), QStringLiteral("¿Subir %1 al registro?").arg(ref)) != QMessageBox::Yes) {
        return;
    }
    if (m_logs) {
        m_logs->runProcess(QStringLiteral("push ") + ref, cli(), {QStringLiteral("push"), ref}, QString());
    }
}

void ContainersWidget::pull(const QString &ref)
{
    if (!m_logs) {
        return;
    }
    m_logs->runProcess(QStringLiteral("pull ") + ref, cli(), {QStringLiteral("pull"), ref}, QString(), [this](int) {
        scheduleRefresh();
    });
}

void ContainersWidget::pullImageDialog()
{
    bool ok = false;
    const QString ref = QInputDialog::getText(this, QStringLiteral("Descargar imagen"), QStringLiteral("Imagen (p. ej. nginx:alpine o docker.io/library/redis:7):"), QLineEdit::Normal, QString(), &ok).trimmed();
    if (ok && !ref.isEmpty()) {
        pull(ref);
    }
}

void ContainersWidget::prune(const QString &what)
{
    static const QHash<QString, QString> labels = {
        {QStringLiteral("containers"), QStringLiteral("todos los contenedores detenidos")},
        {QStringLiteral("images"), QStringLiteral("todas las imágenes sin etiqueta (dangling)")},
        {QStringLiteral("volumes"), QStringLiteral("todos los volúmenes que no usa ningún contenedor")},
        {QStringLiteral("networks"), QStringLiteral("todas las redes sin usar")},
    };
    if (QMessageBox::question(this, QStringLiteral("Limpiar"), QStringLiteral("¿Eliminar %1?\n\nEsta acción no se puede deshacer.").arg(labels.value(what))) != QMessageBox::Yes) {
        return;
    }
    QString path = ContainerEngine::compat(QStringLiteral("/%1/prune").arg(what));
    if (what == QLatin1String("images")) {
        path += QStringLiteral("?filters=") + ContainerEngine::enc(QStringLiteral("{\"dangling\":[\"true\"]}"));
    }
    m_engine->post(
        path,
        [this](const ContainerEngine::Reply &r) {
            if (!r.ok()) {
                showStatus(r.message(), true);
                return;
            }
            const qint64 reclaimed = static_cast<qint64>(r.json().object().value(QStringLiteral("SpaceReclaimed")).toDouble());
            showStatus(reclaimed > 0 ? QStringLiteral("Limpieza completada: %1 liberados.").arg(humanSize(reclaimed)) : QStringLiteral("Limpieza completada."));
            scheduleRefresh();
        },
        this);
}

// ---------------------------------------------------------------- compose / build

void ContainersWidget::composeRun(const QString &title, const QString &project, const QString &workDir, const QStringList &files, const QStringList &verb)
{
    const ComposeCommand cmd = resolveComposeCommand(m_engine->endpoint().backend, [](const QString &p) {
        return !QStandardPaths::findExecutable(p).isEmpty();
    });
    if (!cmd.valid()) {
        showStatus(m_engine->endpoint().backend == Backend::Docker ? QStringLiteral("No se encontró «docker compose» ni «docker-compose».")
                                                                    : QStringLiteral("No se encontró «podman-compose» (instálalo con: sudo dnf install podman-compose)."),
                   true);
        return;
    }
    if (!m_logs) {
        return;
    }
    m_logs->runProcess(title, cmd.program, composeArguments(cmd, project, files, verb), workDir, [this](int) {
        scheduleRefresh();
    });
}

QString ContainersWidget::promptComposeFile(const QString &project, const QString &startDir)
{
    const QString initialDir = (!startDir.isEmpty() && QFileInfo(startDir).isDir()) ? startDir : QDir::homePath();
    const QString chosen = QFileDialog::getOpenFileName(
        this,
        QStringLiteral("Seleccionar archivo compose para «%1»").arg(project),
        initialDir,
        QStringLiteral("Archivos Compose (*.yml *.yaml);;Todos los archivos (*)"));
    if (!chosen.isEmpty()) {
        const QString clean = QDir::cleanPath(chosen);
        ContainersSettings::setRememberedComposeFile(project, clean);
        return clean;
    }
    return QString();
}

ContainersWidget::ResolvedComposeProject ContainersWidget::resolveProjectCompose(const QString &project, bool allowPrompt)
{
    // 1. User-remembered compose file for this project
    const QString remembered = ContainersSettings::rememberedComposeFile(project);
    if (!remembered.isEmpty() && QFileInfo(remembered).isFile()) {
        return {QFileInfo(remembered).absolutePath(), {remembered}};
    }

    // 2. Container labels: prefer a container whose resolved config_files all exist on disk
    QStringList candidateDirs;
    for (const auto &c : std::as_const(m_containers)) {
        if (c.project != project) {
            continue;
        }
        if (!c.workingDir.isEmpty() && QFileInfo(c.workingDir).isDir() && !candidateDirs.contains(c.workingDir)) {
            candidateDirs << c.workingDir;
        }
        if (!c.configFiles.isEmpty()) {
            const QStringList files = resolveComposeFiles(c.configFiles, c.workingDir);
            if (allComposeFilesExist(files)) {
                const QString dir = (!c.workingDir.isEmpty() && QFileInfo(c.workingDir).isDir()) ? c.workingDir : QFileInfo(files.first()).absolutePath();
                return {dir, files};
            }
        }
    }

    // 3. Fallback: auto-detect standard compose filename inside any existing working_dir of the project
    for (const QString &dir : std::as_const(candidateDirs)) {
        const QString found = findComposeFileInDir(dir);
        if (!found.isEmpty()) {
            return {dir, {found}};
        }
    }

    // 4. Ask the user once if the project folder was moved or labels are incomplete
    if (allowPrompt) {
        const QString startDir = candidateDirs.isEmpty() ? QString() : candidateDirs.first();
        const QString chosen = promptComposeFile(project, startDir);
        if (!chosen.isEmpty()) {
            return {QFileInfo(chosen).absolutePath(), {chosen}};
        }
    }
    return {};
}

void ContainersWidget::composeProject(const QString &project, const QString &verb)
{
    const ResolvedComposeProject resolved = resolveProjectCompose(project, true);
    if (!resolved.valid()) {
        showStatus(QStringLiteral("No se encontró el archivo compose del proyecto «%1».").arg(project), true);
        return;
    }
    QStringList args;
    if (verb == QLatin1String("up")) {
        args = {QStringLiteral("up"), QStringLiteral("-d")};
    } else if (verb == QLatin1String("logs")) {
        args = {QStringLiteral("logs"), QStringLiteral("-f")};
    } else {
        args = {verb};
    }
    if (verb == QLatin1String("down")
        && QMessageBox::question(this, QStringLiteral("Compose Down"), QStringLiteral("¿Detener y eliminar los contenedores del proyecto «%1»?").arg(project)) != QMessageBox::Yes) {
        return;
    }
    composeRun(QStringLiteral("%1 %2").arg(project, verb), project, resolved.workDir, resolved.files, args);
}

void ContainersWidget::composeFile(const QString &file, const QString &verb)
{
    if (!m_connected) {
        showStatus(QStringLiteral("El motor de contenedores no está conectado."), true);
        return;
    }
    QStringList args;
    if (verb == QLatin1String("up")) {
        args = {QStringLiteral("up"), QStringLiteral("-d")};
    } else if (verb == QLatin1String("logs")) {
        args = {QStringLiteral("logs"), QStringLiteral("-f")};
    } else {
        args = {verb};
    }
    const QFileInfo fi(file);
    composeRun(QStringLiteral("%1 %2").arg(fi.fileName(), verb), QString(), fi.absolutePath(), {fi.absoluteFilePath()}, args);
}

void ContainersWidget::buildDockerfile(const QString &file)
{
    const QFileInfo fi(file);
    if (!fi.exists()) {
        showStatus(QStringLiteral("Guarda el archivo antes de construir la imagen."), true);
        return;
    }
    bool ok = false;
    const QString tag = QInputDialog::getText(this, QStringLiteral("Construir imagen"), QStringLiteral("Nombre de la imagen (repo:tag):"), QLineEdit::Normal, defaultTagForDir(fi.absolutePath()), &ok).trimmed();
    if (!ok || tag.isEmpty() || !m_logs) {
        return;
    }
    m_logs->runProcess(QStringLiteral("build ") + tag, cli(), {QStringLiteral("build"), QStringLiteral("-t"), tag, QStringLiteral("-f"), fi.absoluteFilePath(), fi.absolutePath()}, fi.absolutePath(), [this](int) {
        scheduleRefresh();
    });
}

// ---------------------------------------------------------------- run image

bool ContainersWidget::askRunOptions(RunOptions *opts, QString *name, const QString &presetImage)
{
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Ejecutar imagen"));
    auto *form = new QFormLayout(&dlg);

    auto *image = new QComboBox(&dlg);
    image->setEditable(true);
    image->setMinimumWidth(360);
    QStringList refs;
    for (const auto &im : std::as_const(m_images)) {
        refs << im.tags;
    }
    refs.removeDuplicates();
    refs.sort(Qt::CaseInsensitive);
    image->addItems(refs);
    image->setCurrentText(presetImage);
    form->addRow(QStringLiteral("Imagen:"), image);

    auto *nameEdit = new QLineEdit(&dlg);
    nameEdit->setPlaceholderText(QStringLiteral("(automático)"));
    form->addRow(QStringLiteral("Nombre:"), nameEdit);

    auto *ports = new QLineEdit(&dlg);
    ports->setPlaceholderText(QStringLiteral("8080:80, 5432:5432, 127.0.0.1:9000:9000/tcp"));
    form->addRow(QStringLiteral("Puertos:"), ports);

    auto *env = new QPlainTextEdit(&dlg);
    env->setPlaceholderText(QStringLiteral("CLAVE=valor (uno por línea)"));
    env->setMaximumHeight(90);
    form->addRow(QStringLiteral("Entorno:"), env);

    auto *cmd = new QLineEdit(&dlg);
    cmd->setPlaceholderText(QStringLiteral("(el predeterminado de la imagen)"));
    form->addRow(QStringLiteral("Comando:"), cmd);

    auto *rm = new QCheckBox(QStringLiteral("Eliminar el contenedor al detenerse (--rm)"), &dlg);
    form->addRow(QString(), rm);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Ejecutar"));
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    form->addRow(buttons);

    if (dlg.exec() != QDialog::Accepted) {
        return false;
    }
    opts->image = image->currentText().trimmed();
    opts->ports = ports->text().split(QLatin1Char(','), Qt::SkipEmptyParts);
    opts->env = env->toPlainText().split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    opts->command = cmd->text();
    opts->autoRemove = rm->isChecked();
    *name = nameEdit->text().trimmed();
    return true;
}

void ContainersWidget::runImageDialog(const QString &image)
{
    if (!m_connected) {
        showStatus(QStringLiteral("El motor de contenedores no está conectado."), true);
        return;
    }
    RunOptions opts;
    QString name;
    if (!askRunOptions(&opts, &name, image)) {
        return;
    }
    createAndStart(opts, name, true);
}

void ContainersWidget::createAndStart(const RunOptions &opts, const QString &name, bool allowPull)
{
    QString err;
    const QJsonObject body = buildCreateBody(opts, &err);
    if (body.isEmpty()) {
        showStatus(err, true);
        return;
    }
    QString path = ContainerEngine::compat(QStringLiteral("/containers/create"));
    if (!name.isEmpty()) {
        path += QStringLiteral("?name=") + ContainerEngine::enc(name);
    }
    m_engine->postJson(
        path,
        body,
        [this, opts, name, allowPull](const ContainerEngine::Reply &r) {
            if (r.status == 404 && allowPull && m_logs) {
                showStatus(QStringLiteral("Imagen no encontrada localmente: descargando %1…").arg(opts.image));
                m_logs->runProcess(QStringLiteral("pull ") + opts.image, cli(), {QStringLiteral("pull"), opts.image}, QString(), [this, opts, name](int code) {
                    if (code == 0) {
                        createAndStart(opts, name, false);
                    } else {
                        showStatus(QStringLiteral("No se pudo descargar la imagen %1.").arg(opts.image), true);
                    }
                });
                return;
            }
            if (!r.ok()) {
                showStatus(r.message(), true);
                return;
            }
            const QString id = r.json().object().value(QStringLiteral("Id")).toString();
            m_engine->post(
                ContainerEngine::compat(QStringLiteral("/containers/%1/start").arg(ContainerEngine::enc(id))),
                [this, id](const ContainerEngine::Reply &sr) {
                    sr.ok() ? showStatus(QStringLiteral("Contenedor %1 iniciado.").arg(id.left(12))) : showStatus(sr.message(), true);
                    scheduleRefresh();
                },
                this);
        },
        this);
}
