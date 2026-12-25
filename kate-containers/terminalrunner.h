#pragma once

#include <QString>

namespace KTextEditor
{
class MainWindow;
}

// Runs `command` in Kate's embedded Terminal panel (opens a new tab when the current one is busy).
// Falls back to an external konsole when the Terminal plugin is unavailable.
// Returns false when no terminal could be used at all.
bool runInKateTerminal(KTextEditor::MainWindow *mainWindow, const QString &command, const QString &workDir = QString());
