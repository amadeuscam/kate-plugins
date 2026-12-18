/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#pragma once

#include <QHash>
#include <QJsonArray>
#include <QList>
#include <QObject>
#include <QProcess>
#include <QQueue>
#include <QString>

namespace KateNotebook
{

struct PythonEnvironment {
    QString label;
    QString pythonPath;
    QString source;
};

struct KernelVariable {
    QString name;
    QString typeName;
    QString sizeOrShape;
    QString preview;
};

class NotebookKernel final : public QObject
{
    Q_OBJECT

public:
    explicit NotebookKernel(QObject *parent = nullptr);
    ~NotebookKernel() override;

    static QString detectPython(const QString &workingDir);
    static QList<PythonEnvironment> discoverEnvironments(const QString &workingDir);

    void setPythonExecutable(const QString &pythonPath);
    QString pythonExecutable() const { return m_pythonExecutable; }

    void setWorkingDirectory(const QString &dir);
    QString workingDirectory() const { return m_workingDir; }

    bool isRunning() const;
    bool isBusy() const { return m_busy; }

    void warmUp();
    void enqueueCell(int cellIndex, const QString &code);
    void enqueueCellById(const QString &cellId, const QString &code);
    void requestCompletions(int cellIndex, const QString &expr, const QString &allCode);
    void requestCompletionsById(const QString &cellId, const QString &expr, const QString &allCode);
    void requestFormat(int cellIndex, const QString &code);
    void requestFormatById(const QString &cellId, const QString &code);
    void requestVariables();
    void sendInputReply(const QString &value);
    void interrupt();
    void restart();
    void shutdown();

Q_SIGNALS:
    void kernelStateChanged(bool running, bool busy, const QString &info);
    void cellStarted(int cellIndex);
    void cellStartedById(const QString &cellId);
    void cellOutputUpdated(int cellIndex, const QJsonArray &outputs);
    void cellOutputUpdatedById(const QString &cellId, const QJsonArray &outputs);
    void cellFinished(int cellIndex, int executionCount, const QJsonArray &outputs, bool hadError);
    void cellFinishedById(const QString &cellId, int executionCount, const QJsonArray &outputs, bool hadError);
    void completionsReady(int cellIndex, const QString &expr, const QStringList &items);
    void completionsReadyById(const QString &cellId, const QString &expr, const QStringList &items);
    void formatReady(int cellIndex, const QString &formattedCode);
    void formatReadyById(const QString &cellId, const QString &formattedCode);
    void inputRequested(const QString &cellId, const QString &prompt, bool password);
    void variablesReady(const QList<KernelVariable> &variables);
    void kernelError(const QString &message);

private:
    struct PendingTask {
        int cellIndex = -1;
        QString cellId;
        QString code;
    };

    struct PendingCompletion {
        int cellIndex = -1;
        QString cellId;
        QString expr;
    };

    struct PendingFormat {
        int cellIndex = -1;
        QString cellId;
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
    QHash<int, PendingCompletion> m_pendingCompletions;
    QHash<int, PendingFormat> m_pendingFormats;
    bool m_ready = false;
    bool m_busy = false;
    bool m_waitingForInput = false;
    QString m_pythonVersion;
    QString m_backendName;
};

} // namespace KateNotebook
