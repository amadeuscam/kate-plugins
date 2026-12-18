/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "cellcodeeditor.h"

#include <KLocalizedString>

#include <functional>
#include <utility>

#include <QAbstractItemView>
#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QCompleter>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QListView>
#include <QPainter>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScrollBar>
#include <QStandardItem>
#include <QStandardItemModel>
#include <QTextBlock>
#include <QTimer>
#include <QToolTip>
#include <QtMath>

namespace KateNotebook
{

namespace
{

} // namespace

class LineNumberArea final : public QWidget
{
public:
    explicit LineNumberArea(CellCodeEditor *editor)
        : QWidget(editor)
        , m_editor(editor)
    {
    }

    QSize sizeHint() const override
    {
        return QSize(m_editor->lineNumberAreaWidth(), 0);
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        m_editor->paintLineNumberArea(event);
    }

private:
    CellCodeEditor *m_editor = nullptr;
};

CellCodeEditor::CellCodeEditor(QWidget *parent)
    : QPlainTextEdit(parent)
{
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setContentsMargins(0, 0, 0, 0);
    setTabStopDistance(fontMetrics().horizontalAdvance(QLatin1Char(' ')) * 4);

    m_lineNumberArea = new LineNumberArea(this);
    m_lineNumberArea->hide();

    m_completerModel = new QStandardItemModel(this);
    m_completer = new QCompleter(m_completerModel, this);
    m_completer->setWidget(this);
    m_completer->setCompletionMode(QCompleter::PopupCompletion);
    m_completer->setCaseSensitivity(Qt::CaseInsensitive);
    m_completer->setCompletionRole(kCompletionInsertRole);
    m_completer->setMaxVisibleItems(10);

    m_completerDelegate = new CompletionItemDelegate(this);
    if (QAbstractItemView *popup = m_completer->popup()) {
        popup->setItemDelegate(m_completerDelegate);
        popup->setMouseTracking(true);
        popup->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        if (auto *lv = qobject_cast<QListView *>(popup)) {
            lv->setUniformItemSizes(true);
        }
        popup->installEventFilter(this);
    }

    connect(m_completer, QOverload<const QModelIndex &>::of(&QCompleter::activated),
            this, &CellCodeEditor::insertCompletion);
    connect(m_completer, QOverload<const QModelIndex &>::of(&QCompleter::highlighted),
            this, &CellCodeEditor::updateCompletionDocPopup);

    connect(this, &QPlainTextEdit::textChanged, this, &CellCodeEditor::updateAutoHeight);
    connect(this, &QPlainTextEdit::blockCountChanged, this, &CellCodeEditor::updateLineNumberAreaWidth);
    connect(this, &QPlainTextEdit::updateRequest, this, &CellCodeEditor::updateLineNumberArea);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, [this]() {
        if (m_lineNumbersVisible && m_lineNumberArea) {
            m_lineNumberArea->update();
        }
    });
    connect(document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged,
            this, &CellCodeEditor::updateAutoHeight);
    connect(horizontalScrollBar(), &QScrollBar::rangeChanged, this, [this](int, int maxVal) {
        const bool hasHScroll = (maxVal > 0);
        if (hasHScroll != m_lastHadHScroll) {
            m_lastHadHScroll = hasHScroll;
            QTimer::singleShot(0, this, &CellCodeEditor::updateAutoHeight);
        }
    });
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int val) {
        if (val != 0) {
            verticalScrollBar()->setValue(0);
        }
    });
    updateAutoHeight();
}

int CellCodeEditor::lineNumberAreaWidth() const
{
    if (!m_lineNumbersVisible) {
        return 0;
    }
    int digits = 1;
    int maxBlock = qMax(1, blockCount());
    while (maxBlock >= 10) {
        maxBlock /= 10;
        ++digits;
    }
    digits = qMax(2, digits);
    return 10 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits;
}

void CellCodeEditor::setLineNumbersVisible(bool visible)
{
    if (m_lineNumbersVisible == visible) {
        return;
    }
    m_lineNumbersVisible = visible;
    if (m_lineNumberArea) {
        m_lineNumberArea->setVisible(visible);
    }
    updateLineNumberAreaWidth();
    updateAutoHeight();
}

void CellCodeEditor::updateLineNumberAreaWidth()
{
    setViewportMargins(lineNumberAreaWidth(), 0, 0, 0);
    if (m_lineNumberArea && m_lineNumbersVisible) {
        const QRect cr = contentsRect();
        m_lineNumberArea->setGeometry(QRect(cr.left(), cr.top(), lineNumberAreaWidth(), cr.height()));
    }
}

void CellCodeEditor::updateLineNumberArea(const QRect &rect, int dy)
{
    if (!m_lineNumbersVisible || !m_lineNumberArea) {
        return;
    }
    if (dy) {
        m_lineNumberArea->scroll(0, dy);
    } else {
        m_lineNumberArea->update(0, rect.y(), m_lineNumberArea->width(), rect.height());
    }
    if (rect.contains(viewport()->rect())) {
        updateLineNumberAreaWidth();
    }
}

