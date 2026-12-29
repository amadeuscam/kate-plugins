#include "pdfviewerwidget.h"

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

class PdfViewerPlugin;

class PdfViewerPluginView : public QObject, public KXMLGUIClient {
    Q_OBJECT
public:
    PdfViewerPluginView(PdfViewerPlugin *plugin, KTextEditor::MainWindow *mainWindow);
    ~PdfViewerPluginView() override;

    void openPdfFile(const QString &filePath, KTextEditor::Document *rawDocToClose = nullptr);

private:
    static bool isPdfDocument(KTextEditor::Document *doc);
    void onViewChanged(KTextEditor::View *view);
    void onWidgetRemoved(QWidget *widget);
    void applyThemeToAll(const KSyntaxHighlighting::Theme &theme);

    PdfViewerPlugin *m_plugin = nullptr;
    QPointer<KTextEditor::MainWindow> m_mainWindow;
    QHash<QString, QPointer<PdfViewerWidget>> m_viewers; // canonical/absolute filePath -> widget
};

class PdfViewerPlugin : public KTextEditor::Plugin {
    Q_OBJECT
public:
    explicit PdfViewerPlugin(QObject *parent, const KPluginMetaData &metaData, const QVariantList &args)
        : KTextEditor::Plugin(parent)
    {
        Q_UNUSED(metaData);
        Q_UNUSED(args);
    }

    QObject *createView(KTextEditor::MainWindow *mainWindow) override
    {
        return new PdfViewerPluginView(this, mainWindow);
    }
};

PdfViewerPluginView::PdfViewerPluginView(PdfViewerPlugin *plugin, KTextEditor::MainWindow *mainWindow)
    : QObject(mainWindow)
    , m_plugin(plugin)
    , m_mainWindow(mainWindow)
{
    setComponentName(QStringLiteral("katepdfviewerplugin"), QStringLiteral("PDF Viewer"));

    if (m_mainWindow) {
        connect(m_mainWindow, &KTextEditor::MainWindow::viewChanged, this, &PdfViewerPluginView::onViewChanged);
        connect(m_mainWindow, &KTextEditor::MainWindow::widgetRemoved, this, &PdfViewerPluginView::onWidgetRemoved);

        auto *ac = actionCollection();
        auto *openAct = ac->addAction(QStringLiteral("kate_pdf_viewer_open"));
        openAct->setText(QStringLiteral("PDF Viewer: Open PDF File…"));
        openAct->setIcon(QIcon::fromTheme(QStringLiteral("application-pdf")));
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
                QStringLiteral("Open PDF File"),
                startDir,
                QStringLiteral("PDF Documents (*.pdf);;All Files (*)"));
            if (!file.isEmpty()) {
                openPdfFile(file);
            }
        });

        auto *reloadAct = ac->addAction(QStringLiteral("kate_pdf_viewer_reload"));
        reloadAct->setText(QStringLiteral("PDF Viewer: Reload Active PDF"));
        reloadAct->setIcon(QIcon::fromTheme(QStringLiteral("view-refresh")));
        connect(reloadAct, &QAction::triggered, this, [this]() {
            if (!m_mainWindow) {
                return;
            }
            if (auto *w = qobject_cast<PdfViewerWidget *>(m_mainWindow->activeWidget())) {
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

PdfViewerPluginView::~PdfViewerPluginView()
{
    if (m_mainWindow && m_mainWindow->guiFactory()) {
        m_mainWindow->guiFactory()->removeClient(this);
    }
    const auto widgets = m_viewers.values();
    m_viewers.clear();
    for (const QPointer<PdfViewerWidget> &w : widgets) {
        if (w && m_mainWindow) {
            m_mainWindow->removeWidget(w);
        }
    }
}

bool PdfViewerPluginView::isPdfDocument(KTextEditor::Document *doc)
{
    if (!doc || !doc->url().isLocalFile()) {
        return false;
    }
    if (doc->mimeType().compare(QStringLiteral("application/pdf"), Qt::CaseInsensitive) == 0) {
        return true;
    }
    return doc->url().fileName().toLower().endsWith(QStringLiteral(".pdf"));
}

void PdfViewerPluginView::onViewChanged(KTextEditor::View *view)
{
    if (!view || !view->document() || !isPdfDocument(view->document())) {
        return;
    }
    KTextEditor::Document *doc = view->document();
    const QString path = doc->url().toLocalFile();
    if (path.isEmpty()) {
        return;
    }

    QPointer<KTextEditor::Document> docPtr(doc);
    QTimer::singleShot(0, this, [this, path, docPtr]() {
        openPdfFile(path, docPtr);
    });
}

void PdfViewerPluginView::openPdfFile(const QString &filePath, KTextEditor::Document *rawDocToClose)
{
    if (!m_mainWindow || filePath.isEmpty()) {
        return;
    }

    const QString key = QFileInfo(filePath).absoluteFilePath();
    QPointer<PdfViewerWidget> viewer = m_viewers.value(key);

    if (!viewer) {
        viewer = new PdfViewerWidget(key);
        if (auto *ed = KTextEditor::Editor::instance()) {
            viewer->applyTheme(ed->theme());
        }
        if (!m_mainWindow->addWidget(viewer)) {
            viewer->deleteLater();
            return;
        }
        m_viewers.insert(key, viewer);
    }

    m_mainWindow->activateWidget(viewer);

    // Close Kate's raw binary text document so the user never sees garbled UTF-8 text tabs
    if (rawDocToClose) {
        QPointer<KTextEditor::Document> docPtr(rawDocToClose);
        QTimer::singleShot(0, this, [docPtr]() {
            if (!docPtr) {
                return;
            }
            if (auto *ed = KTextEditor::Editor::instance()) {
                if (auto *app = ed->application()) {
                    app->closeDocument(docPtr);
                }
            }
        });
    }
}

void PdfViewerPluginView::onWidgetRemoved(QWidget *widget)
{
    auto *viewer = qobject_cast<PdfViewerWidget *>(widget);
    if (!viewer) {
        return;
    }
    for (auto it = m_viewers.begin(); it != m_viewers.end();) {
        if (it.value() == viewer || it.value().isNull()) {
            it = m_viewers.erase(it);
        } else {
            ++it;
        }
    }
}

void PdfViewerPluginView::applyThemeToAll(const KSyntaxHighlighting::Theme &theme)
{
    for (const QPointer<PdfViewerWidget> &w : std::as_const(m_viewers)) {
        if (w) {
            w->applyTheme(theme);
        }
    }
}

K_PLUGIN_FACTORY_WITH_JSON(PdfViewerPluginFactory, "katepdfviewerplugin.json", registerPlugin<PdfViewerPlugin>();)

#include "plugin.moc"
