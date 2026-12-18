/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#pragma once

#include "markdownrenderer.h"
#include "notebooklsp.h"
#include "notebookpopups.h"

#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/Theme>

#include <QColor>
#include <QList>
#include <QPair>
#include <QPlainTextEdit>
#include <QPoint>
#include <QString>
#include <QStringList>

class QCompleter;
class QStandardItemModel;
class QWidget;

namespace KateNotebook
{

class LineNumberArea;

class CellCodeEditor final : public QPlainTextEdit
{
    Q_OBJECT

public:
    explicit CellCodeEditor(QWidget *parent = nullptr);

    void updateAutoHeight();
    void setAutocompleteEnabled(bool enabled);
    void setSmartPythonEnabled(bool enabled);
    void setLineNumbersVisible(bool visible);
    bool lineNumbersVisible() const { return m_lineNumbersVisible; }
    void setCommentMarkers(const QString &line, const QString &blockStart, const QString &blockEnd);
    void setCompleterPalette(const RenderPalette &pal);
    void setPopupAppearance(const RenderPalette &pal,
                            const KSyntaxHighlighting::Theme &theme,
                            const QFont &uiFont,
                            const QFont &monoFont,
                            KSyntaxHighlighting::Repository *repo);
    void showCompletions(const QString &expr, const QStringList &items);
    void showRichCompletions(const QString &expr, const QList<LspCompletionItem> &items);
    bool ownsCompletionPopup(const QWidget *widget) const;
    RichInfoPopup *infoPopup();
    void hidePopups();
    void setDiagnostics(const QList<LspDiagnostic> &diagnostics);
    void setSearchHighlights(const QList<QPair<int, int>> &ranges, int activeIndex = -1);
    void showHoverTooltip(const QPoint &globalPos, const QString &text);
    void showSignatureTooltip(const QPoint &globalPos, const QString &text);
    void applyFormattedTextUndoable(const QString &formatted);

    int lineNumberAreaWidth() const;
    void paintLineNumberArea(QPaintEvent *event);

Q_SIGNALS:
    void runRequested(bool advanceNext);
    void focusEntered();
    void escapePressed();
    void completionRequested(const QString &expr, int line, int column);
    void hoverRequested(int line, int column, const QPoint &globalPos);
    void signatureHelpRequested(int line, int column, const QPoint &globalPos);
    void formatRequested();

protected:
    bool event(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

private:
    QString expressionUnderCursor() const;
    QString trailingWord(const QString &expr) const;
    void insertCompletion(const QModelIndex &index);
    void triggerCompletion(bool forceManual);
    void handleSmartEnter();
    void handleTab(bool unindent);
    bool handleSmartBackspace();
    bool handleAutoPair(QKeyEvent *event);
    void refreshExtraSelections();
    void updateLineNumberAreaWidth();
    void updateLineNumberArea(const QRect &rect, int dy);
    void toggleLineComment();
    void toggleBlockComment();
    bool vscodeShortcut(QKeyEvent *event, bool execute);
    std::pair<int, int> selectedBlocks() const;
    void shiftLines(int firstBlock, int lastBlock, bool unindent);
    void moveLines(bool down);
    void duplicateLines(bool down);
    void deleteLines();
    void selectLines();

    void updateCompletionDocPopup(const QModelIndex &proxyIndex);
    RichInfoPopup *ensureInfoPopup();
    RichInfoPopup *ensureCompDocPopup();

    QCompleter *m_completer = nullptr;
    QStandardItemModel *m_completerModel = nullptr;
    CompletionItemDelegate *m_completerDelegate = nullptr;
    RichInfoPopup *m_infoPopup = nullptr;
    RichInfoPopup *m_compDocPopup = nullptr;
    RenderPalette m_popupPal;
    KSyntaxHighlighting::Theme m_popupTheme;
    QFont m_popupUiFont;
    QFont m_popupMonoFont;
    KSyntaxHighlighting::Repository *m_popupRepo = nullptr;
    LineNumberArea *m_lineNumberArea = nullptr;
    bool m_autocompleteEnabled = false;
    bool m_smartPython = false;
    bool m_lineNumbersVisible = false;
    bool m_commentShortcutsAvailable = false;
    QString m_lineComment;
    QString m_blockCommentStart;
    QString m_blockCommentEnd;
    bool m_lastHadHScroll = false;
    QString m_lastRequestedExpr;
    QList<LspDiagnostic> m_diagnostics;
    QList<QPair<int, int>> m_searchRanges;
    int m_activeSearchIndex = -1;
    QColor m_errorColor = QColor(QStringLiteral("#F44542"));
    QColor m_warningColor = QColor(QStringLiteral("#FFC600"));
    QColor m_gutterBg = QColor(QStringLiteral("#272428"));
    QColor m_gutterFg = QColor(QStringLiteral("#727072"));
    QColor m_gutterActiveFg = QColor(QStringLiteral("#FFD866"));
    QColor m_searchBg = QColor(QStringLiteral("#665530"));
    QColor m_searchActiveBg = QColor(QStringLiteral("#B8860B"));
};

} // namespace KateNotebook