void CellCodeEditor::paintLineNumberArea(QPaintEvent *event)
{
    if (!m_lineNumbersVisible || !m_lineNumberArea) {
        return;
    }
    QPainter painter(m_lineNumberArea);
    painter.fillRect(event->rect(), m_gutterBg);
    painter.setFont(font());

    const int currentBlockNum = textCursor().blockNumber();
    QTextBlock block = firstVisibleBlock();
    int blockNumber = block.blockNumber();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    int bottom = top + qRound(blockBoundingRect(block).height());

    while (block.isValid() && top <= event->rect().bottom()) {
        if (block.isVisible() && bottom >= event->rect().top()) {
            painter.setPen(blockNumber == currentBlockNum ? m_gutterActiveFg : m_gutterFg);
            painter.drawText(0, top, m_lineNumberArea->width() - 6, fontMetrics().height(),
                             Qt::AlignRight | Qt::AlignVCenter,
                             QString::number(blockNumber + 1));
        }
        block = block.next();
        top = bottom;
        bottom = top + qRound(blockBoundingRect(block).height());
        ++blockNumber;
    }
}

void CellCodeEditor::updateAutoHeight()
{
    const int visualLines = qMax(1, qMax(document()->blockCount(), qCeil(document()->size().height())));
    const int lineH = fontMetrics().lineSpacing();
    const QMargins cm = contentsMargins();
    const int docMargin = qCeil(document()->documentMargin() * 2.0);
    const int chrome = cm.top() + cm.bottom() + frameWidth() * 2 + docMargin + 22;
    const bool needHScroll = horizontalScrollBar()->maximum() > 0 || horizontalScrollBar()->isVisible();
    m_lastHadHScroll = needHScroll;
    const int hScrollH = needHScroll
        ? (qMax(horizontalScrollBar()->height(), horizontalScrollBar()->sizeHint().height()) + 4)
        : 0;
    const int targetH = visualLines * lineH + chrome + hScrollH;
    if (height() != targetH) {
        setFixedHeight(targetH);
    }
    if (verticalScrollBar()->value() != 0) {
        verticalScrollBar()->setValue(0);
    }
}

void CellCodeEditor::setAutocompleteEnabled(bool enabled)
{
    m_autocompleteEnabled = enabled;
    if (!enabled && m_completer && m_completer->popup()) {
        m_completer->popup()->hide();
    }
}

void CellCodeEditor::setSmartPythonEnabled(bool enabled)
{
    m_smartPython = enabled;
}

void CellCodeEditor::setCommentMarkers(const QString &line, const QString &blockStart, const QString &blockEnd)
{
    m_commentShortcutsAvailable = true;
    m_lineComment = line;
    m_blockCommentStart = blockStart;
    m_blockCommentEnd = blockEnd;
}

void CellCodeEditor::setCompleterPalette(const RenderPalette &pal)
{
    m_errorColor = pal.errorForeground;
    m_warningColor = pal.warningColor.isValid() ? pal.warningColor : pal.promptOutColor;
    m_gutterBg = pal.isDark ? pal.background.darker(132) : pal.tableHeaderBackground;
    m_gutterFg = pal.quoteText;
    m_gutterActiveFg = pal.promptInColor;
    m_searchBg = pal.isDark ? QColor(QStringLiteral("#5C4D26")) : QColor(QStringLiteral("#FFF3BF"));
    m_searchActiveBg = pal.isDark ? QColor(QStringLiteral("#9C7A1F")) : QColor(QStringLiteral("#FFD43B"));
    if (m_lineNumberArea) {
        m_lineNumberArea->update();
    }
    refreshExtraSelections();
    if (m_completerDelegate) {
        m_completerDelegate->setPalette(pal);
    }
    if (m_completer && m_completer->popup()) {
        m_completer->popup()->setStyleSheet(styledCompletionPopupSheet(pal));
        m_completer->popup()->setFont(font());
    }
}

void CellCodeEditor::setPopupAppearance(const RenderPalette &pal,
                                        const KSyntaxHighlighting::Theme &theme,
                                        const QFont &uiFont,
                                        const QFont &monoFont,
                                        KSyntaxHighlighting::Repository *repo)
{
    m_popupPal = pal;
    m_popupTheme = theme;
    m_popupUiFont = uiFont;
    m_popupMonoFont = monoFont;
    m_popupRepo = repo;
    setCompleterPalette(pal);
    if (m_infoPopup) {
        m_infoPopup->setAppearance(pal, theme, uiFont, monoFont, repo);
    }
    if (m_compDocPopup) {
        m_compDocPopup->setAppearance(pal, theme, uiFont, monoFont, repo);
    }
}

RichInfoPopup *CellCodeEditor::ensureInfoPopup()
{
    if (!m_infoPopup) {
        m_infoPopup = new RichInfoPopup(this);
        m_infoPopup->setAppearance(m_popupPal, m_popupTheme, m_popupUiFont, m_popupMonoFont, m_popupRepo);
    }
    return m_infoPopup;
}

RichInfoPopup *CellCodeEditor::ensureCompDocPopup()
{
    if (!m_compDocPopup) {
        m_compDocPopup = new RichInfoPopup(this);
        m_compDocPopup->setAppearance(m_popupPal, m_popupTheme, m_popupUiFont, m_popupMonoFont, m_popupRepo);
    }
    return m_compDocPopup;
}

RichInfoPopup *CellCodeEditor::infoPopup()
{
    return ensureInfoPopup();
}

void CellCodeEditor::hidePopups()
{
    if (m_infoPopup) {
        m_infoPopup->hide();
    }
    if (m_compDocPopup) {
        m_compDocPopup->hide();
    }
}

QString CellCodeEditor::expressionUnderCursor() const
{
    const QTextCursor tc = textCursor();
    const QString lineText = tc.block().text().left(tc.positionInBlock());
    static const QRegularExpression exprRe(QStringLiteral("([A-Za-z_][A-Za-z0-9_]*(?:\\.[A-Za-z_0-9]*)*)$"));
    const auto m = exprRe.match(lineText);
    return m.hasMatch() ? m.captured(1) : QString();
}

