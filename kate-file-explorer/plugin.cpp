#include "explorerwidget.h"

#include <KActionCollection>
#include <KPluginFactory>
#include <KTextEditor/MainWindow>
#include <KTextEditor/Plugin>
#include <KXMLGUIClient>
#include <KXMLGUIFactory>

#include <QAction>
#include <QIcon>
#include <QKeySequence>
#include <QPointer>
#include <QVBoxLayout>
#include <QWidget>

class FileExplorerPluginView : public QObject, public KXMLGUIClient
{
    Q_OBJECT

public:
    FileExplorerPluginView(KTextEditor::Plugin *plugin, KTextEditor::MainWindow *mainWindow)
        : QObject(mainWindow)
        , m_mainWindow(mainWindow)
    {
        m_toolView = m_mainWindow->createToolView(plugin,
                                                  QStringLiteral("kate_file_explorer"),
                                                  KTextEditor::MainWindow::Left,
                                                  QIcon::fromTheme(QStringLiteral("folder")),
                                                  QStringLiteral("Explorador"));
        if (m_toolView) {
            m_explorer = new ExplorerWidget(m_mainWindow, m_toolView);
            if (m_toolView->layout()) {
                m_toolView->layout()->addWidget(m_explorer);
            } else {
                auto *layout = new QVBoxLayout(m_toolView);
                layout->setContentsMargins(0, 0, 0, 0);
                layout->addWidget(m_explorer);
            }
        }

        auto *focusAct = actionCollection()->addAction(QStringLiteral("kate_file_explorer_focus"));
        focusAct->setText(QStringLiteral("Explorador: Enfocar árbol de archivos"));
        actionCollection()->setDefaultShortcut(focusAct, QKeySequence(Qt::ALT | Qt::SHIFT | Qt::Key_E));
        connect(focusAct, &QAction::triggered, this, [this]() {
            if (m_toolView && m_mainWindow) {
                m_mainWindow->showToolView(m_toolView);
            }
            if (m_explorer) {
                m_explorer->focusTree();
            }
        });

        auto *revealAct = actionCollection()->addAction(QStringLiteral("kate_file_explorer_reveal"));
        revealAct->setText(QStringLiteral("Explorador: Revelar archivo activo"));
        connect(revealAct, &QAction::triggered, this, [this]() {
            if (m_toolView && m_mainWindow) {
                m_mainWindow->showToolView(m_toolView);
            }
            if (m_explorer) {
                m_explorer->revealActiveDocument();
            }
        });

        auto *openFolderAct = actionCollection()->addAction(QStringLiteral("kate_file_explorer_open_folder"));
        openFolderAct->setText(QStringLiteral("Explorador: Abrir carpeta raíz…"));
        connect(openFolderAct, &QAction::triggered, this, [this]() {
            if (m_toolView && m_mainWindow) {
                m_mainWindow->showToolView(m_toolView);
            }
            if (m_explorer) {
                m_explorer->openFolderDialog();
            }
        });

        if (m_mainWindow->guiFactory()) {
            m_mainWindow->guiFactory()->addClient(this);
        }
    }

    ~FileExplorerPluginView() override
    {
        if (m_mainWindow && m_mainWindow->guiFactory()) {
            m_mainWindow->guiFactory()->removeClient(this);
        }
        delete m_toolView.data();
    }

private:
    KTextEditor::MainWindow *m_mainWindow = nullptr;
    QPointer<QWidget> m_toolView;
    QPointer<ExplorerWidget> m_explorer;
};

class FileExplorerPlugin : public KTextEditor::Plugin
{
    Q_OBJECT

public:
    explicit FileExplorerPlugin(QObject *parent = nullptr, const QVariantList & = {})
        : KTextEditor::Plugin(parent)
    {
    }

    QObject *createView(KTextEditor::MainWindow *mainWindow) override
    {
        return new FileExplorerPluginView(this, mainWindow);
    }
};

K_PLUGIN_FACTORY_WITH_JSON(FileExplorerPluginFactory, "katefileexplorerplugin.json", registerPlugin<FileExplorerPlugin>();)

#include "plugin.moc"
