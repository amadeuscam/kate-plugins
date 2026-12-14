/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#pragma once

#include "markdownrenderer.h"
#include "notebookkernel.h"
#include "notebooklsp.h"
#include "notebookrenderer.h"

#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/SyntaxHighlighter>
#include <KSyntaxHighlighting/Theme>
#include <KTextEditor/Document>

#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QPlainTextEdit>
#include <QPointer>
#include <QTimer>
#include <QWidget>

class QCompleter;
class QLabel;
class QPushButton;
class QScrollArea;
class QStringListModel;
class QTextBrowser;
class QToolButton;
class QVBoxLayout;

namespace KTextEditor
{
class Document;
}

namespace KateNotebook
{

class CellCodeEditor final : public QPlainTextEdit
{
    Q_OBJECT

public:
    explicit CellCodeEditor(QWidget *parent = nullptr);

    void updateAutoHeight();
    void setAutocompleteEnabled(bool enabled);
    void setSmartPythonEnabled(bool enabled);
    void setCommentMarkers(const QString &line, const QString &blockStart, const QString &blockEnd);
    void setCompleterPalette(const RenderPalette &pal);
    void showCompletions(const QString &expr, const QStringList &items);
    bool ownsCompletionPopup(const QWidget *widget) const;
    void setDiagnostics(const QList<LspDiagnostic> &diagnostics);
    void showHoverTooltip(const QPoint &globalPos, const QString &text);

Q_SIGNALS:
    void runRequested(bool advanceNext);
    void focusEntered();
    void completionRequested(const QString &expr, int line, int column);
    void hoverRequested(int line, int column, const QPoint &globalPos);
    void formatRequested();

protected:
    bool event(QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

private:
    QString expressionUnderCursor() const;
    QString trailingWord(const QString &expr) const;
    void insertCompletion(const QString &completion);
    void triggerCompletion(bool forceManual);
    void handleSmartEnter();
    void handleTab(bool unindent);
    bool handleSmartBackspace();
    bool handleAutoPair(QKeyEvent *event);
    void refreshExtraSelections();
    void toggleLineComment();
    void toggleBlockComment();
    bool vscodeShortcut(QKeyEvent *event, bool execute);
    std::pair<int, int> selectedBlocks() const;
    void shiftLines(int firstBlock, int lastBlock, bool unindent);
    void moveLines(bool down);
    void duplicateLines(bool down);
    void deleteLines();
    void selectLines();

    QCompleter *m_completer = nullptr;
    QStringListModel *m_completerModel = nullptr;
    bool m_autocompleteEnabled = false;
    bool m_smartPython = false;
    bool m_commentShortcutsAvailable = false;
    QString m_lineComment;
    QString m_blockCommentStart;
    QString m_blockCommentEnd;
    bool m_lastHadHScroll = false;
    QString m_lastRequestedExpr;
    QList<LspDiagnostic> m_diagnostics;
    QColor m_errorColor = QColor(QStringLiteral("#F44542"));
    QColor m_warningColor = QColor(QStringLiteral("#FFC600"));
};

class AutoSizedTextBrowser;

class CellCardWidget final : public QFrame
{
    Q_OBJECT

public:
    CellCardWidget(int index,
                   const QJsonObject &cellObj,
                   const QString &notebookLang,
                   KSyntaxHighlighting::Repository &repo,
                   MarkdownRenderer &mdRenderer,
                   const RenderPalette &pal,
                   const KSyntaxHighlighting::Theme &theme,
                   const QFont &uiFont,
                   const QFont &monoFont,
                   int zoomOffset,
                   QWidget *parent = nullptr);