QString CellCodeEditor::trailingWord(const QString &expr) const
{
    const int dot = expr.lastIndexOf(QLatin1Char('.'));
    return (dot >= 0) ? expr.mid(dot + 1) : expr;
}

void CellCodeEditor::insertCompletion(const QModelIndex &index)
{
    if (isReadOnly() || !m_completer || m_completer->widget() != this || !index.isValid()) {
        return;
    }
    QString completion = index.data(kCompletionInsertRole).toString();
    if (completion.isEmpty()) {
        completion = index.data(Qt::DisplayRole).toString();
    }
    QTextCursor tc = textCursor();
    const QString prefix = m_completer->completionPrefix();
    if (!prefix.isEmpty()) {
        tc.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor, prefix.length());
        tc.removeSelectedText();
    }
    tc.insertText(completion);
    setTextCursor(tc);
    if (m_compDocPopup) {
        m_compDocPopup->hide();
    }
}

void CellCodeEditor::triggerCompletion(bool forceManual)
{
    if (!m_autocompleteEnabled) {
        return;
    }
    const QString expr = expressionUnderCursor();
    const QString word = trailingWord(expr);
    const bool afterDot = expr.contains(QLatin1Char('.'));

    if (!forceManual && !afterDot && word.length() < 2) {
        if (m_completer && m_completer->popup()) {
            m_completer->popup()->hide();
        }
        return;
    }
    if (expr.isEmpty() && !forceManual) {
        return;
    }

    const QTextCursor tc = textCursor();
    m_lastRequestedExpr = expr;
    Q_EMIT completionRequested(expr, tc.blockNumber(), tc.positionInBlock());
}

void CellCodeEditor::showCompletions(const QString &expr, const QStringList &items)
{
    QList<LspCompletionItem> rich;
    rich.reserve(items.size());
    for (const QString &it : items) {
        rich.append({it, it, QString(), QString(), 0});
    }
    showRichCompletions(expr, rich);
}

void CellCodeEditor::showRichCompletions(const QString &expr, const QList<LspCompletionItem> &items)
{
    if (isReadOnly() || !m_autocompleteEnabled || !m_completer || !hasFocus()) {
        return;
    }
    if (expr != expressionUnderCursor()) {
        return;
    }
    if (items.isEmpty()) {
        m_completer->popup()->hide();
        if (m_compDocPopup) {
            m_compDocPopup->hide();
        }
        return;
    }
    const QString prefix = trailingWord(expr);
    if (items.size() == 1 && items.first().insertText == prefix) {
        m_completer->popup()->hide();
        if (m_compDocPopup) {
            m_compDocPopup->hide();
        }
        return;
    }

    if (m_completerDelegate) {
        m_completerDelegate->setMatchPrefix(prefix);
    }

    m_completerModel->clear();
    for (const LspCompletionItem &ci : items) {
        const QString effectiveInsert = ci.insertText.isEmpty() ? ci.label : ci.insertText;
        const QString displayLabel = ci.label.isEmpty() ? effectiveInsert : ci.label;
        auto *item = new QStandardItem(displayLabel);
        item->setData(effectiveInsert, kCompletionInsertRole);
        item->setData(displayLabel, kCompletionLabelRole);
        item->setData(ci.detail, kCompletionDetailRole);
        item->setData(ci.kind, kCompletionKindRole);
        item->setData(ci.documentation, kCompletionDocRole);
        m_completerModel->appendRow(item);
    }

    m_completer->setCompletionPrefix(prefix);
    const QModelIndex firstIdx = m_completer->completionModel()->index(0, 0);
    m_completer->popup()->setCurrentIndex(firstIdx);

    QRect cr = cursorRect();
    cr.translate(viewportMargins().left(), 4);
    const int colW = m_completer->popup()->sizeHintForColumn(0);
    const int sbW = m_completer->popup()->verticalScrollBar()->sizeHint().width();
    cr.setWidth(qBound(280, colW + sbW + 16, 540));
    m_completer->complete(cr);

    if (firstIdx.isValid()) {
        updateCompletionDocPopup(firstIdx);
    }
}

void CellCodeEditor::updateCompletionDocPopup(const QModelIndex &proxyIndex)
{
    if (!m_completer || !m_completer->popup() || !m_completer->popup()->isVisible() || !proxyIndex.isValid()) {
        if (m_compDocPopup) {
            m_compDocPopup->hide();
        }
        return;
    }

    const QString doc = proxyIndex.data(kCompletionDocRole).toString().trimmed();
    const QString detail = proxyIndex.data(kCompletionDetailRole).toString().trimmed();
    const QString label = proxyIndex.data(kCompletionLabelRole).toString().trimmed();

    if (doc.isEmpty() && detail.size() < 24) {
        if (m_compDocPopup) {
            m_compDocPopup->hide();
        }
        return;
    }

    QString md;
    if (!detail.isEmpty()) {
        md = QStringLiteral("```python\n%1\n```").arg(detail);
    }
    if (!doc.isEmpty()) {
        if (!md.isEmpty()) {
            md.append(QStringLiteral("\n\n"));
        }
        md.append(doc.size() <= 700 ? doc : (doc.left(697) + QStringLiteral("...")));
    }

    const QWidget *popup = m_completer->popup();
    const QRect popupGeo(popup->mapToGlobal(QPoint(0, 0)), popup->size());
    ensureCompDocPopup()->showMarkdown(RichInfoPopup::Kind::CompletionDoc,
                                       label.isEmpty() ? i18n("Documentation") : label,
                                       md,
                                       popupGeo.topRight(),
                                       popupGeo);
}

