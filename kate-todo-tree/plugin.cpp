#include "todowidget.h"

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

class TodoTreePluginView : public QObject, public KXMLGUIClient
{
    Q_OBJECT

public:
    TodoTreePluginView(KTextEditor::Plugin *plugin, KTextEditor::MainWindow *mainWindow)
        : QObject(mainWindow)
        , m_mainWindow(mainWindow)
    {
        m_toolView = m_mainWindow->createToolView(plugin,
                                                  QStringLiteral("kate_todo_tree"),
                                                  KTextEditor::MainWindow::Left,
                                                  QIcon::fromTheme(QStringLiteral("view-task")),
                                                  QStringLiteral("TODOs"));
        if (m_toolView) {
            m_widget = new TodoTreeWidget(m_mainWindow, m_toolView);
            if (m_toolView->layout()) {
                m_toolView->layout()->addWidget(m_widget);
            } else {
                auto *layout = new QVBoxLayout(m_toolView);
                layout->setContentsMargins(0, 0, 0, 0);
                layout->addWidget(m_widget);
            }
        }

        auto *showAct = actionCollection()->addAction(QStringLiteral("kate_todo_tree_show"));
        showAct->setText(QStringLiteral("TODO Tree: Mostrar panel de TODOs"));
        actionCollection()->setDefaultShortcut(showAct, QKeySequence(Qt::ALT | Qt::SHIFT | Qt::Key_T));
        connect(showAct, &QAction::triggered, this, [this]() {
            if (m_toolView && m_mainWindow) {
                m_mainWindow->showToolView(m_toolView);
            }
            if (m_widget) {
                m_widget->focusTree();
            }
        });

        auto *refreshAct = actionCollection()->addAction(QStringLiteral("kate_todo_tree_refresh"));
        refreshAct->setText(QStringLiteral("TODO Tree: Reescanear proyecto"));
        connect(refreshAct, &QAction::triggered, this, [this]() {
            if (m_widget) {
                m_widget->refreshNow();
            }
        });

        if (m_mainWindow->guiFactory()) {
            m_mainWindow->guiFactory()->addClient(this);
        }
    }

    ~TodoTreePluginView() override
    {
        if (m_mainWindow && m_mainWindow->guiFactory()) {
            m_mainWindow->guiFactory()->removeClient(this);
        }
        delete m_toolView.data();
    }

private:
    KTextEditor::MainWindow *m_mainWindow = nullptr;
    QPointer<QWidget> m_toolView;
    QPointer<TodoTreeWidget> m_widget;
};

class TodoTreePlugin : public KTextEditor::Plugin
{
    Q_OBJECT

public:
    explicit TodoTreePlugin(QObject *parent = nullptr, const QVariantList & = {})
        : KTextEditor::Plugin(parent)
    {
    }

    QObject *createView(KTextEditor::MainWindow *mainWindow) override
    {
        return new TodoTreePluginView(this, mainWindow);
    }
};

K_PLUGIN_FACTORY_WITH_JSON(TodoTreePluginFactory, "katetodotreeplugin.json", registerPlugin<TodoTreePlugin>();)

#include "plugin.moc"