    int index() const { return m_index; }
    void setIndex(int idx);
    QString cellType() const { return m_cellType; }
    QString source() const;
    void setOutputs(int executionCount, const QJsonArray &outputs, bool hadError = false, qint64 elapsedMs = -1);
    void setRunning(bool running);
    void setActive(bool active);
    void focusEditor();
    void enterMarkdownEditMode();
    void exitMarkdownEditMode();
    void applyTheme(const RenderPalette &pal,
                    const KSyntaxHighlighting::Theme &theme,
                    const QFont &uiFont,
                    const QFont &monoFont,
                    int zoomOffset);
    void showCompletions(const QString &expr, const QStringList &items);
    void setDiagnostics(const QList<LspDiagnostic> &diagnostics);
    void showHoverTooltip(const QPoint &globalPos, const QString &text);
    void applyFormattedSource(const QString &formatted);
    int lineCount() const;

Q_SIGNALS:
    void activated(int index);
    void sourceEdited(int index, const QString &newSource);
    void runRequested(int index, bool advanceNext);
    void moveRequested(int index, int delta);
    void deleteRequested(int index);
    void addBelowRequested(int index, const QString &cellType);
    void completionRequested(int index, const QString &expr, int line, int column);
    void hoverRequested(int index, int line, int column, const QPoint &globalPos);
    void formatRequested(int index);

protected:
    void mousePressEvent(QMouseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void rebuildOutputs();
    void renderMarkdownPreview();
    void updateActiveStyle();

    enum class RunState {
        Idle,
        Running,
        Success,
        Error,
        Stale,
    };

    int m_index = 0;
    QString m_cellType;
    QString m_cellLang;
    QJsonObject m_cellObj;
    QString m_source;
    int m_executionCount = -1;
    QJsonArray m_outputs;
    RunState m_runState = RunState::Idle;
    qint64 m_elapsedMs = -1;
    bool m_running = false;
    bool m_active = false;
    bool m_markdownEditing = false;

    KSyntaxHighlighting::Repository &m_repo;
    MarkdownRenderer &m_mdRenderer;
    RenderPalette m_pal;
    KSyntaxHighlighting::Theme m_theme;
    QFont m_uiFont;
    QFont m_monoFont;
    int m_zoomOffset = 0;

    QFrame *m_accentBar = nullptr;
    QPushButton *m_runBtn = nullptr;
    QLabel *m_promptLabel = nullptr;
    QLabel *m_execBadge = nullptr;
    QLabel *m_langLabel = nullptr;
    QWidget *m_actionsBar = nullptr;
    QToolButton *m_editMdBtn = nullptr;
    CellCodeEditor *m_editor = nullptr;
    KSyntaxHighlighting::SyntaxHighlighter *m_highlighter = nullptr;
    AutoSizedTextBrowser *m_mdPreview = nullptr;
    QWidget *m_outputContainer = nullptr;
    QVBoxLayout *m_outputLayout = nullptr;
};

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

Q_SIGNALS:
    void viewJsonRequested();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void buildToolbar();
    void rebuildCells();
    bool canModifyNotebook();
    bool syncDocumentFromCells();
    bool writeDocumentFromRoot();
    void saveNotebook();
    void setActiveCell(int index);

    void onRunAll();
    void onRunCell(int index, bool advanceNext);
    void onFormatAll();
    void onFormatCell(int index);
    void onAddCell(int afterIndex, const QString &cellType);
    void onMoveCell(int index, int delta);
    void onDeleteCell(int index);
    void onClearOutputs();
    void onSelectPython();
    void onExportHtml();

    void onKernelStateChanged(bool running, bool busy, const QString &info);
    void onCellStarted(int index);
    void onCellFinished(int index, int executionCount, const QJsonArray &outputs, bool hadError);

    void updateStatusLabel();
    void updateThemeStyles();
    void syncLspDocument();
    void onLspDiagnostics(const QList<LspDiagnostic> &diagnostics);

    QPointer<KTextEditor::Document> m_doc;
    KSyntaxHighlighting::Repository &m_repo;
    MarkdownRenderer m_mdRenderer;
    NotebookRenderer m_notebookRenderer;
    NotebookKernel *m_kernel = nullptr;
    NotebookLspClient *m_lsp = nullptr;
    QString m_lspName;
    QHash<int, int> m_cellVirtualStartLines;
    QTimer m_lspSyncTimer;
    QHash<int, QPair<QString, QStringList>> m_pendingCompMerge;

    KSyntaxHighlighting::Theme m_theme;
    QFont m_monoFont;
    RenderPalette m_pal;
    int m_zoomOffset = 0;

    QJsonObject m_rootObj;
    QString m_notebookLang = QStringLiteral("python");
    bool m_validJson = true;
    QString m_parseError;
    QString m_lastSyncedText;
    QString m_kernelInfo = QStringLiteral("Python ready");
    bool m_customPythonChosen = false;
    bool m_updatingDoc = false;
    int m_activeCellIndex = 0;

    QTimer m_docSyncTimer;
    QHash<int, QElapsedTimer> m_cellTimers;

    QWidget *m_toolbar = nullptr;
    QPushButton *m_runAllBtn = nullptr;
    QPushButton *m_interruptBtn = nullptr;
    QPushButton *m_pythonBtn = nullptr;
    QLabel *m_statusLabel = nullptr;
    QLabel *m_errorBanner = nullptr;
    QScrollArea *m_scrollArea = nullptr;
    QWidget *m_cellsHost = nullptr;
    QVBoxLayout *m_cellsLayout = nullptr;
    QList<CellCardWidget *> m_cellCards;
};

} // namespace KateNotebook