bool CellCodeEditor::ownsCompletionPopup(const QWidget *widget) const
{
    const auto *popup = m_completer->popup();
    return popup->isVisible() && (widget == popup || popup->isAncestorOf(widget));
}

void CellCodeEditor::setDiagnostics(const QList<LspDiagnostic> &diagnostics)
{
    m_diagnostics = diagnostics;
    refreshExtraSelections();
}

void CellCodeEditor::setSearchHighlights(const QList<QPair<int, int>> &ranges, int activeIndex)
{
    m_searchRanges = ranges;
    m_activeSearchIndex = activeIndex;
    refreshExtraSelections();
}

void CellCodeEditor::refreshExtraSelections()
{
    QList<QTextEdit::ExtraSelection> sels;
    sels.reserve(m_diagnostics.size() + m_searchRanges.size());

    for (int i = 0; i < m_searchRanges.size(); ++i) {
        const auto &r = m_searchRanges.at(i);
        QTextCursor tc(document());
        tc.setPosition(qBound(0, r.first, document()->characterCount() - 1));
        tc.setPosition(qBound(0, r.second, document()->characterCount() - 1), QTextCursor::KeepAnchor);
        QTextEdit::ExtraSelection sel;
        sel.cursor = tc;
        sel.format.setBackground(i == m_activeSearchIndex ? m_searchActiveBg : m_searchBg);
        sels.append(sel);
    }

    for (const LspDiagnostic &d : m_diagnostics) {
        const QTextBlock blk = document()->findBlockByNumber(d.line);
        if (!blk.isValid()) {
            continue;
        }
        const int lineLen = blk.text().size();
        const int sCol = qBound(0, d.startCol, lineLen);
        int eCol = qBound(sCol, d.endCol, lineLen);
        if (eCol == sCol && lineLen > sCol) {
            eCol = sCol + 1;
        }

        QTextCursor tc(blk);
        tc.setPosition(blk.position() + sCol);
        tc.setPosition(blk.position() + eCol, QTextCursor::KeepAnchor);

        QTextEdit::ExtraSelection sel;
        sel.cursor = tc;
        QTextCharFormat fmt;
        fmt.setUnderlineStyle(QTextCharFormat::WaveUnderline);
        fmt.setUnderlineColor(d.severity <= 1 ? m_errorColor : m_warningColor);
        sel.format = fmt;
        sels.append(sel);
    }

    setExtraSelections(sels);
}

void CellCodeEditor::showHoverTooltip(const QPoint &globalPos, const QString &text)
{
    if (text.isEmpty() || !underMouse()) {
        return;
    }
    ensureInfoPopup()->showMarkdown(RichInfoPopup::Kind::Hover, i18n("Symbol Info"), text, globalPos);
}

void CellCodeEditor::showSignatureTooltip(const QPoint &globalPos, const QString &text)
{
    if (text.isEmpty() || !hasFocus()) {
        return;
    }
    ensureInfoPopup()->showMarkdown(RichInfoPopup::Kind::Signature, i18n("Signature"), text, globalPos);
}

void CellCodeEditor::applyFormattedTextUndoable(const QString &formatted)
{
    if (isReadOnly() || formatted == toPlainText()) {
        return;
    }
    const QTextCursor oldTc = textCursor();
    const int oldBlock = oldTc.blockNumber();
    const int oldCol = oldTc.positionInBlock();

    QTextCursor edit(document());
    edit.beginEditBlock();
    edit.select(QTextCursor::Document);
    edit.insertText(formatted);
    edit.endEditBlock();

    const int targetBlock = qBound(0, oldBlock, document()->blockCount() - 1);
    const QTextBlock blk = document()->findBlockByNumber(targetBlock);
    if (blk.isValid()) {
        QTextCursor newTc(blk);
        newTc.setPosition(blk.position() + qBound(0, oldCol, blk.text().size()));
        setTextCursor(newTc);
    }
}

bool CellCodeEditor::event(QEvent *event)
{
    if (event->type() == QEvent::ShortcutOverride && vscodeShortcut(static_cast<QKeyEvent *>(event), false)) {
        event->accept();
        return true;
    }
    if (event->type() == QEvent::ToolTip) {
        auto *he = static_cast<QHelpEvent *>(event);
        const QPoint vpPos = viewport()->mapFrom(this, he->pos());
        const QTextCursor tc = cursorForPosition(vpPos);
        const int line = tc.blockNumber();
        const int col = tc.positionInBlock();

        QList<LspDiagnostic> matchedDiags;
        for (const LspDiagnostic &d : m_diagnostics) {
            if (d.line == line && col >= qMax(0, d.startCol - 1) && col <= d.endCol + 1) {
                matchedDiags.append(d);
            }
        }
        if (!matchedDiags.isEmpty()) {
            ensureInfoPopup()->showDiagnostics(matchedDiags, he->globalPos());
            return true;
        }
        if (m_smartPython) {
            Q_EMIT hoverRequested(line, col, he->globalPos());
            return true;
        }
    }
    return QPlainTextEdit::event(event);
}

bool CellCodeEditor::eventFilter(QObject *watched, QEvent *event)
{
    if (m_completer && watched == m_completer->popup()) {
        if (event->type() == QEvent::Hide && m_compDocPopup) {
            m_compDocPopup->hide();
        }
    }
    return QPlainTextEdit::eventFilter(watched, event);
}

