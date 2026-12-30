#include "sqlitebackend.h"
#include "sqliteviewerwidget.h"

#include <KActionCollection>
#include <KPluginFactory>
#include <KTextEditor/Application>
#include <KTextEditor/Document>
#include <KTextEditor/Editor>
#include <KTextEditor/MainWindow>
#include <KTextEditor/Plugin>
#include <KTextEditor/View>
#include <KXMLGUIClient>
#include <KXMLGUIFactory>

#include <QAction>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHash>
#include <QIcon>
#include <QPointer>
#include <QTimer>
#include <QUrl>

class SqliteViewerPlugin;

class SqliteViewerPluginView : public QObject, public KXMLGUIClient {
    Q_OBJECT
public:
    SqliteViewerPluginView(SqliteViewerPlugin *plugin, KTextEditor::MainWindow *mainWindow);
    ~SqliteViewerPluginView() override;

    void openDatabaseFile(const QString &filePath, KTextEditor::Document *rawDocToClose = nullptr);

private:
    static bool isSqliteDocument(KTextEditor::Document *doc);
    void onViewChanged(KTextEditor::View *view);
    void onWidgetRemoved(QWidget *widget);
    void applyThemeToAll(const KSyntaxHighlighting::Theme &theme);

    SqliteViewerPlugin *m_plugin = nullptr;
    QPointer<KTextEditor::MainWindow> m_mainWindow;
    QHash<QString, QPointer<SqliteViewerWidget>> m_viewers; // canonical path -> widget
};

class SqliteViewerPlugin : public KTextEditor::Plugin {
    Q_OBJECT
public:
    explicit SqliteViewerPlugin(QObject *parent, const KPluginMetaData &metaData, const QVariantList &args)
        : KTextEditor::Plugin(parent)
    {
        Q_UNUSED(metaData);
        Q_UNUSED(args);
    }

    QObject *createView(KTextEditor::MainWindow *mainWindow) override
    {
        return new SqliteViewerPluginView(this, mainWindow);
    }
};

SqliteViewerPluginView::SqliteViewerPluginView(SqliteViewerPlugin *plugin, KTextEditor::MainWindow *mainWindow)
    : QObject(mainWindow)
    , m_plugin(plugin)
    , m_mainWindow(mainWindow)
{
    setComponentName(QStringLiteral("katesqliteviewerplugin"), QStringLiteral("SQLite Viewer"));

    if (m_mainWindow) {
        connect(m_mainWindow, &KTextEditor::MainWindow::viewChanged, this, &SqliteViewerPluginView::onViewChanged);
        connect(m_mainWindow, &KTextEditor::MainWindow::widgetRemoved, this, &SqliteViewerPluginView::onWidgetRemoved);

        auto *ac = actionCollection();
        auto *openAct = ac->addAction(QStringLiteral("kate_sqlite_viewer_open"));
        openAct->setText(QStringLiteral("SQLite Viewer: Open Database…"));
        openAct->setIcon(QIcon::fromTheme(QStringLiteral("server-database")));
        connect(openAct, &QAction::triggered, this, [this]() {
            QString startDir = QDir::homePath();
            if (m_mainWindow && m_mainWindow->activeView() && m_mainWindow->activeView()->document()) {
                const QUrl u = m_mainWindow->activeView()->document()->url();
                if (u.isLocalFile()) {
                    startDir = QFileInfo(u.toLocalFile()).absolutePath();
                }
            }
            const QString file = QFileDialog::getOpenFileName(
                m_mainWindow ? m_mainWindow->window() : nullptr,
                QStringLiteral("Open SQLite3 Database"),
                startDir,
                QStringLiteral("SQLite Databases (*.sqlite *.sqlite3 *.db *.s3db *.sl3);;All Files (*)"));
            if (!file.isEmpty()) {
                openDatabaseFile(file);
            }
        });

        auto *reloadAct = ac->addAction(QStringLiteral("kate_sqlite_viewer_reload"));
        reloadAct->setText(QStringLiteral("SQLite Viewer: Reload Active Database"));
        reloadAct->setIcon(QIcon::fromTheme(QStringLiteral("view-refresh")));
        connect(reloadAct, &QAction::triggered, this, [this]() {
            if (!m_mainWindow) {
                return;
            }
            if (auto *w = qobject_cast<SqliteViewerWidget *>(m_mainWindow->activeWidget())) {
                w->reload();
            }
        });

        if (m_mainWindow->guiFactory()) {
            m_mainWindow->guiFactory()->addClient(this);
        }

        if (auto *ed = KTextEditor::Editor::instance()) {
            connect(ed, &KTextEditor::Editor::configChanged, this, [this]() {
                if (auto *e = KTextEditor::Editor::instance()) {
                    applyThemeToAll(e->theme());
                }
            });
        }

        if (KTextEditor::View *v = m_mainWindow->activeView()) {
            onViewChanged(v);
        }
    }
}

