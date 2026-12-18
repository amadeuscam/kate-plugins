/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPoint>
#include <QProcess>
#include <QString>
#include <QStringList>

namespace KateNotebook
{

struct LspDiagnostic {
    int line = 0;
    int startCol = 0;
    int endCol = 0;
    int severity = 1; // 1=Error, 2=Warning, 3=Info, 4=Hint
    QString message;
    QString source;
};

struct LspCompletionItem {
    QString label;
    QString insertText;
    QString detail;
    QString documentation;
    int kind = 0; // LSP CompletionItemKind
};

class NotebookLspClient final : public QObject
{
    Q_OBJECT

public:
    explicit NotebookLspClient(QObject *parent = nullptr);
    ~NotebookLspClient() override;

    static QString detectServer(const QString &workingDir,
                                QStringList *argsOut = nullptr,
                                const QString &pythonExecutable = QString());

    void configure(const QString &workingDir, const QString &documentUri, const QString &pythonExecutable = QString());
    bool isAvailable() const { return !m_serverPath.isEmpty(); }
    bool isReady() const { return m_initialized; }
    QString serverName() const;

    void updateDocument(const QString &text);
    void requestCompletion(int line, int character, int cellIndex, const QString &expr);
    void requestCompletionById(int line, int character, const QString &cellId, const QString &expr);
    void requestHover(int line, int character, int cellIndex, const QPoint &globalPos);
    void requestHoverById(int line, int character, const QString &cellId, const QPoint &globalPos);
    void requestSignatureHelpById(int line, int character, const QString &cellId, const QPoint &globalPos);
    void shutdown();

Q_SIGNALS:
    void serverStateChanged(bool running, const QString &name);
    void diagnosticsReceived(const QList<LspDiagnostic> &diagnostics);
    void completionReceived(int cellIndex, const QString &expr, const QStringList &items);
    void richCompletionReceivedById(const QString &cellId, const QString &expr, const QList<LspCompletionItem> &items);
    void hoverReceived(int cellIndex, const QPoint &globalPos, const QString &markdownText);
    void hoverReceivedById(const QString &cellId, const QPoint &globalPos, const QString &markdownText);
    void signatureHelpReceivedById(const QString &cellId, const QPoint &globalPos, const QString &signatureText);

private:
    void startIfNeeded();
    void sendInitialize();
    void sendMessage(const QJsonObject &obj);
    void onReadyReadStdout();
    void handleMessage(const QJsonObject &msg);

    struct PendingCompletion {
        int cellIndex = -1;
        QString cellId;
        QString expr;
    };
    struct PendingHover {
        int cellIndex = -1;
        QString cellId;
        QPoint globalPos;
    };
    struct PendingSignature {
        QString cellId;
        QPoint globalPos;
    };

    QProcess *m_process = nullptr;
    QString m_workingDir;
    QString m_documentUri;
    QString m_pythonExecutable;
    QString m_serverPath;
    QStringList m_serverArgs;
    QByteArray m_readBuffer;

    bool m_initialized = false;
    bool m_docOpened = false;
    int m_docVersion = 0;
    int m_nextId = 1;
    int m_initId = -1;
    QString m_latestText;
    QString m_lastSentText;

    QHash<int, PendingCompletion> m_pendingCompletions;
    QHash<int, PendingHover> m_pendingHovers;
    QHash<int, PendingSignature> m_pendingSignatures;
};

} // namespace KateNotebook