void CellCodeEditor::toggleLineComment()
{
    if (m_lineComment.isEmpty()) {
        QToolTip::showText(mapToGlobal(cursorRect().bottomLeft()), i18n("This language does not define a line comment."), this);
        return;
    }
    QTextCursor selection = textCursor();
    const QTextBlock first = document()->findBlock(selection.selectionStart());
    QTextBlock last = document()->findBlock(selection.selectionEnd());
    if (selection.hasSelection() && selection.selectionEnd() == last.position() && last != first) {
        last = last.previous();
    }
    bool allCommented = true;
    bool hasText = false;
    for (QTextBlock block = first; block.isValid() && block.blockNumber() <= last.blockNumber(); block = block.next()) {
        const QString text = block.text().trimmed();
        if (!text.isEmpty()) {
            hasText = true;
            allCommented &= text.startsWith(m_lineComment);
        }
    }
    if (!hasText) {
        return;
    }
    QTextCursor edit(document());
    edit.beginEditBlock();
    for (QTextBlock block = last; block.isValid() && block.blockNumber() >= first.blockNumber(); block = block.previous()) {
        const QString line = block.text();
        int indentation = 0;
        while (indentation < line.size() && line.at(indentation).isSpace()) {
            ++indentation;
        }
        if (indentation == line.size()) {
            continue;
        }
        edit.setPosition(block.position() + indentation);
        if (allCommented) {
            int length = m_lineComment.size();
            if (indentation + length < line.size() && line.at(indentation + length) == QLatin1Char(' ')) {
                ++length;
            }
            edit.setPosition(edit.position() + length, QTextCursor::KeepAnchor);
            edit.removeSelectedText();
        } else {
            edit.insertText(m_lineComment + QLatin1Char(' '));
        }
    }
    edit.endEditBlock();
    setTextCursor(selection);
}

void CellCodeEditor::toggleBlockComment()
{
    if (m_blockCommentStart.isEmpty() || m_blockCommentEnd.isEmpty()) {
        QToolTip::showText(mapToGlobal(cursorRect().bottomLeft()), i18n("This language does not define a block comment."), this);
        return;
    }
    QTextCursor cursor = textCursor();
    if (!cursor.hasSelection()) {
        const QString line = cursor.block().text();
        int indentation = 0;
        while (indentation < line.size() && line.at(indentation).isSpace()) {
            ++indentation;
        }
        cursor.setPosition(cursor.block().position() + indentation);
        cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
    }
    const int start = cursor.selectionStart();
    QString selected = cursor.selectedText();
    selected.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
    QString replacement;
    if (selected.size() >= m_blockCommentStart.size() + m_blockCommentEnd.size()
        && selected.startsWith(m_blockCommentStart) && selected.endsWith(m_blockCommentEnd)) {
        replacement = selected.mid(m_blockCommentStart.size(), selected.size() - m_blockCommentStart.size() - m_blockCommentEnd.size());
    } else {
        replacement = m_blockCommentStart + selected + m_blockCommentEnd;
    }
    cursor.beginEditBlock();
    cursor.insertText(replacement);
    cursor.endEditBlock();
    cursor.setPosition(start);
    cursor.setPosition(start + replacement.size(), QTextCursor::KeepAnchor);
    setTextCursor(cursor);
}

void CellCodeEditor::handleSmartEnter()
{
    QTextCursor tc = textCursor();
    const QString lineText = tc.block().text();
    const int posInBlock = tc.positionInBlock();
    const QString beforeCursor = lineText.left(posInBlock);

    int indentLen = 0;
    while (indentLen < lineText.size() && lineText.at(indentLen) == QLatin1Char(' ')) {
        ++indentLen;
    }
    QString indent = lineText.left(indentLen);

    if (m_smartPython) {
        QString codePart = beforeCursor.trimmed();
        bool inSingle = false;
        bool inDouble = false;
        for (int i = 0; i < codePart.size(); ++i) {
            const QChar ch = codePart.at(i);
            if (ch == QLatin1Char('\\')) {
                ++i;
                continue;
            }
            if (ch == QLatin1Char('\'') && !inDouble) {
                inSingle = !inSingle;
            } else if (ch == QLatin1Char('"') && !inSingle) {
                inDouble = !inDouble;
            } else if (ch == QLatin1Char('#') && !inSingle && !inDouble) {
                codePart = codePart.left(i).trimmed();
                break;
            }
        }

        if (codePart.endsWith(QLatin1Char(':'))) {
            indent.append(QStringLiteral("    "));
        } else {
            static const QRegularExpression dedentRe(QStringLiteral("^(return|pass|break|continue|raise)(\\s|$)"));
            if (dedentRe.match(codePart).hasMatch() && indent.size() >= 4) {
                indent.chop(4);
            }
        }
    }

    tc.beginEditBlock();
    tc.insertText(QLatin1Char('\n') + indent);
    tc.endEditBlock();
    setTextCursor(tc);
}

void CellCodeEditor::shiftLines(int firstBlock, int lastBlock, bool unindent)
{
    QTextCursor work(document());
    work.beginEditBlock();
    for (int b = firstBlock; b <= lastBlock; ++b) {
        const QTextBlock blk = document()->findBlockByNumber(b);
        if (!blk.isValid()) {
            continue;
        }
        work.setPosition(blk.position());
        if (!unindent) {
            work.insertText(QStringLiteral("    "));
        } else {
            const QString txt = blk.text();
            int spaces = 0;
            while (spaces < 4 && spaces < txt.size() && txt.at(spaces) == QLatin1Char(' ')) {
                ++spaces;
            }
            if (spaces > 0) {
                work.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor, spaces);
                work.removeSelectedText();
            }
        }
    }
    work.endEditBlock();
}

