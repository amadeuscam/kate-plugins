/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#pragma once

#include "cellcardwidget.h"
#include "cellcodeeditor.h"
#include "markdownrenderer.h"
#include "notebookkernel.h"
#include "notebooklsp.h"
#include "notebookrenderer.h"

#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/Theme>
#include <KTextEditor/Document>

#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QPointer>
#include <QTimer>
#include <QUndoStack>
#include <QWidget>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QSplitter;
class QToolButton;
class QTreeWidget;
class QVBoxLayout;

namespace KTextEditor
{
class Document;
}

namespace KateNotebook
{

class NotebookWidget final : public QWidget
{
    Q_OBJECT

public:
    NotebookWidget(KTextEditor::Document *doc,
                   KSyntaxHighlighting::Repository &repo,
                   QWidget *parent = nullptr);
    ~NotebookWidget() override;

    KTextEditor::Document *document() const { return m_doc; }

    void reloadFromDocument(bool force = false);
    void applyAppearance(const KSyntaxHighlighting::Theme &theme, const QFont &monoFont);

    void setLineNumbersVisible(bool visible);
    bool lineNumbersVisible() const { return m_showLineNumbers; }

    void openFindBar();
    void closeFindBar();
    void toggleVariablesPanel();
    QUndoStack *undoStack() { return &m_undoStack; }

Q_SIGNALS:
    void viewJsonRequested();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    friend class AddCellCommand;
    friend class DeleteCellCommand;
    friend class MoveCellCommand;
    friend class ChangeCellTypeCommand;

    void buildToolbar();
    void buildFindBar();
    void buildVariablesPanel();
    void rebuildCells();
    CellCardWidget *createCellCard(int index, const QJsonObject &cellObj);
    void insertCellCardAt(int pos, const QJsonObject &cellObj, bool focusNewCell);
    void removeCellCardAt(int index);
    void moveCellCardFromTo(int from, int to);
    void replaceCellCardAt(int index, const QJsonObject &cellObj, bool focusCard);
    void reindexCells();
    int findCellIndexById(const QString &cellId) const;
    void scrollToCell(int index);

    bool canModifyNotebook();
    bool syncDocumentFromCells();
    bool writeDocumentFromRoot();
    void saveNotebook();
    void setActiveCell(int index);

    void onRunAll();
    void onRunAbove(int index);
    void onRunBelow(int index);
    void onRestartAndRunAll();
    void onRunCell(int index, bool advanceNext);
    void onClearCellOutput(int index);
    void onChangeCellType(int index, const QString &newType);
    void onFormatAll();
    void onFormatCell(int index);
    void onAddCell(int afterIndex, const QString &cellType);
    void onAddCellAbove(int beforeIndex, const QString &cellType);
    void onMoveCell(int index, int delta);
    void onDeleteCell(int index);
    void onClearOutputs();
    void onSelectPython();
    void applySelectedPython(const QString &pythonPath);
    void onExportHtml();

    void onKernelStateChanged(bool running, bool busy, const QString &info);
    void onCellStartedById(const QString &cellId);
    void onCellOutputUpdatedById(const QString &cellId, const QJsonArray &outputs);
    void onCellFinishedById(const QString &cellId, int executionCount, const QJsonArray &outputs, bool hadError);
    void onCellFinishedByIndex(int index, int executionCount, const QJsonArray &outputs, bool hadError);
    void onInputRequested(const QString &cellId, const QString &prompt, bool password);
    void onVariablesReady(const QList<KernelVariable> &variables);

    void updateStatusLabel();
    void updateThemeStyles();
    void syncLspDocument();
    void onLspDiagnostics(const QList<LspDiagnostic> &diagnostics);
    void updateSearchMatches(bool jumpToNearest);
    void jumpToSearchMatch(int delta);
    void clearSearchHighlights();

    struct SearchMatch {
        int cellIndex = -1;
        int start = 0;
        int end = 0;
    };

    QPointer<KTextEditor::Document> m_doc;
    KSyntaxHighlighting::Repository &m_repo;
    MarkdownRenderer m_mdRenderer;
    NotebookRenderer m_notebookRenderer;
    NotebookKernel *m_kernel = nullptr;
    NotebookLspClient *m_lsp = nullptr;
    QString m_lspName;
    QHash<int, int> m_cellVirtualStartLines;
    QString m_lastLspVirtualText;
    QTimer m_lspSyncTimer;
    QHash<QString, QPair<QString, QList<LspCompletionItem>>> m_pendingCompMerge;

    KSyntaxHighlighting::Theme m_theme;
    QFont m_monoFont;
    RenderPalette m_pal;
    int m_zoomOffset = 0;
    bool m_showLineNumbers = false;
    bool m_commandMode = false;
    bool m_pendingDeleteKey = false;
    QTimer m_deleteKeyTimer;

    QJsonObject m_rootObj;
    QString m_notebookLang = QStringLiteral("python");
    bool m_validJson = true;
    QString m_parseError;
    QString m_lastSyncedText;
    QString m_kernelInfo = QStringLiteral("Python ready");
    bool m_customPythonChosen = false;
    bool m_updatingDoc = false;
    int m_activeCellIndex = 0;

    QUndoStack m_undoStack;
    QTimer m_docSyncTimer;
    QHash<QString, QElapsedTimer> m_cellTimers;

    QWidget *m_toolbar = nullptr;
    QPushButton *m_runAllBtn = nullptr;
    QPushButton *m_interruptBtn = nullptr;
    QPushButton *m_lineNumBtn = nullptr;
    QPushButton *m_varsBtn = nullptr;
    QPushButton *m_pythonBtn = nullptr;
    QLabel *m_statusLabel = nullptr;
    QLabel *m_errorBanner = nullptr;

    // Integrated Find Bar
    QWidget *m_findBar = nullptr;
    QLineEdit *m_findInput = nullptr;
    QLabel *m_findCountLabel = nullptr;
    QCheckBox *m_findCaseBox = nullptr;
    QList<SearchMatch> m_searchMatches;
    int m_currentMatchIdx = -1;

    // Main split view (cells + optional variable explorer)
    QSplitter *m_splitter = nullptr;
    QScrollArea *m_scrollArea = nullptr;
    QWidget *m_cellsHost = nullptr;
    QVBoxLayout *m_cellsLayout = nullptr;
    QList<CellCardWidget *> m_cellCards;

    QWidget *m_varsPanel = nullptr;
    QTreeWidget *m_varsTree = nullptr;
};

} // namespace KateNotebook