SqliteViewerPluginView::~SqliteViewerPluginView()
{
    if (m_mainWindow && m_mainWindow->guiFactory()) {
        m_mainWindow->guiFactory()->removeClient(this);
    }
    const auto widgets = m_viewers.values();
    m_viewers.clear();
    for (const QPointer<SqliteViewerWidget> &w : widgets) {
        if (w && m_mainWindow) {
            m_mainWindow->removeWidget(w);
        }
    }
}

bool SqliteViewerPluginView::isSqliteDocument(KTextEditor::Document *doc)
{
    if (!doc || !doc->url().isLocalFile()) {
        return false;
    }
    const QString path = doc->url().toLocalFile();
    if (!SqliteBackend::hasSqliteExtension(path)
        && !doc->mimeType().contains(QStringLiteral("sqlite"), Qt::CaseInsensitive)) {
        return false;
    }
    return SqliteBackend::isSqliteFile(path);
}

void SqliteViewerPluginView::onViewChanged(KTextEditor::View *view)
{
    if (!view || !view->document() || !isSqliteDocument(view->document())) {
        return;
    }
    KTextEditor::Document *doc = view->document();
    const QString path = doc->url().toLocalFile();
    if (path.isEmpty()) {
        return;
    }

    QPointer<KTextEditor::Document> docPtr(doc);
    QTimer::singleShot(0, this, [this, path, docPtr]() {
        openDatabaseFile(path, docPtr.data());
    });
}

void SqliteViewerPluginView::openDatabaseFile(const QString &filePath, KTextEditor::Document *rawDocToClose)
{
    if (!m_mainWindow || filePath.isEmpty()) {
        return;
    }
    const QFileInfo fi(filePath);
    const QString key = fi.exists() ? fi.canonicalFilePath() : QDir::cleanPath(filePath);
    if (key.isEmpty()) {
        return;
    }

    if (auto existing = m_viewers.value(key)) {
        m_mainWindow->activateWidget(existing);
    } else {
        auto *viewer = new SqliteViewerWidget(key);
        m_viewers.insert(key, viewer);
        if (m_mainWindow->addWidget(viewer)) {
            m_mainWindow->activateWidget(viewer);
        } else {
            m_viewers.remove(key);
            viewer->deleteLater();
            return;
        }
    }

    if (rawDocToClose && !rawDocToClose->isModified()) {
        if (auto *ed = KTextEditor::Editor::instance()) {
            if (auto *app = ed->application()) {
                app->closeDocument(rawDocToClose);
            }
        }
    }
}

void SqliteViewerPluginView::onWidgetRemoved(QWidget *widget)
{
    for (auto it = m_viewers.begin(); it != m_viewers.end();) {
        if (it.value() == widget || it.value().isNull()) {
            it = m_viewers.erase(it);
        } else {
            ++it;
        }
    }
}

void SqliteViewerPluginView::applyThemeToAll(const KSyntaxHighlighting::Theme &theme)
{
    for (const QPointer<SqliteViewerWidget> &w : std::as_const(m_viewers)) {
        if (w) {
            w->applyEditorTheme(theme);
        }
    }
}

K_PLUGIN_FACTORY_WITH_JSON(SqliteViewerPluginFactory, "katesqliteviewerplugin.json", registerPlugin<SqliteViewerPlugin>();)

#include "plugin.moc"