std::pair<int, int> CellCodeEditor::selectedBlocks() const
{
    const QTextCursor selection = textCursor();
    const QTextBlock first = document()->findBlock(selection.selectionStart());
    QTextBlock last = document()->findBlock(selection.selectionEnd());
    if (selection.hasSelection() && selection.selectionEnd() == last.position() && last != first) {
        last = last.previous();
    }
    return {first.blockNumber(), last.blockNumber()};
}

void CellCodeEditor::moveLines(bool down)
{
    const auto [firstNumber, lastNumber] = selectedBlocks();
    const QTextBlock first = document()->findBlockByNumber(firstNumber);
    const QTextBlock last = document()->findBlockByNumber(lastNumber);
    const QTextBlock neighbour = down ? last.next() : first.previous();
    if (!neighbour.isValid()) {
        return;
    }
    QStringList lines;
    for (QTextBlock block = first; block.isValid() && block.blockNumber() <= lastNumber; block = block.next()) {
        lines << block.text();
    }
    const QString moved = lines.join(QLatin1Char('\n'));
    const QString other = neighbour.text();
    const int shift = down ? other.size() + 1 : -(other.size() + 1);
    const QTextCursor selection = textCursor();
    const int anchor = selection.anchor() + shift;
    const int position = selection.position() + shift;

    QTextCursor edit(document());
    edit.beginEditBlock();
    edit.setPosition(down ? first.position() : neighbour.position());
    edit.setPosition(down ? neighbour.position() + other.size() : last.position() + last.text().size(), QTextCursor::KeepAnchor);
    edit.insertText(down ? other + QLatin1Char('\n') + moved : moved + QLatin1Char('\n') + other);
    edit.endEditBlock();

    QTextCursor restored(document());
    restored.setPosition(anchor);
    restored.setPosition(position, QTextCursor::KeepAnchor);
    setTextCursor(restored);
}

void CellCodeEditor::duplicateLines(bool down)
{
    const auto [firstNumber, lastNumber] = selectedBlocks();
    const QTextBlock first = document()->findBlockByNumber(firstNumber);
    const QTextBlock last = document()->findBlockByNumber(lastNumber);
    QStringList lines;
    for (QTextBlock block = first; block.isValid() && block.blockNumber() <= lastNumber; block = block.next()) {
        lines << block.text();
    }
    const QString copy = lines.join(QLatin1Char('\n'));
    const QTextCursor selection = textCursor();
    const int shift = down ? copy.size() + 1 : 0;
    const int anchor = selection.anchor() + shift;
    const int position = selection.position() + shift;

    QTextCursor edit(document());
    edit.beginEditBlock();
    if (down) {
        edit.setPosition(last.position() + last.text().size());
        edit.insertText(QLatin1Char('\n') + copy);
    } else {
        edit.setPosition(first.position());
        edit.insertText(copy + QLatin1Char('\n'));
    }
    edit.endEditBlock();

    QTextCursor restored(document());
    restored.setPosition(anchor);
    restored.setPosition(position, QTextCursor::KeepAnchor);
    setTextCursor(restored);
}

void CellCodeEditor::deleteLines()
{
    const auto [firstNumber, lastNumber] = selectedBlocks();
    const QTextBlock first = document()->findBlockByNumber(firstNumber);
    const QTextBlock last = document()->findBlockByNumber(lastNumber);
    QTextCursor edit(document());
    edit.beginEditBlock();
    if (last.next().isValid()) {
        edit.setPosition(first.position());
        edit.setPosition(last.next().position(), QTextCursor::KeepAnchor);
    } else if (first.previous().isValid()) {
        const QTextBlock previous = first.previous();
        edit.setPosition(previous.position() + previous.text().size());
        edit.setPosition(last.position() + last.text().size(), QTextCursor::KeepAnchor);
    } else {
        edit.setPosition(first.position());
        edit.setPosition(last.position() + last.text().size(), QTextCursor::KeepAnchor);
    }
    edit.removeSelectedText();
    edit.endEditBlock();
    setTextCursor(edit);
}

void CellCodeEditor::selectLines()
{
    const QTextCursor current = textCursor();
    const QTextBlock first = document()->findBlock(current.selectionStart());
    const QTextBlock last = document()->findBlock(current.selectionEnd());
    QTextCursor selection(document());
    selection.setPosition(first.position());
    selection.setPosition(last.next().isValid() ? last.next().position() : last.position() + last.text().size(), QTextCursor::KeepAnchor);
    setTextCursor(selection);
}

