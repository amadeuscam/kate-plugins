/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#pragma once

#include <QJsonArray>
#include <QObject>
#include <QProcess>
#include <QQueue>
#include <QString>

namespace KateNotebook
{

class NotebookKernel final : public QObject
{
    Q_OBJECT

public:
    explicit NotebookKernel(QObject *parent = nullptr);
    ~NotebookKernel() override;

    static QString detectPython(const QString &workingDir);

    void setPythonExecutable(const QString &pythonPath);
    QString pythonExecutable() const { return m_pythonExecutable; }

    void setWorkingDirectory(const QString &dir);
    QString workingDirectory() const { return m_workingDir; }

    bool isRunning() const;
    bool isBusy() const { return m_busy; }

    void warmUp();
    void enqueueCell(int cellIndex, const QString &code);
    void requestCompletions(int cellIndex, const QString &expr, const QString &allCode);
    void requestFormat(int cellIndex, const QString &code);
    void interrupt();
    void restart();
    void shutdown();

Q_SIGNALS:
    void kernelStateChanged(bool running, bool busy, const QString &info);
    void cellStarted(int cellIndex);
    void cellFinished(int cellIndex, int executionCount, const QJsonArray &outputs, bool hadError);
    void completionsReady(int cellIndex, const QString &expr, const QStringList &items);
    void formatReady(int cellIndex, const QString &formattedCode);
    void kernelError(const QString &message);

private:
    struct PendingTask {
        int cellIndex = -1;
        QString code;
    };

    void ensureStarted();
    void dispatchNext();
    void onReadyReadStdout();
    void onProcessFinished(int exitCode, QProcess::ExitStatus status);

    QProcess *m_process = nullptr;
    QString m_pythonExecutable;
    QString m_workingDir;
    QByteArray m_stdoutBuffer;
    QQueue<PendingTask> m_queue;
    PendingTask m_activeTask;
    int m_nextRequestId = 1;
    int m_activeRequestId = -1;
    int m_activeCompleteCell = -1;
    QString m_activeCompleteExpr;
    bool m_ready = false;
    bool m_busy = false;
    QString m_pythonVersion;
    QString m_backendName;
};

} // namespace KateNotebook
