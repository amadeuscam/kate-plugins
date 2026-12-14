/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/
#include "keymap.h"

#include <KPluginFactory>
#include <KTextEditor/MainWindow>
#include <KTextEditor/Plugin>
#include <KXMLGUIClient>

#include <QAction>
#include <QApplication>
#include <QWidget>

class VSCodeKeybindingsPlugin final : public KTextEditor::Plugin
{
    Q_OBJECT
public:
    explicit VSCodeKeybindingsPlugin(QObject *parent, const QVariantList &)
        : KTextEditor::Plugin(parent)
    {
        qApp->setProperty("kate-vscode-personal-keybindings", true);
    }

    ~VSCodeKeybindingsPlugin() override
    {
        qApp->setProperty("kate-vscode-personal-keybindings", QVariant());
    }

    QObject *createView(KTextEditor::MainWindow *window) override
    {
        return new KeymapFilter(window->window(), [window](const QString &name) -> QAction * {
            auto *lsp = dynamic_cast<KXMLGUIClient *>(window->pluginView(QStringLiteral("lspclientplugin")));
            if (name.startsWith(QLatin1String("lspclient_"))) {
                return lsp ? lsp->action(name) : nullptr;
            }
            auto *main = dynamic_cast<KXMLGUIClient *>(window->window());
            return main ? main->action(name) : nullptr;
        }, window);
    }
};

K_PLUGIN_FACTORY_WITH_JSON(VSCodeKeybindingsFactory, "katevscodekeybindings.json", registerPlugin<VSCodeKeybindingsPlugin>();)
#include "plugin.moc"