bool CellCodeEditor::vscodeShortcut(QKeyEvent *event, bool execute)
{
    if (isReadOnly() || !qApp->property("kate-vscode-personal-keybindings").toBool()) {
        return false;
    }
    const auto modifiers = event->modifiers() & ~Qt::KeypadModifier;
    const int key = event->key();
    const bool ctrl = modifiers == Qt::ControlModifier;
    const bool alt = modifiers == Qt::AltModifier;
    const bool altShift = modifiers == (Qt::AltModifier | Qt::ShiftModifier);
    const bool commentAvailable = m_commentShortcutsAvailable;

    std::function<void()> action;
    if (ctrl && (key == Qt::Key_8 || key == Qt::Key_Slash) && commentAvailable) {
        action = [this] { toggleLineComment(); };
    } else if (((ctrl && key == Qt::Key_7) || (altShift && key == Qt::Key_A)) && commentAvailable) {
        action = [this] { toggleBlockComment(); };
    } else if (alt && (key == Qt::Key_Up || key == Qt::Key_Down)) {
        action = [this, down = key == Qt::Key_Down] { moveLines(down); };
    } else if (altShift && (key == Qt::Key_Up || key == Qt::Key_Down)) {
        action = [this, down = key == Qt::Key_Down] { duplicateLines(down); };
    } else if (modifiers == (Qt::ControlModifier | Qt::ShiftModifier) && key == Qt::Key_K) {
        action = [this] { deleteLines(); };
    } else if (ctrl && key == Qt::Key_L) {
        action = [this] { selectLines(); };
    } else if (ctrl && (key == Qt::Key_BracketRight || key == Qt::Key_BracketLeft)) {
        action = [this, unindent = key == Qt::Key_BracketLeft] {
            const auto [first, last] = selectedBlocks();
            shiftLines(first, last, unindent);
        };
    } else {
        return false;
    }
    if (execute) {
        action();
    }
    return true;
}

void CellCodeEditor::handleTab(bool unindent)
{
    QTextCursor tc = textCursor();
    if (tc.hasSelection()) {
        const auto [firstBlock, lastBlock] = selectedBlocks();
        shiftLines(firstBlock, lastBlock, unindent);
        return;
    }

    if (!unindent) {
        const int col = tc.positionInBlock();
        const int spaces = 4 - (col % 4);
        tc.insertText(QString(spaces, QLatin1Char(' ')));
    } else {
        const QString line = tc.block().text();
        const int col = tc.positionInBlock();
        int leading = 0;
        while (leading < line.size() && line.at(leading) == QLatin1Char(' ')) {
            ++leading;
        }
        if (leading > 0) {
            const int del = qMin(4, leading);
            tc.beginEditBlock();
            tc.setPosition(tc.block().position());
            tc.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor, del);
            tc.removeSelectedText();
            tc.setPosition(tc.block().position() + qMax(0, col - del));
            tc.endEditBlock();
            setTextCursor(tc);
        }
    }
}

bool CellCodeEditor::handleSmartBackspace()
{
    QTextCursor tc = textCursor();
    if (tc.hasSelection()) {
        return false;
    }
    const QString line = tc.block().text();
    const int col = tc.positionInBlock();

    if (m_smartPython && col > 0 && col < line.size()) {
        const QChar prev = line.at(col - 1);
        const QChar next = line.at(col);
        const bool isPair = (prev == QLatin1Char('(') && next == QLatin1Char(')'))
            || (prev == QLatin1Char('[') && next == QLatin1Char(']'))
            || (prev == QLatin1Char('{') && next == QLatin1Char('}'))
            || (prev == QLatin1Char('"') && next == QLatin1Char('"'))
            || (prev == QLatin1Char('\'') && next == QLatin1Char('\''));
        if (isPair) {
            tc.beginEditBlock();
            tc.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor, 1);
            tc.removeSelectedText();
            tc.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor, 1);
            tc.removeSelectedText();
            tc.endEditBlock();
            setTextCursor(tc);
            return true;
        }
    }

    if (col >= 4) {
        bool onlySpacesBefore = true;
        for (int i = 0; i < col; ++i) {
            if (line.at(i) != QLatin1Char(' ')) {
                onlySpacesBefore = false;
                break;
            }
        }
        if (onlySpacesBefore) {
            const int del = ((col - 1) % 4) + 1;
            tc.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor, del);
            tc.removeSelectedText();
            setTextCursor(tc);
            return true;
        }
    }
    return false;
}

bool CellCodeEditor::handleAutoPair(QKeyEvent *event)
{
    if (!m_smartPython || event->text().size() != 1) {
        return false;
    }
    const QChar ch = event->text().at(0);
    QChar closeCh;
    if (ch == QLatin1Char('(')) closeCh = QLatin1Char(')');
    else if (ch == QLatin1Char('[')) closeCh = QLatin1Char(']');
    else if (ch == QLatin1Char('{')) closeCh = QLatin1Char('}');
    else if (ch == QLatin1Char('"')) closeCh = QLatin1Char('"');
    else if (ch == QLatin1Char('\'')) closeCh = QLatin1Char('\'');

    QTextCursor tc = textCursor();
    const QString line = tc.block().text();
    const int col = tc.positionInBlock();

    if ((ch == QLatin1Char(')') || ch == QLatin1Char(']') || ch == QLatin1Char('}')
         || ch == QLatin1Char('"') || ch == QLatin1Char('\''))
        && !tc.hasSelection() && col < line.size() && line.at(col) == ch) {
        tc.movePosition(QTextCursor::Right);
        setTextCursor(tc);
        return true;
    }

    if (closeCh.isNull()) {
        return false;
    }

    if (tc.hasSelection()) {
        const QString sel = tc.selectedText();
        tc.beginEditBlock();
        tc.insertText(QString(ch) + sel + closeCh);
        tc.endEditBlock();
        setTextCursor(tc);
        return true;
    }

    if ((ch == QLatin1Char('"') || ch == QLatin1Char('\'')) && col > 0) {
        const QChar prev = line.at(col - 1);
        if (prev == ch || prev.isLetterOrNumber() || prev == QLatin1Char('_')) {
            return false;
        }
    }
    if (col < line.size() && (line.at(col).isLetterOrNumber() || line.at(col) == QLatin1Char('_'))) {
        return false;
    }

    tc.beginEditBlock();
    tc.insertText(QString(ch) + closeCh);
    tc.movePosition(QTextCursor::Left);
    tc.endEditBlock();
    setTextCursor(tc);
    return true;
}

