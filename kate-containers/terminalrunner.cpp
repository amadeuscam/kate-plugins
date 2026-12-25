#include "terminalrunner.h"

#include <KActionCollection>
#include <KTextEditor/MainWindow>
#include <KXMLGUIClient>
#include <KXMLGUIFactory>
#ifdef HAVE_KF6_TERMINAL_INTERFACE
#include <kde_terminal_interface.h>
#endif

#include <QAction>
#include <QCoreApplication>
#include <QPointer>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>
#include <QWidget>

#include <functional>
#include <memory>

#ifdef HAVE_KF6_TERMINAL_INTERFACE
namespace
{
QAction *findKateAction(KTextEditor::MainWindow *mw, const QString &name)
{
    if (!mw || !mw->guiFactory()) {
        return nullptr;
    }
    const auto clients = mw->guiFactory()->clients();
    for (KXMLGUIClient *client : clients) {
        if (client && client->actionCollection()) {
            if (QAction *act = client->actionCollection()->action(name)) {
                return act;
            }
        }
    }
    return nullptr;
}

// Konsole::Part (a TerminalInterface) is a QObject child of KateConsole, not of Konsole's tab widget.
QPair<TerminalInterface *, QWidget *> findActiveTerminal(KTextEditor::MainWindow *mw)
{
    if (!mw || !mw->window()) {
        return {nullptr, nullptr};
    }
    TerminalInterface *fallbackTi = nullptr;
    QWidget *fallbackHost = nullptr;
    const auto allObjs = mw->window()->findChildren<QObject *>();
    for (QObject *obj : allObjs) {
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
}
} // namespace
#endif

bool runInKateTerminal(KTextEditor::MainWindow *mainWindow, const QString &command, const QString &workDir)
{
#ifdef HAVE_KF6_TERMINAL_INTERFACE
    if (mainWindow && mainWindow->window()) {
        QPointer<KTextEditor::MainWindow> mw(mainWindow);
        QPointer<QAction> toggleFocusAct = findKateAction(mainWindow, QStringLiteral("katekonsole_tools_toggle_focus"));
        QPointer<QAction> newTabAct = findKateAction(mainWindow, QStringLiteral("katekonsole_tools_new_tab"));
        auto [term, host] = findActiveTerminal(mainWindow);

        if (term || toggleFocusAct) {
            auto send = [command](TerminalInterface *t, QWidget *focusTarget) {
                if (!t) {
                    return;
                }
                t->sendInput(QStringLiteral(" %1\n").arg(command));
                if (focusTarget) {
                    focusTarget->setFocus();
                }
            };
            // A busy tab (foreground process running) gets a fresh tab so we never type into a running program.
            auto sendOrNewTab = [mw, send, newTabAct](TerminalInterface *t, QWidget *h) {
                if (t->foregroundProcessId() > 0 && newTabAct) {
                    newTabAct->trigger();
                    QTimer::singleShot(300, QCoreApplication::instance(), [mw, send]() {
                        auto [t2, h2] = findActiveTerminal(mw);
                        send(t2, h2);
                    });
                } else {
                    send(t, h);
                }
            };

            const bool panelVisible = host && host->isVisible();
            if (!panelVisible && toggleFocusAct) {
                toggleFocusAct->trigger();
                auto runner = std::make_shared<std::function<void(int)>>();
                *runner = [mw, sendOrNewTab, runner](int remaining) {
                    auto [t, h] = findActiveTerminal(mw);
                    if (t && t->terminalProcessId() > 0) {
                        sendOrNewTab(t, h);
                        return;
                    }
                    if (remaining > 0) {
                        QTimer::singleShot(150, QCoreApplication::instance(), [runner, remaining]() {
                            (*runner)(remaining - 1);
                        });
                    }
                };
                QTimer::singleShot(180, QCoreApplication::instance(), [runner]() {
                    (*runner)(12);
                });
                return true;
            }
            if (term && term->terminalProcessId() > 0) {
                sendOrNewTab(term, host);
                return true;
            }
        }
    }
#else
    Q_UNUSED(mainWindow)
#endif

    const QString konsole = QStandardPaths::findExecutable(QStringLiteral("konsole"));
    if (!konsole.isEmpty()) {
        QStringList args;
        if (!workDir.isEmpty()) {
            args << QStringLiteral("--workdir") << workDir;
        }
        args << QStringLiteral("-e") << QStringLiteral("sh") << QStringLiteral("-c") << command;
        return QProcess::startDetached(konsole, args);
    }
    return false;
}
