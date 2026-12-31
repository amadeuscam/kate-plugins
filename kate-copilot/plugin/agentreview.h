#pragma once

#include "copilotclient.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QVector>

namespace KTextEditor
{
class Document;
class MainWindow;
class MovingRange;
class View;
}

class QFrame;
class QLabel;
class QPushButton;
class QToolButton;
class QWidget;

class AgentReviewManager : public QObject
{
    Q_OBJECT

public:
    struct PendingSummary {
        QString path;
        QString relPath;
        bool existedBefore = true;
        int addedLines = 0;
        int removedLines = 0;
        int hunkCount = 0;
    };

    explicit AgentReviewManager(KTextEditor::MainWindow *mainWindow, QObject *parent = nullptr);
    ~AgentReviewManager() override;

    void recordAgentEdit(const AgentFileEdit &edit, bool focusEditor = true);
    void keepFile(const QString &path);
    void undoFile(const QString &path);
    void keepAll();
    void undoAll();
    void focusFile(const QString &path);
    void showDiffDialog(const QString &path, QWidget *dialogParent = nullptr);
    void navigateHunk(const QString &path, int delta);

    bool hasPendingEdits() const { return !m_pending.isEmpty(); }
    bool hasPendingPath(const QString &path) const;
    QVector<PendingSummary> pendingSummaries() const;

Q_SIGNALS:
    void pendingEditsChanged();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct DiffHunk {
        int newStartLine = 0; // 0-based line in updated file
        int newEndLine = 0;   // 0-based inclusive
        bool isPureDelete = false;
    };

    struct PendingEntry {
        QString path;
        QString relPath;
        bool existedBefore = true;
        QString originalText;
        QString updatedText;
        int addedLines = 0;
        int removedLines = 0;
        QVector<DiffHunk> hunks;
        int currentHunk = 0;
        QPointer<KTextEditor::Document> doc;
        QVector<KTextEditor::MovingRange *> ranges;
        QPointer<KTextEditor::View> barView;
        QPointer<QFrame> floatingBar;
        QPointer<QLabel> barInfoLabel;
        QPointer<QLabel> barHunkLabel;
    };

    static QString normalizePath(const QString &path);
    static void computeDiffHunks(const QString &originalText,
                                 const QString &updatedText,
                                 QVector<DiffHunk> &hunksOut,
                                 int &addedOut,
                                 int &removedOut);

    KTextEditor::View *findViewForPath(const QString &normPath) const;
    KTextEditor::Document *findDocumentForPath(const QString &normPath) const;
    void applyHighlightsToDocument(PendingEntry &entry);
    void clearHighlights(PendingEntry &entry);
    void attachOrUpdateFloatingBar(PendingEntry &entry, KTextEditor::View *view);
    void destroyFloatingBar(PendingEntry &entry);
    void positionFloatingBar(PendingEntry &entry);
    void restyleAllFloatingBars();
    void onActiveViewChanged(KTextEditor::View *view);

    KTextEditor::MainWindow *m_mainWindow = nullptr;
    QHash<QString, PendingEntry> m_pending;
    QStringList m_order;
    QSet<KTextEditor::Document *> m_connectedDocs;
};