void CellCodeEditor::keyPressEvent(QKeyEvent *event)
{
    if (isReadOnly()) {
        if (event->key() == Qt::Key_Escape) {
            Q_EMIT escapePressed();
            return;
        }
        QPlainTextEdit::keyPressEvent(event);
        return;
    }
    if (vscodeShortcut(event, true)) {
        if (m_completer && m_completer->popup()->isVisible()) {
            m_completer->popup()->hide();
        }
        return;
    }
    if (m_completer && m_completer->popup()->isVisible()) {
        switch (event->key()) {
        case Qt::Key_Enter:
        case Qt::Key_Return:
        case Qt::Key_Tab:
        case Qt::Key_Escape:
        case Qt::Key_Backtab:
            event->ignore();
            return;
        default:
            break;
        }
    }

    if (event->key() == Qt::Key_Escape && event->modifiers() == Qt::NoModifier) {
        hidePopups();
        Q_EMIT escapePressed();
        return;
    }

    if (m_autocompleteEnabled && event->key() == Qt::Key_Space
        && (event->modifiers() == (Qt::ControlModifier | Qt::ShiftModifier))) {
        const QTextCursor tc = textCursor();
        const QPoint gp = viewport()->mapToGlobal(cursorRect().bottomLeft());
        Q_EMIT signatureHelpRequested(tc.blockNumber(), tc.positionInBlock(), gp);
        return;
    }

    if (m_autocompleteEnabled && event->key() == Qt::Key_Space && (event->modifiers() & Qt::ControlModifier)) {
        triggerCompletion(true);
        return;
    }

    if (m_smartPython && ((event->key() == Qt::Key_F && (event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) == (Qt::ControlModifier | Qt::ShiftModifier))
                          || (event->key() == Qt::Key_L && (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) == (Qt::ControlModifier | Qt::AltModifier)))) {
        Q_EMIT formatRequested();
        return;
    }

    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
        && (event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier))) {
        const bool advance = (event->modifiers() & Qt::ShiftModifier);
        Q_EMIT runRequested(advance);
        return;
    }

    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
        && event->modifiers() == Qt::NoModifier) {
        handleSmartEnter();
        return;
    }

    if (event->key() == Qt::Key_Tab && event->modifiers() == Qt::NoModifier) {
        handleTab(false);
        return;
    }

    if (event->key() == Qt::Key_Backtab) {
        handleTab(true);
        return;
    }

    if (event->key() == Qt::Key_Backspace && event->modifiers() == Qt::NoModifier) {
        if (handleSmartBackspace()) {
            return;
        }
    }

    if (handleAutoPair(event)) {
        if (m_autocompleteEnabled && event->text() == QStringLiteral("(")) {
            const QTextCursor tc = textCursor();
            const QPoint gp = viewport()->mapToGlobal(cursorRect().bottomLeft());
            Q_EMIT signatureHelpRequested(tc.blockNumber(), tc.positionInBlock(), gp);
        }
        return;
    }

    QPlainTextEdit::keyPressEvent(event);

    if (m_autocompleteEnabled) {
        const QString t = event->text();
        if (t == QStringLiteral("(") || t == QStringLiteral(",")) {
            const QTextCursor tc = textCursor();
            const QPoint gp = viewport()->mapToGlobal(cursorRect().bottomLeft());
            Q_EMIT signatureHelpRequested(tc.blockNumber(), tc.positionInBlock(), gp);
        }
        const bool isTriggerChar = !t.isEmpty() && (t.at(0).isLetterOrNumber() || t.at(0) == QLatin1Char('_') || t.at(0) == QLatin1Char('.'));
        if (isTriggerChar) {
            triggerCompletion(false);
        } else if (event->key() == Qt::Key_Backspace) {
            if (m_completer && m_completer->popup()->isVisible()) {
                triggerCompletion(false);
            }
        } else if (m_completer && m_completer->popup()->isVisible()
                   && event->key() != Qt::Key_Shift && event->key() != Qt::Key_Control) {
            m_completer->popup()->hide();
        }
    }
}

void CellCodeEditor::focusInEvent(QFocusEvent *event)
{
    QPlainTextEdit::focusInEvent(event);
    Q_EMIT focusEntered();
}

void CellCodeEditor::focusOutEvent(QFocusEvent *event)
{
    QPlainTextEdit::focusOutEvent(event);
    if (m_infoPopup) {
        m_infoPopup->scheduleHide(180);
    }
    if (m_compDocPopup) {
        m_compDocPopup->hide();
    }
}

void CellCodeEditor::leaveEvent(QEvent *event)
{
    QPlainTextEdit::leaveEvent(event);
    if (m_infoPopup) {
        m_infoPopup->scheduleHide(260);
    }
}

void CellCodeEditor::resizeEvent(QResizeEvent *event)
{
    QPlainTextEdit::resizeEvent(event);
    if (m_lineNumberArea && m_lineNumbersVisible) {
        const QRect cr = contentsRect();
        m_lineNumberArea->setGeometry(QRect(cr.left(), cr.top(), lineNumberAreaWidth(), cr.height()));
    }
    updateAutoHeight();
}

void CellCodeEditor::wheelEvent(QWheelEvent *event)
{
    event->ignore();
}

} // namespace KateNotebook
