/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "notebookwidget.h"

#include <KLocalizedString>
#include <KSyntaxHighlighting/SyntaxHighlighter>
#include <KTextEditor/Document>

#include <functional>
#include <utility>

#include <QAbstractItemView>
#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QCompleter>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QIcon>
#include <QImage>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QMouseEvent>
#include <QPixmap>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStringConverter>
#include <QStringListModel>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTextStream>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>
#include <QtMath>

namespace KateNotebook
{

namespace
{

void reloadWrappedNotebook(KTextEditor::Document *doc)
{
    if (!doc || !doc->openingError() || doc->isModified() || doc->isReadWrite() || !doc->url().isLocalFile()) {
        return;
    }

    const QFileInfo info(doc->url().toLocalFile());
    if (!info.isFile() || !info.isWritable()) {
        return;
    }
    QFile file(info.filePath());
    if (!file.open(QIODevice::ReadOnly)) {
        return;
    }
    const QByteArray data = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        return;
    }
    QStringDecoder decoder(QStringDecoder::Utf8);
    const QString originalText = decoder.decode(data);
    const QJsonDocument original = QJsonDocument::fromJson(data);
    if (decoder.hasError() || !original.isObject()) {
        return;
    }

    qsizetype longest = 0;
    qsizetype lineStart = 0;
    for (qsizetype i = 0; i <= originalText.size(); ++i) {
        if (i == originalText.size() || originalText.at(i) == QLatin1Char('\n')) {
            longest = qMax(longest, i - lineStart);
            lineStart = i + 1;
        }
    }
    int longestLoaded = 0;
    for (int line = 0; line < doc->lines(); ++line) {
        longestLoaded = qMax(longestLoaded, doc->lineLength(line));
    }
    if (longest <= longestLoaded) {
        return;
    }

    // Use Kate's own recovery action; it raises the limit before reloading.
    if (QMetaObject::invokeMethod(doc, "openWithLineLengthLimitOverride", Qt::DirectConnection)
        && !doc->openingError() && doc->isReadWrite()
        && QJsonDocument::fromJson(doc->text().toUtf8()) != original) {
        doc->setReadWrite(false);
    }
}

QString joinJsonStr(const QJsonValue &val, const QString &sep = QString())
{
    if (val.isString()) {
        return val.toString();
    }
    if (!val.isArray()) {
        return {};
    }
    const QJsonArray arr = val.toArray();
    QString out;
    for (int i = 0; i < arr.size(); ++i) {
        if (i > 0 && !sep.isEmpty()) {
            out.append(sep);
        }
        out.append(arr.at(i).toString());
    }
    return out;
}

QJsonArray splitToJsonLines(const QString &source)
{
    QJsonArray arr;
    if (source.isEmpty()) {
        return arr;
    }
    const QStringList lines = source.split(QLatin1Char('\n'));
    for (int i = 0; i < lines.size(); ++i) {
        if (i < lines.size() - 1) {
            arr.append(QString(lines.at(i) + QLatin1Char('\n')));
        } else if (!lines.at(i).isEmpty()) {
            arr.append(lines.at(i));
        }
    }
    return arr;
}

QString ansiToHtml(const QString &raw, const QColor &defaultFg, bool isDark)
{
    QString s = raw;
    s.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    if (s.contains(QLatin1Char('\r'))) {
        const QStringList lines = s.split(QLatin1Char('\n'));
        QStringList out;
        out.reserve(lines.size());
        for (const QString &line : lines) {
            const int lastCr = line.lastIndexOf(QLatin1Char('\r'));
            out.append(lastCr >= 0 ? line.mid(lastCr + 1) : line);
        }
        s = out.join(QLatin1Char('\n'));
    }

    auto colorForIdx = [isDark](int code, bool bright) -> QColor {
        switch (code) {
        case 0: return QColor(isDark ? QStringLiteral("#7F8C98") : QStringLiteral("#444444"));
        case 1: return QColor(isDark ? QStringLiteral("#FF628C") : QStringLiteral("#C92A2A"));
        case 2: return QColor(isDark ? QStringLiteral("#3AD900") : QStringLiteral("#2B8A3E"));
        case 3: return QColor(isDark ? QStringLiteral("#FFC600") : QStringLiteral("#B86E00"));
        case 4: return QColor(isDark ? QStringLiteral("#4DABF7") : QStringLiteral("#1864AB"));
        case 5: return QColor(isDark ? QStringLiteral("#FB94FF") : QStringLiteral("#862E9C"));
        case 6: return QColor(isDark ? QStringLiteral("#80FCFF") : QStringLiteral("#0B7285"));
        case 7: return QColor(isDark ? QStringLiteral("#FFFFFF") : QStringLiteral("#222222"));
        default: Q_UNUSED(bright); return {};
        }
    };

    static const QRegularExpression escRe(QStringLiteral("\x1b\\[([0-9;]*)([A-Za-z])"));
    QString html;
    html.reserve(s.size() * 2);

    QColor curFg = defaultFg;
    bool curBold = false;
    int pos = 0;

    auto appendSpan = [&html, &curFg, &curBold](const QString &chunk) {
        if (chunk.isEmpty()) {
            return;
        }
        QString escaped = chunk.toHtmlEscaped();
        escaped.replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
        // Preserve alignment on runs of spaces while keeping single spaces breakable for wrapping
        escaped.replace(QStringLiteral("  "), QStringLiteral(" &nbsp;"));
        if (escaped.startsWith(QLatin1Char(' '))) {
            escaped.replace(0, 1, QStringLiteral("&nbsp;"));
        }
        escaped.replace(QStringLiteral("<br/> "), QStringLiteral("<br/>&nbsp;"));
        QString style = QStringLiteral("color:%1;").arg(curFg.name(QColor::HexRgb));
        if (curBold) {
            style.append(QStringLiteral("font-weight:bold;"));
        }
        html.append(QStringLiteral("<span style=\"%1\">%2</span>").arg(style, escaped));
    };

    auto it = escRe.globalMatch(s);
    while (it.hasNext()) {
        const auto m = it.next();
        if (m.capturedStart() > pos) {
            appendSpan(s.mid(pos, m.capturedStart() - pos));
        }
        pos = m.capturedEnd();
        if (m.captured(2) != QStringLiteral("m")) {
            continue;
        }
        const QString params = m.captured(1);
        if (params.isEmpty()) {
            curFg = defaultFg;
            curBold = false;
            continue;
        }
        const QStringList parts = params.split(QLatin1Char(';'));
        for (const QString &p : parts) {
            bool ok = false;
            const int code = p.toInt(&ok);
            if (!ok) {
                continue;
            }
            if (code == 0) {
                curFg = defaultFg;
                curBold = false;
            } else if (code == 1) {
                curBold = true;
            } else if (code == 22) {
                curBold = false;
            } else if (code == 39) {
                curFg = defaultFg;
            } else if (code >= 30 && code <= 37) {
                curFg = colorForIdx(code - 30, false);
            } else if (code >= 90 && code <= 97) {
                curFg = colorForIdx(code - 90, true);
            }
        }
    }
    if (pos < s.size()) {
        appendSpan(s.mid(pos));
    }
    return html;
}

QImage decodeImage(const QString &mime, const QJsonValue &val)
{
    const QString text = joinJsonStr(val).trimmed();
    if (text.isEmpty()) {
        return {};
    }
    if (mime == QStringLiteral("image/svg+xml")) {
        QByteArray svgBytes = text.toUtf8();
        if (!svgBytes.trimmed().startsWith('<')) {
            svgBytes = QByteArray::fromBase64(svgBytes);
        }
        return QImage::fromData(svgBytes, "SVG");
    }
    return QImage::fromData(QByteArray::fromBase64(text.toLatin1()));
}

QString sanitizeRichHtml(QString html, const RenderPalette &pal)
{
    static const QRegularExpression scriptRe(
        QStringLiteral("<script\\b[^>]*>.*?</script>"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression styleRe(
        QStringLiteral("<style\\b[^>]*>.*?</style>"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression eventAttrRe(
        QStringLiteral("\\s+on[a-z]+\\s*=\\s*(\"[^\"]*\"|'[^']*'|[^\\s>]+)"),
        QRegularExpression::CaseInsensitiveOption);

    static const QRegularExpression tableBorderRe(
        QStringLiteral("(<table\\b[^>]*?)\\s+border\\s*=\\s*(\"[^\"]*\"|'[^']*'|[^\\s>]+)"),
        QRegularExpression::CaseInsensitiveOption);

    html.remove(scriptRe);
    html.remove(styleRe);
    html.remove(eventAttrRe);
    html.replace(tableBorderRe, QStringLiteral("\\1"));
    return QStringLiteral("<div style=\"color:%1;\">%2</div>").arg(pal.foreground.name(QColor::HexRgb), html);
}

} // namespace

class AutoSizedTextBrowser final : public QTextBrowser
{
public:
    explicit AutoSizedTextBrowser(QWidget *parent = nullptr)
        : QTextBrowser(parent)
    {
        setFrameShape(QFrame::NoFrame);
        setOpenLinks(false);
        setOpenExternalLinks(false);
        setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        viewport()->setAutoFillBackground(false);
        setStyleSheet(QStringLiteral("QTextBrowser { background: transparent; border: none; }"));
        connect(document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged,
                this, &AutoSizedTextBrowser::syncHeight);
        connect(document(), &QTextDocument::contentsChanged, this, [this]() {
            m_cachedIdealWidth = -1.0;
        });
        connect(horizontalScrollBar(), &QScrollBar::rangeChanged, this, [this](int, int maxVal) {
            const bool hasHScroll = (maxVal > 0);
            if (!m_syncingHeight && hasHScroll != m_lastHadHScroll) {
                m_lastHadHScroll = hasHScroll;
                QTimer::singleShot(0, this, &AutoSizedTextBrowser::syncHeight);
            }
        });
    }

    void setAllowHorizontalExpansion(bool allow)
    {
        m_allowHorizontalExpansion = allow;
        m_cachedIdealWidth = -1.0;
    }

    void syncHeight()
    {
        if (m_syncingHeight) {
            return;
        }
        m_syncingHeight = true;
        const int vw = viewport()->width();
        if (vw > 20) {
            if (m_allowHorizontalExpansion) {
                if (m_cachedIdealWidth < 0.0) {
                    const QSignalBlocker docBlocker(document());
                    const QSignalBlocker sbBlocker(horizontalScrollBar());
                    document()->setTextWidth(qMax(vw, 2400));
                    m_cachedIdealWidth = document()->idealWidth();
                }
                const qreal targetW = qMax(static_cast<qreal>(vw), m_cachedIdealWidth);
                if (!qFuzzyCompare(document()->textWidth(), targetW)) {
                    document()->setTextWidth(targetW);
                }
            } else if (!qFuzzyCompare(document()->textWidth(), static_cast<qreal>(vw))) {
                document()->setTextWidth(vw);
            }
        }
        const bool needHScroll = (horizontalScrollBarPolicy() != Qt::ScrollBarAlwaysOff)
            && (horizontalScrollBar()->maximum() > 0 || horizontalScrollBar()->isVisible()
                || (vw > 20 && document()->idealWidth() > vw));
        m_lastHadHScroll = needHScroll;
        const int hScrollH = needHScroll
            ? (qMax(horizontalScrollBar()->height(), horizontalScrollBar()->sizeHint().height()) + 4)
            : 0;
        const int h = qCeil(document()->size().height()) + hScrollH + frameWidth() * 2 + 10;
        if (height() != qMax(24, h)) {
            setFixedHeight(qMax(24, h));
        }
        if (verticalScrollBar()->value() != 0) {
            verticalScrollBar()->setValue(0);
        }
        m_syncingHeight = false;
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QTextBrowser::resizeEvent(event);
        syncHeight();
    }

    void wheelEvent(QWheelEvent *event) override
    {
        event->ignore();
    }

private:
    bool m_allowHorizontalExpansion = false;
    bool m_syncingHeight = false;
    bool m_lastHadHScroll = false;
    qreal m_cachedIdealWidth = -1.0;
};

CellCodeEditor::CellCodeEditor(QWidget *parent)
    : QPlainTextEdit(parent)
{
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setContentsMargins(0, 0, 0, 0);
    setTabStopDistance(fontMetrics().horizontalAdvance(QLatin1Char(' ')) * 4);

    m_completerModel = new QStringListModel(this);
    m_completer = new QCompleter(m_completerModel, this);
    m_completer->setWidget(this);
    m_completer->setCompletionMode(QCompleter::PopupCompletion);
    m_completer->setCaseSensitivity(Qt::CaseInsensitive);
    connect(m_completer, QOverload<const QString &>::of(&QCompleter::activated),
            this, &CellCodeEditor::insertCompletion);

    connect(this, &QPlainTextEdit::textChanged, this, &CellCodeEditor::updateAutoHeight);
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
    m_warningColor = pal.promptOutColor;
    refreshExtraSelections();
    if (!m_completer || !m_completer->popup()) {
        return;
    }
    m_completer->popup()->setStyleSheet(
        QStringLiteral(
            "QListView {"
            "  background-color: %1;"
            "  color: %2;"
            "  border: 1px solid %3;"
            "  selection-background-color: %4;"
            "  selection-color: %5;"
            "  outline: 0;"
            "}")
            .arg(pal.codeBackground.name(QColor::HexRgb),
                 pal.foreground.name(QColor::HexRgb),
                 pal.borderColor.name(QColor::HexRgb),
                 pal.promptInColor.name(QColor::HexRgb),
                 pal.background.name(QColor::HexRgb)));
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

void CellCodeEditor::insertCompletion(const QString &completion)
{
    if (isReadOnly() || !m_completer || m_completer->widget() != this) {
        return;
    }
    QTextCursor tc = textCursor();
    const QString prefix = m_completer->completionPrefix();
    if (!prefix.isEmpty()) {
        tc.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor, prefix.length());
        tc.removeSelectedText();
    }
    tc.insertText(completion);
    setTextCursor(tc);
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
    if (isReadOnly() || !m_autocompleteEnabled || !m_completer || !hasFocus()) {
        return;
    }
    if (expr != expressionUnderCursor()) {
        return;
    }
    if (items.isEmpty()) {
        m_completer->popup()->hide();
        return;
    }
    const QString prefix = trailingWord(expr);
    if (items.size() == 1 && items.first() == prefix) {
        m_completer->popup()->hide();
        return;
    }

    m_completerModel->setStringList(items);
    m_completer->setCompletionPrefix(prefix);
    m_completer->popup()->setCurrentIndex(m_completer->completionModel()->index(0, 0));

    QRect cr = cursorRect();
    cr.setWidth(qMax(220, m_completer->popup()->sizeHintForColumn(0)
                              + m_completer->popup()->verticalScrollBar()->sizeHint().width() + 16));
    m_completer->complete(cr);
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

void CellCodeEditor::refreshExtraSelections()
{
    QList<QTextEdit::ExtraSelection> sels;
    sels.reserve(m_diagnostics.size());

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
    QToolTip::showText(globalPos, text, this);
}

bool CellCodeEditor::event(QEvent *event)
{
    if (event->type() == QEvent::ShortcutOverride && vscodeShortcut(static_cast<QKeyEvent *>(event), false)) {
        event->accept();
        return true;
    }
    if (event->type() == QEvent::ToolTip) {
        auto *he = static_cast<QHelpEvent *>(event);
        const QTextCursor tc = cursorForPosition(he->pos());
        const int line = tc.blockNumber();
        const int col = tc.positionInBlock();

        QStringList diagMsgs;
        for (const LspDiagnostic &d : m_diagnostics) {
            if (d.line == line && col >= qMax(0, d.startCol - 1) && col <= d.endCol + 1) {
                diagMsgs << d.message;
            }
        }
        if (!diagMsgs.isEmpty()) {
            QToolTip::showText(he->globalPos(), diagMsgs.join(QStringLiteral("\n")), this);
            return true;
        }
        if (m_smartPython) {
            Q_EMIT hoverRequested(line, col, he->globalPos());
            return true;
        }
    }
    return QPlainTextEdit::event(event);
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
        // Strip trailing inline comment when checking for ':'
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
    // A selection ending at a line start is extended through that line, so repeating the shortcut grows it.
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

    // Do not auto-close quotes right after identifier/quote (e.g. f" or triple """)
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
        return;
    }

    QPlainTextEdit::keyPressEvent(event);

    if (m_autocompleteEnabled) {
        const QString t = event->text();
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

void CellCodeEditor::resizeEvent(QResizeEvent *event)
{
    QPlainTextEdit::resizeEvent(event);
    updateAutoHeight();
}

void CellCodeEditor::wheelEvent(QWheelEvent *event)
{
    event->ignore();
}

CellCardWidget::CellCardWidget(int index,
                               const QJsonObject &cellObj,
                               const QString &notebookLang,
                               KSyntaxHighlighting::Repository &repo,
                               MarkdownRenderer &mdRenderer,
                               const RenderPalette &pal,
                               const KSyntaxHighlighting::Theme &theme,
                               const QFont &uiFont,
                               const QFont &monoFont,
                               int zoomOffset,
                               QWidget *parent)
    : QFrame(parent)
    , m_index(index)
    , m_cellObj(cellObj)
    , m_repo(repo)
    , m_mdRenderer(mdRenderer)
    , m_pal(pal)
    , m_theme(theme)
    , m_uiFont(uiFont)
    , m_monoFont(monoFont)
    , m_zoomOffset(zoomOffset)
{
    m_cellType = cellObj.value(QStringLiteral("cell_type")).toString(QStringLiteral("code"));
    m_source = joinJsonStr(cellObj.value(QStringLiteral("source")));
    if (m_source.isEmpty() && cellObj.contains(QStringLiteral("input"))) {
        m_source = joinJsonStr(cellObj.value(QStringLiteral("input")));
    }

    const QJsonValue execVal = cellObj.value(QStringLiteral("execution_count"));
    m_executionCount = execVal.isDouble() ? execVal.toInt() : -1;
    m_outputs = cellObj.value(QStringLiteral("outputs")).toArray();

    if (m_executionCount >= 0) {
        bool hasErr = false;
        for (const QJsonValue &ov : m_outputs) {
            if (ov.toObject().value(QStringLiteral("output_type")).toString() == QStringLiteral("error")) {
                hasErr = true;
                break;
            }
        }
        m_runState = hasErr ? RunState::Error : RunState::Success;
    }

    const QString metaLang = cellObj.value(QStringLiteral("metadata")).toObject().value(QStringLiteral("language")).toString();
    m_cellLang = metaLang.isEmpty() ? notebookLang : metaLang;
    if (m_cellLang.isEmpty()) {
        m_cellLang = QStringLiteral("python");
    }

    setObjectName(QStringLiteral("CellCard"));
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);

    auto *outer = new QHBoxLayout(this);
    outer->setContentsMargins(0, 4, 8, 4);
    outer->setSpacing(8);

    m_accentBar = new QFrame(this);
    m_accentBar->setFixedWidth(3);
    outer->addWidget(m_accentBar);

    // Left VS Code gutter
    auto *gutter = new QWidget(this);
    gutter->setFixedWidth(64);
    auto *gutterLayout = new QVBoxLayout(gutter);
    gutterLayout->setContentsMargins(0, 6, 0, 4);
    gutterLayout->setSpacing(4);
    gutterLayout->setAlignment(Qt::AlignTop | Qt::AlignHCenter);

    if (m_cellType == QStringLiteral("code")) {
        m_runBtn = new QPushButton(QStringLiteral("▶"), gutter);
        m_runBtn->setFixedSize(28, 28);
        m_runBtn->setCursor(Qt::PointingHandCursor);
        m_runBtn->setFocusPolicy(Qt::NoFocus);
        m_runBtn->setToolTip(i18n("Run cell (Ctrl+Enter)"));
        connect(m_runBtn, &QPushButton::clicked, this, [this]() {
            Q_EMIT activated(m_index);
            Q_EMIT runRequested(m_index, false);
        });
        gutterLayout->addWidget(m_runBtn, 0, Qt::AlignHCenter);

        m_promptLabel = new QLabel(gutter);
        m_promptLabel->setAlignment(Qt::AlignCenter);
        gutterLayout->addWidget(m_promptLabel, 0, Qt::AlignHCenter);

        m_execBadge = new QLabel(gutter);
        m_execBadge->setAlignment(Qt::AlignCenter);
        gutterLayout->addWidget(m_execBadge, 0, Qt::AlignHCenter);
    } else {
        m_editMdBtn = new QToolButton(gutter);
        m_editMdBtn->setIcon(QIcon::fromTheme(QStringLiteral("document-edit")));
        m_editMdBtn->setAutoRaise(true);
        m_editMdBtn->setFixedSize(26, 26);
        m_editMdBtn->setToolTip(i18n("Edit Markdown (double-click)"));
        connect(m_editMdBtn, &QToolButton::clicked, this, [this]() {
            Q_EMIT activated(m_index);
            if (m_markdownEditing) {
                exitMarkdownEditMode();
            } else {
                enterMarkdownEditMode();
            }
        });
        gutterLayout->addWidget(m_editMdBtn, 0, Qt::AlignHCenter);
    }
    gutterLayout->addStretch(1);
    outer->addWidget(gutter);

    // Right main cell body
    auto *body = new QWidget(this);
    body->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    auto *bodyLayout = new QVBoxLayout(body);
    bodyLayout->setContentsMargins(0, 2, 0, 2);
    bodyLayout->setSpacing(4);

    // Compact top action strip (VS Code style)
    m_actionsBar = new QWidget(body);
    auto *actLayout = new QHBoxLayout(m_actionsBar);
    actLayout->setContentsMargins(2, 0, 2, 0);
    actLayout->setSpacing(2);

    m_langLabel = new QLabel(m_cellType == QStringLiteral("code") ? m_cellLang : m_cellType, m_actionsBar);
    actLayout->addWidget(m_langLabel);
    actLayout->addStretch(1);

    auto makeMiniBtn = [this](const QString &iconName, const QString &fallbackText, const QString &tip) {
        auto *b = new QToolButton(m_actionsBar);
        const QIcon ic = QIcon::fromTheme(iconName);
        if (!ic.isNull()) {
            b->setIcon(ic);
        } else {
            b->setText(fallbackText);
        }
        b->setIconSize(QSize(13, 13));
        b->setFixedSize(22, 20);
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setToolTip(tip);
        return b;
    };

    auto *upBtn = makeMiniBtn(QStringLiteral("go-up"), QStringLiteral("↑"), i18n("Move cell up"));
    auto *downBtn = makeMiniBtn(QStringLiteral("go-down"), QStringLiteral("↓"), i18n("Move cell down"));
    QToolButton *formatBtn = nullptr;
    if (m_cellType == QStringLiteral("code")) {
        formatBtn = makeMiniBtn(QStringLiteral("format-text-code"), QStringLiteral("Fmt"), i18n("Format Python cell (Ctrl+Shift+F)"));
        if (formatBtn->icon().isNull()) {
            formatBtn->setText(QStringLiteral("Fmt"));
        }
        formatBtn->setFixedWidth(28);
        connect(formatBtn, &QToolButton::clicked, this, [this]() { Q_EMIT formatRequested(m_index); });
    }
    auto *addCodeBtn = makeMiniBtn(QStringLiteral("list-add"), QStringLiteral("+"), i18n("Add code cell below"));
    auto *addMdBtn = new QToolButton(m_actionsBar);
    addMdBtn->setText(QStringLiteral("+MD"));
    addMdBtn->setAutoRaise(true);
    addMdBtn->setFocusPolicy(Qt::NoFocus);
    addMdBtn->setFixedHeight(20);
    addMdBtn->setToolTip(i18n("Add Markdown cell below"));
    auto *delBtn = makeMiniBtn(QStringLiteral("edit-delete"), QStringLiteral("×"), i18n("Delete cell"));

    connect(upBtn, &QToolButton::clicked, this, [this]() { Q_EMIT moveRequested(m_index, -1); });
    connect(downBtn, &QToolButton::clicked, this, [this]() { Q_EMIT moveRequested(m_index, 1); });
    connect(addCodeBtn, &QToolButton::clicked, this, [this]() { Q_EMIT addBelowRequested(m_index, QStringLiteral("code")); });
    connect(addMdBtn, &QToolButton::clicked, this, [this]() { Q_EMIT addBelowRequested(m_index, QStringLiteral("markdown")); });
    connect(delBtn, &QToolButton::clicked, this, [this]() { Q_EMIT deleteRequested(m_index); });

    if (formatBtn) {
        actLayout->addWidget(formatBtn);
    }
    actLayout->addWidget(upBtn);
    actLayout->addWidget(downBtn);
    actLayout->addWidget(addCodeBtn);
    actLayout->addWidget(addMdBtn);
    actLayout->addWidget(delBtn);

    bodyLayout->addWidget(m_actionsBar);

    if (m_cellType == QStringLiteral("code") || m_cellType == QStringLiteral("raw")) {
        m_editor = new CellCodeEditor(body);
        m_highlighter = new KSyntaxHighlighting::SyntaxHighlighter(m_editor->document());
        if (m_theme.isValid()) {
            m_highlighter->setTheme(m_theme);
        }
        const auto definition = m_cellType == QStringLiteral("code")
            ? MarkdownRenderer::resolveDefinition(m_repo, m_cellLang)
            : KSyntaxHighlighting::Definition();
        m_highlighter->setDefinition(definition);
        if (m_cellType == QStringLiteral("code")) {
            auto markers = definition.multiLineCommentMarker();
            if (definition.name().compare(QStringLiteral("Python"), Qt::CaseInsensitive) == 0) {
                markers = {QStringLiteral("\"\"\""), QStringLiteral("\"\"\"")};
            }
            m_editor->setCommentMarkers(definition.singleLineCommentMarker(), markers.first, markers.second);
        }
        m_editor->setPlainText(m_source);

        connect(m_editor, &CellCodeEditor::focusEntered, this, [this]() { Q_EMIT activated(m_index); });
        connect(m_editor, &CellCodeEditor::runRequested, this, [this](bool advance) {
            Q_EMIT runRequested(m_index, advance);
        });
        connect(m_editor, &CellCodeEditor::completionRequested, this, [this](const QString &expr, int line, int col) {
            Q_EMIT completionRequested(m_index, expr, line, col);
        });
        connect(m_editor, &CellCodeEditor::hoverRequested, this, [this](int line, int col, const QPoint &globalPos) {
            Q_EMIT hoverRequested(m_index, line, col, globalPos);
        });
        connect(m_editor, &CellCodeEditor::formatRequested, this, [this]() {
            Q_EMIT formatRequested(m_index);
        });
        m_editor->setAutocompleteEnabled(m_cellType == QStringLiteral("code"));
        m_editor->setSmartPythonEnabled(m_cellType == QStringLiteral("code"));
        connect(m_editor, &QPlainTextEdit::textChanged, this, [this]() {
            m_source = m_editor->toPlainText();
            if (m_cellType == QStringLiteral("code")
                && (m_runState == RunState::Success || m_runState == RunState::Error)) {
                m_runState = RunState::Stale;
                updateActiveStyle();
            }
            Q_EMIT sourceEdited(m_index, m_source);
        });
        bodyLayout->addWidget(m_editor);

        if (m_cellType == QStringLiteral("code")) {
            m_outputContainer = new QWidget(body);
            m_outputLayout = new QVBoxLayout(m_outputContainer);
            m_outputLayout->setContentsMargins(0, 4, 0, 0);
            m_outputLayout->setSpacing(4);
            bodyLayout->addWidget(m_outputContainer);
        }
    } else {
        m_mdPreview = new AutoSizedTextBrowser(body);
        m_mdPreview->installEventFilter(this);
        connect(m_mdPreview, &QTextBrowser::anchorClicked, this, [](const QUrl &url) {
            if (url.isValid() && !url.scheme().isEmpty()) {
                QDesktopServices::openUrl(url);
            }
        });
        bodyLayout->addWidget(m_mdPreview);

        m_editor = new CellCodeEditor(body);
        m_highlighter = new KSyntaxHighlighting::SyntaxHighlighter(m_editor->document());
        if (m_theme.isValid()) {
            m_highlighter->setTheme(m_theme);
        }
        m_highlighter->setDefinition(MarkdownRenderer::resolveDefinition(m_repo, QStringLiteral("Markdown")));
        m_editor->setPlainText(m_source);
        m_editor->hide();

        connect(m_editor, &CellCodeEditor::focusEntered, this, [this]() { Q_EMIT activated(m_index); });
        connect(m_editor, &CellCodeEditor::runRequested, this, [this](bool advance) {
            exitMarkdownEditMode();
            if (advance) {
                Q_EMIT runRequested(m_index, true);
            }
        });
        connect(m_editor, &QPlainTextEdit::textChanged, this, [this]() {
            m_source = m_editor->toPlainText();
            Q_EMIT sourceEdited(m_index, m_source);
        });
        bodyLayout->addWidget(m_editor);
    }

    outer->addWidget(body, 1);

    applyTheme(m_pal, m_theme, m_uiFont, m_monoFont, m_zoomOffset);
    if (m_cellType == QStringLiteral("markdown")) {
        renderMarkdownPreview();
    } else if (m_cellType == QStringLiteral("code")) {
        rebuildOutputs();
    }
}

void CellCardWidget::setIndex(int idx)
{
    m_index = idx;
}

void CellCardWidget::showCompletions(const QString &expr, const QStringList &items)
{
    if (m_editor) {
        m_editor->showCompletions(expr, items);
    }
}

void CellCardWidget::setDiagnostics(const QList<LspDiagnostic> &diagnostics)
{
    if (m_editor) {
        m_editor->setDiagnostics(diagnostics);
    }
}

void CellCardWidget::showHoverTooltip(const QPoint &globalPos, const QString &text)
{
    if (m_editor) {
        m_editor->showHoverTooltip(globalPos, text);
    }
}

void CellCardWidget::applyFormattedSource(const QString &formatted)
{
    if (!m_editor || formatted == m_editor->toPlainText()) {
        return;
    }
    const QTextCursor oldTc = m_editor->textCursor();
    const int oldBlock = oldTc.blockNumber();
    const int oldCol = oldTc.positionInBlock();

    m_editor->setPlainText(formatted);

    const int targetBlock = qBound(0, oldBlock, m_editor->document()->blockCount() - 1);
    const QTextBlock blk = m_editor->document()->findBlockByNumber(targetBlock);
    if (blk.isValid()) {
        QTextCursor newTc(blk);
        newTc.setPosition(blk.position() + qBound(0, oldCol, blk.text().size()));
        m_editor->setTextCursor(newTc);
    }
}

int CellCardWidget::lineCount() const
{
    return m_editor ? qMax(1, m_editor->document()->blockCount()) : 1;
}

QString CellCardWidget::source() const
{
    return m_source;
}

void CellCardWidget::setOutputs(int executionCount, const QJsonArray &outputs, bool hadError, qint64 elapsedMs)
{
    m_executionCount = executionCount;
    m_outputs = outputs;
    m_running = false;
    m_elapsedMs = elapsedMs;
    if (!hadError) {
        for (const QJsonValue &ov : outputs) {
            if (ov.toObject().value(QStringLiteral("output_type")).toString() == QStringLiteral("error")) {
                hadError = true;
                break;
            }
        }
    }
    m_runState = hadError ? RunState::Error : RunState::Success;
    updateActiveStyle();
    rebuildOutputs();
}

void CellCardWidget::setRunning(bool running)
{
    m_running = running;
    if (running) {
        m_runState = RunState::Running;
    } else if (m_runState == RunState::Running) {
        m_runState = (m_executionCount >= 0) ? RunState::Success : RunState::Idle;
    }
    updateActiveStyle();
}

void CellCardWidget::setActive(bool active)
{
    if (m_active == active) {
        return;
    }
    m_active = active;
    if (!active && m_markdownEditing) {
        exitMarkdownEditMode();
    }
    updateActiveStyle();
}

void CellCardWidget::focusEditor()
{
    if (m_cellType == QStringLiteral("markdown") && !m_markdownEditing) {
        enterMarkdownEditMode();
    }
    if (m_editor) {
        m_editor->setFocus();
    }
}

void CellCardWidget::enterMarkdownEditMode()
{
    if (m_cellType != QStringLiteral("markdown") || !m_editor || !m_mdPreview) {
        return;
    }
    m_markdownEditing = true;
    m_mdPreview->hide();
    m_editor->show();
    m_editor->updateAutoHeight();
    m_editor->setFocus();
    if (m_editMdBtn) {
        m_editMdBtn->setIcon(QIcon::fromTheme(QStringLiteral("dialog-ok-apply"), QIcon::fromTheme(QStringLiteral("view-preview"))));
        m_editMdBtn->setToolTip(i18n("Render Markdown (Ctrl+Enter)"));
    }
}

void CellCardWidget::exitMarkdownEditMode()
{
    if (m_cellType != QStringLiteral("markdown") || !m_editor || !m_mdPreview) {
        return;
    }
    m_markdownEditing = false;
    m_editor->hide();
    renderMarkdownPreview();
    m_mdPreview->show();
    if (m_editMdBtn) {
        m_editMdBtn->setIcon(QIcon::fromTheme(QStringLiteral("document-edit")));
        m_editMdBtn->setToolTip(i18n("Edit Markdown (double-click)"));
    }
}

void CellCardWidget::mousePressEvent(QMouseEvent *event)
{
    Q_EMIT activated(m_index);
    QFrame::mousePressEvent(event);
}

bool CellCardWidget::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_mdPreview) {
        if (event->type() == QEvent::MouseButtonDblClick) {
            Q_EMIT activated(m_index);
            enterMarkdownEditMode();
            return true;
        }
        if (event->type() == QEvent::MouseButtonPress) {
            Q_EMIT activated(m_index);
        }
    }
    return QFrame::eventFilter(watched, event);
}

void CellCardWidget::applyTheme(const RenderPalette &pal,
                                const KSyntaxHighlighting::Theme &theme,
                                const QFont &uiFont,
                                const QFont &monoFont,
                                int zoomOffset)
{
    m_pal = pal;
    m_theme = theme;
    m_uiFont = uiFont;
    m_monoFont = monoFont;
    m_zoomOffset = zoomOffset;

    QFont scaledMono = monoFont;
    if (scaledMono.pointSizeF() > 0) {
        scaledMono.setPointSizeF(qMax(7.0, scaledMono.pointSizeF() + zoomOffset));
    }
    scaledMono.setFixedPitch(true);

    if (m_highlighter) {
        if (m_theme.isValid()) {
            m_highlighter->setTheme(m_theme);
        }
        if (m_cellType == QStringLiteral("code")) {
            m_highlighter->setDefinition(MarkdownRenderer::resolveDefinition(m_repo, m_cellLang));
        } else if (m_cellType == QStringLiteral("markdown")) {
            m_highlighter->setDefinition(MarkdownRenderer::resolveDefinition(m_repo, QStringLiteral("Markdown")));
        }
        m_highlighter->rehighlight();
    }

    if (m_editor) {
        m_editor->setFont(scaledMono);
        m_editor->setTabStopDistance(m_editor->fontMetrics().horizontalAdvance(QLatin1Char(' ')) * 4);
        QColor edBg = m_pal.isDark ? m_pal.background.darker(122) : m_pal.codeBackground;
        m_editor->setStyleSheet(
            QStringLiteral(
                "QPlainTextEdit {"
                "  background-color: %1;"
                "  color: %2;"
                "  border: 1px solid %3;"
                "  border-radius: 6px;"
                "  padding: 6px 8px;"
                "}"
                "QPlainTextEdit:focus {"
                "  border: 1px solid %4;"
                "}")
                .arg(edBg.name(QColor::HexRgb),
                     m_pal.foreground.name(QColor::HexRgb),
                     m_pal.borderColor.name(QColor::HexRgb),
                     m_pal.promptInColor.name(QColor::HexRgb)));
        m_editor->setCompleterPalette(m_pal);
        m_editor->updateAutoHeight();
    }

    if (m_langLabel) {
        m_langLabel->setStyleSheet(QStringLiteral("color: %1; font-size: 11px;").arg(m_pal.quoteText.name(QColor::HexRgb)));
    }
    if (m_actionsBar) {
        m_actionsBar->setStyleSheet(
            QStringLiteral("QToolButton { color: %1; font-size: 10px; border-radius: 4px; }"
                           "QToolButton:hover { background-color: %2; }")
                .arg(m_pal.quoteText.name(QColor::HexRgb),
                     m_pal.tableHeaderBackground.name(QColor::HexRgb)));
    }

    updateActiveStyle();
    if (m_cellType == QStringLiteral("markdown") && !m_markdownEditing) {
        renderMarkdownPreview();
    } else if (m_cellType == QStringLiteral("code")) {
        rebuildOutputs();
    }
}

void CellCardWidget::updateActiveStyle()
{
    const QColor cardBg = m_active
        ? (m_pal.isDark ? m_pal.background.lighter(108) : m_pal.background.darker(102))
        : Qt::transparent;
    const QColor accent = m_running
        ? m_pal.promptOutColor
        : (m_active ? m_pal.promptInColor : Qt::transparent);

    setStyleSheet(
        QStringLiteral("QFrame#CellCard { background-color: %1; border-radius: 6px; }")
            .arg(cardBg == Qt::transparent ? QStringLiteral("transparent") : cardBg.name(QColor::HexRgb)));

    if (m_accentBar) {
        m_accentBar->setStyleSheet(
            QStringLiteral("background-color: %1; border-radius: 2px;")
                .arg(accent == Qt::transparent ? QStringLiteral("transparent") : accent.name(QColor::HexRgb)));
    }

    const QColor okGreen(m_pal.isDark ? QStringLiteral("#3AD900") : QStringLiteral("#2B8A3E"));
    const QColor staleAmber(m_pal.isDark ? QStringLiteral("#FFC600") : QStringLiteral("#B86E00"));

    if (m_runBtn) {
        QString btnIcon = QStringLiteral("▶");
        QColor btnColor = m_pal.promptInColor;
        QColor btnBorder = m_pal.borderColor;
        QString btnTip = i18n("Run cell (Ctrl+Enter)");

        switch (m_runState) {
        case RunState::Running:
            btnIcon = QStringLiteral("●");
            btnColor = m_pal.promptOutColor;
            btnBorder = m_pal.promptOutColor;
            btnTip = i18n("Running...");
            break;
        case RunState::Success:
            btnColor = okGreen;
            btnBorder = okGreen;
            btnTip = i18n("Executed successfully — click to re-run (Ctrl+Enter)");
            break;
        case RunState::Error:
            btnColor = m_pal.errorForeground;
            btnBorder = m_pal.errorForeground;
            btnTip = i18n("Failed with error — click to re-run (Ctrl+Enter)");
            break;
        case RunState::Stale:
            btnColor = staleAmber;
            btnBorder = staleAmber;
            btnTip = i18n("Modified since last run — click to re-run (Ctrl+Enter)");
            break;
        case RunState::Idle:
            break;
        }

        m_runBtn->setText(btnIcon);
        m_runBtn->setToolTip(btnTip);
        m_runBtn->setStyleSheet(
            QStringLiteral(
                "QPushButton {"
                "  background-color: %1;"
                "  color: %2;"
                "  border: 1.5px solid %3;"
                "  border-radius: 14px;"
                "  font-size: 11px;"
                "  font-weight: bold;"
                "}"
                "QPushButton:hover {"
                "  background-color: %4;"
                "  border-color: %2;"
                "}")
                .arg(m_pal.codeBackground.name(QColor::HexRgb),
                     btnColor.name(QColor::HexRgb),
                     btnBorder.name(QColor::HexRgb),
                     m_pal.tableHeaderBackground.name(QColor::HexRgb)));
    }

    if (m_promptLabel) {
        const QString txt = m_running
            ? QStringLiteral("[*]")
            : (m_executionCount >= 0 ? QStringLiteral("[%1]").arg(m_executionCount) : QStringLiteral("[ ]"));
        m_promptLabel->setText(txt);
        m_promptLabel->setStyleSheet(
            QStringLiteral("color: %1; font-family: monospace; font-size: 11px;")
                .arg((m_running ? m_pal.promptOutColor : m_pal.quoteText).name(QColor::HexRgb)));
    }

    if (m_execBadge) {
        auto formatDuration = [](qint64 ms) -> QString {
            if (ms < 0) {
                return {};
            }
            if (ms < 1000) {
                return QStringLiteral(" %1ms").arg(ms);
            }
            return QStringLiteral(" %1s").arg(QString::number(ms / 1000.0, 'f', 1));
        };

        switch (m_runState) {
        case RunState::Idle:
            m_execBadge->clear();
            m_execBadge->hide();
            break;
        case RunState::Running:
            m_execBadge->setText(QStringLiteral("···"));
            m_execBadge->setStyleSheet(QStringLiteral("color: %1; font-size: 10px; font-weight: bold;").arg(m_pal.promptOutColor.name(QColor::HexRgb)));
            m_execBadge->show();
            break;
        case RunState::Success:
            m_execBadge->setText(QStringLiteral("✓") + formatDuration(m_elapsedMs));
            m_execBadge->setStyleSheet(QStringLiteral("color: %1; font-size: 10px; font-weight: bold;").arg(okGreen.name(QColor::HexRgb)));
            m_execBadge->show();
            break;
        case RunState::Error:
            m_execBadge->setText(QStringLiteral("✗") + formatDuration(m_elapsedMs));
            m_execBadge->setStyleSheet(QStringLiteral("color: %1; font-size: 10px; font-weight: bold;").arg(m_pal.errorForeground.name(QColor::HexRgb)));
            m_execBadge->show();
            break;
        case RunState::Stale:
            m_execBadge->setText(QStringLiteral("• mod"));
            m_execBadge->setStyleSheet(QStringLiteral("color: %1; font-size: 10px;").arg(staleAmber.name(QColor::HexRgb)));
            m_execBadge->show();
            break;
        }
    }
}

void CellCardWidget::renderMarkdownPreview()
{
    if (!m_mdPreview) {
        return;
    }
    RenderOptions opts;
    opts.theme = m_theme;
    opts.fallbackPalette = QApplication::palette();
    opts.uiFont = m_uiFont;
    opts.monoFont = m_monoFont;
    opts.zoomOffset = m_zoomOffset;

    const QJsonObject attachments = m_cellObj.value(QStringLiteral("attachments")).toObject();
    for (auto it = attachments.begin(); it != attachments.end(); ++it) {
        const QJsonObject mimeObj = it.value().toObject();
        for (auto mit = mimeObj.begin(); mit != mimeObj.end(); ++mit) {
            if (!mit.key().startsWith(QStringLiteral("image/"))) {
                continue;
            }
            const QImage img = decodeImage(mit.key(), mit.value());
            if (!img.isNull()) {
                m_mdPreview->document()->addResource(
                    QTextDocument::ImageResource,
                    QUrl(QStringLiteral("attachment:") + it.key()),
                    img);
                break;
            }
        }
    }

    const QString mdText = m_source.trimmed().isEmpty()
        ? QStringLiteral("*Empty Markdown cell (double-click to edit)*")
        : m_source;
    m_mdRenderer.renderInto(m_mdPreview->document(), mdText, opts);
    m_mdPreview->document()->setDocumentMargin(6.0);
    m_mdPreview->syncHeight();
}

void CellCardWidget::rebuildOutputs()
{
    if (!m_outputContainer || !m_outputLayout) {
        return;
    }

    while (QLayoutItem *item = m_outputLayout->takeAt(0)) {
        if (QWidget *w = item->widget()) {
            w->deleteLater();
        }
        delete item;
    }

    if (m_outputs.isEmpty()) {
        m_outputContainer->hide();
        return;
    }
    m_outputContainer->show();

    QFont outMono = m_monoFont;
    if (outMono.pointSizeF() > 0) {
        outMono.setPointSizeF(qMax(7.0, outMono.pointSizeF() + m_zoomOffset - 1.0));
    }
    outMono.setFixedPitch(true);

    auto makeOutputBox = [this](const QColor &accentColor, const QColor &bgColor) {
        auto *box = new QFrame(m_outputContainer);
        box->setObjectName(QStringLiteral("OutputBox"));
        box->setFrameShape(QFrame::NoFrame);
        box->setStyleSheet(
            QStringLiteral("QFrame#OutputBox { background-color: %1; border: none; border-left: 3px solid %2; border-radius: 0px; }")
                .arg(bgColor == Qt::transparent ? QStringLiteral("transparent") : bgColor.name(QColor::HexRgb),
                     accentColor.name(QColor::HexRgb)));
        auto *l = new QVBoxLayout(box);
        l->setContentsMargins(10, 6, 8, 6);
        l->setSpacing(4);
        return box;
    };

    auto makeOutputTextBrowser = [&outMono](QWidget *parent, const QString &html) {
        auto *tb = new AutoSizedTextBrowser(parent);
        tb->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        tb->document()->setDefaultFont(outMono);
        tb->document()->setDocumentMargin(2.0);
        tb->setHtml(html);
        tb->syncHeight();
        QObject::connect(tb, &QTextBrowser::anchorClicked, tb, [](const QUrl &url) {
            if (url.isValid() && !url.scheme().isEmpty()) {
                QDesktopServices::openUrl(url);
            }
        });
        return tb;
    };

    for (const QJsonValue &ov : m_outputs) {
        const QJsonObject outObj = ov.toObject();
        const QString outType = outObj.value(QStringLiteral("output_type")).toString();

        if (outType == QStringLiteral("stream")) {
            const bool isErr = (outObj.value(QStringLiteral("name")).toString() == QStringLiteral("stderr"));
            const QString raw = joinJsonStr(outObj.value(QStringLiteral("text")));
            auto *box = makeOutputBox(isErr ? m_pal.errorForeground : m_pal.borderColor,
                                      isErr ? m_pal.stderrBackground : Qt::transparent);
            box->layout()->addWidget(
                makeOutputTextBrowser(box, ansiToHtml(raw, isErr ? m_pal.stderrForeground : m_pal.foreground, m_pal.isDark)));
            m_outputLayout->addWidget(box);
        } else if (outType == QStringLiteral("error")) {
            const QString ename = outObj.value(QStringLiteral("ename")).toString();
            const QString evalue = outObj.value(QStringLiteral("evalue")).toString();
            const QString tb = joinJsonStr(outObj.value(QStringLiteral("traceback")), QStringLiteral("\n"));
            QString full = QStringLiteral("%1: %2").arg(ename, evalue);
            if (!tb.isEmpty()) {
                full.append(QLatin1Char('\n') + tb);
            }
            auto *box = makeOutputBox(m_pal.errorForeground, m_pal.errorBackground);
            box->layout()->addWidget(
                makeOutputTextBrowser(box, ansiToHtml(full, m_pal.errorForeground, m_pal.isDark)));
            m_outputLayout->addWidget(box);
        } else if (outType == QStringLiteral("execute_result") || outType == QStringLiteral("display_data")) {
            const QJsonObject data = outObj.value(QStringLiteral("data")).toObject();
            auto *box = makeOutputBox(m_pal.promptOutColor, Qt::transparent);

            bool rendered = false;
            static const QStringList imgMimes = {
                QStringLiteral("image/png"),
                QStringLiteral("image/jpeg"),
                QStringLiteral("image/webp"),
                QStringLiteral("image/gif"),
                QStringLiteral("image/svg+xml"),
            };
            for (const QString &mime : imgMimes) {
                if (!data.contains(mime)) {
                    continue;
                }
                const QImage img = decodeImage(mime, data.value(mime));
                if (!img.isNull()) {
                    auto *imgLabel = new QLabel(box);
                    QPixmap pm = QPixmap::fromImage(img);
                    if (pm.width() > 760) {
                        pm = pm.scaledToWidth(760, Qt::SmoothTransformation);
                    }
                    imgLabel->setPixmap(pm);
                    box->layout()->addWidget(imgLabel);
                    rendered = true;
                    break;
                }
            }

            if (!rendered && data.contains(QStringLiteral("text/html"))) {
                const QString html = joinJsonStr(data.value(QStringLiteral("text/html")));
                if (!html.trimmed().isEmpty()) {
                    auto *tb = new AutoSizedTextBrowser(box);
                    tb->document()->setDefaultFont(m_uiFont);
                    tb->setHtml(sanitizeRichHtml(html, m_pal));
                    MarkdownRenderer::styleTablesRecursive(tb->document(), m_pal);
                    tb->setAllowHorizontalExpansion(true);
                    tb->syncHeight();
                    box->layout()->addWidget(tb);
                    rendered = true;
                }
            }

            if (!rendered && data.contains(QStringLiteral("text/markdown"))) {
                const QString md = joinJsonStr(data.value(QStringLiteral("text/markdown")));
                auto *tb = new AutoSizedTextBrowser(box);
                RenderOptions ro;
                ro.theme = m_theme;
                ro.fallbackPalette = QApplication::palette();
                ro.uiFont = m_uiFont;
                ro.monoFont = m_monoFont;
                ro.zoomOffset = m_zoomOffset;
                m_mdRenderer.renderInto(tb->document(), md, ro);
                tb->syncHeight();
                box->layout()->addWidget(tb);
                rendered = true;
            }

            if (!rendered && data.contains(QStringLiteral("text/plain"))) {
                const QString plain = joinJsonStr(data.value(QStringLiteral("text/plain")));
                box->layout()->addWidget(
                    makeOutputTextBrowser(box, ansiToHtml(plain, m_pal.foreground, m_pal.isDark)));
                rendered = true;
            }

            if (rendered) {
                m_outputLayout->addWidget(box);
            } else {
                box->deleteLater();
            }
        }
    }
}

NotebookWidget::NotebookWidget(KTextEditor::Document *doc,
                               KSyntaxHighlighting::Repository &repo,
                               QWidget *parent)
    : QWidget(parent)
    , m_doc(doc)
    , m_repo(repo)
    , m_mdRenderer(repo)
    , m_notebookRenderer(repo)
    , m_kernel(new NotebookKernel(this))
    , m_lsp(new NotebookLspClient(this))
{
    reloadWrappedNotebook(m_doc);
    m_monoFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    m_theme = m_repo.defaultTheme(KSyntaxHighlighting::Repository::DarkTheme);
    m_pal = MarkdownRenderer::buildPalette(m_theme, QApplication::palette());

    setWindowIcon(QIcon::fromTheme(QStringLiteral("application-x-ipynb+json"),
                                   QIcon::fromTheme(QStringLiteral("text-x-python"))));

    auto *mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    buildToolbar();
    mainLayout->addWidget(m_toolbar);

    m_errorBanner = new QLabel(this);
    m_errorBanner->setWordWrap(true);
    m_errorBanner->setContentsMargins(14, 8, 14, 8);
    m_errorBanner->hide();
    mainLayout->addWidget(m_errorBanner);

    m_scrollArea = new QScrollArea(this);
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setFrameShape(QFrame::NoFrame);

    m_cellsHost = new QWidget(m_scrollArea);
    auto *hostLayout = new QVBoxLayout(m_cellsHost);
    hostLayout->setContentsMargins(20, 14, 24, 32);
    hostLayout->setSpacing(6);

    m_cellsLayout = new QVBoxLayout();
    m_cellsLayout->setContentsMargins(0, 0, 0, 0);
    m_cellsLayout->setSpacing(8);
    hostLayout->addLayout(m_cellsLayout);
    hostLayout->addStretch(1);

    m_scrollArea->setWidget(m_cellsHost);
    mainLayout->addWidget(m_scrollArea, 1);

    m_docSyncTimer.setSingleShot(true);
    m_docSyncTimer.setInterval(120);
    connect(&m_docSyncTimer, &QTimer::timeout, this, &NotebookWidget::syncDocumentFromCells);

    m_lspSyncTimer.setSingleShot(true);
    m_lspSyncTimer.setInterval(250);
    connect(&m_lspSyncTimer, &QTimer::timeout, this, &NotebookWidget::syncLspDocument);

    qApp->installEventFilter(this);

    connect(m_kernel, &NotebookKernel::kernelStateChanged, this, &NotebookWidget::onKernelStateChanged);
    connect(m_kernel, &NotebookKernel::cellStarted, this, &NotebookWidget::onCellStarted);
    connect(m_kernel, &NotebookKernel::cellFinished, this, &NotebookWidget::onCellFinished);
    connect(m_kernel, &NotebookKernel::formatReady, this, [this](int cellIdx, const QString &formatted) {
        if (canModifyNotebook() && cellIdx >= 0 && cellIdx < m_cellCards.size()) {
            m_cellCards.at(cellIdx)->applyFormattedSource(formatted);
        }
    });
    connect(m_kernel, &NotebookKernel::completionsReady, this, [this](int cellIdx, const QString &expr, const QStringList &items) {
        if (cellIdx < 0 || cellIdx >= m_cellCards.size()) {
            return;
        }
        auto pending = m_pendingCompMerge.value(cellIdx);
        if (pending.first == expr && !pending.second.isEmpty()) {
            QStringList merged = pending.second;
            for (const QString &it : items) {
                if (!merged.contains(it)) {
                    merged.append(it);
                }
            }
            m_pendingCompMerge[cellIdx] = {expr, merged};
            m_cellCards.at(cellIdx)->showCompletions(expr, merged);
        } else {
            m_pendingCompMerge[cellIdx] = {expr, items};
            m_cellCards.at(cellIdx)->showCompletions(expr, items);
        }
    });
    connect(m_kernel, &NotebookKernel::kernelError, this, [this](const QString &err) {
        m_kernelInfo = err;
        updateStatusLabel();
    });

    connect(m_lsp, &NotebookLspClient::serverStateChanged, this, [this](bool running, const QString &name) {
        m_lspName = running ? name : QString();
        updateStatusLabel();
        if (running) {
            syncLspDocument();
        }
    });
    connect(m_lsp, &NotebookLspClient::diagnosticsReceived, this, &NotebookWidget::onLspDiagnostics);
    connect(m_lsp, &NotebookLspClient::completionReceived, this, [this](int cellIdx, const QString &expr, const QStringList &items) {
        if (cellIdx < 0 || cellIdx >= m_cellCards.size()) {
            return;
        }
        auto pending = m_pendingCompMerge.value(cellIdx);
        QStringList merged = items;
        if (pending.first == expr) {
            for (const QString &it : pending.second) {
                if (!merged.contains(it)) {
                    merged.append(it);
                }
            }
        }
        m_pendingCompMerge[cellIdx] = {expr, merged};
        m_cellCards.at(cellIdx)->showCompletions(expr, merged);
    });
    connect(m_lsp, &NotebookLspClient::hoverReceived, this, [this](int cellIdx, const QPoint &globalPos, const QString &text) {
        if (cellIdx >= 0 && cellIdx < m_cellCards.size()) {
            m_cellCards.at(cellIdx)->showHoverTooltip(globalPos, text);
        }
    });

    if (m_doc) {
        QString workDir;
        QString docUri;
        QString pyExe = m_kernel->pythonExecutable();
        if (m_doc->url().isLocalFile()) {
            const QFileInfo fi(m_doc->url().toLocalFile());
            workDir = fi.absolutePath();
            pyExe = NotebookKernel::detectPython(workDir);
            m_kernel->setWorkingDirectory(workDir);
            m_kernel->setPythonExecutable(pyExe);
            docUri = QUrl::fromLocalFile(workDir + QStringLiteral("/._kate_") + fi.completeBaseName() + QStringLiteral(".py")).toString();
        } else {
            workDir = QDir::tempPath();
            docUri = QUrl::fromLocalFile(workDir + QStringLiteral("/._kate_notebook_%1.py").arg(reinterpret_cast<quintptr>(this))).toString();
        }
        m_lsp->configure(workDir, docUri, pyExe);
        connect(m_doc, &KTextEditor::Document::textChanged, this, [this]() {
            if (!m_updatingDoc) {
                reloadFromDocument(false);
            }
        });
        connect(m_doc, &KTextEditor::Document::aboutToSave, this, [this]() {
            syncDocumentFromCells();
        });
        connect(m_doc, &KTextEditor::Document::documentNameChanged, this, &NotebookWidget::updateStatusLabel);
        connect(m_doc, &KTextEditor::Document::modifiedChanged, this, &NotebookWidget::updateStatusLabel);
        connect(m_doc, &KTextEditor::Document::readWriteChanged, this, [this]() {
            for (CellCardWidget *card : m_cellCards) {
                if (auto *editor = card->findChild<CellCodeEditor *>()) {
                    editor->setReadOnly(!m_doc->isReadWrite());
                }
            }
            if (!m_doc->isReadWrite() && m_validJson) {
                m_errorBanner->setText(i18n("This notebook is read-only. Switch to { } JSON to see Kate's warning, or check the file permissions."));
                m_errorBanner->show();
            }
        });
    }

    updateThemeStyles();
    reloadFromDocument(true);
    m_kernel->warmUp();
}

NotebookWidget::~NotebookWidget()
{
    if (qApp) {
        qApp->removeEventFilter(this);
    }
    syncDocumentFromCells();
    if (m_lsp) {
        m_lsp->shutdown();
    }
    if (m_kernel) {
        m_kernel->shutdown();
    }
}

void NotebookWidget::buildToolbar()
{
    m_toolbar = new QWidget(this);
    m_toolbar->setFixedHeight(38);
    auto *tb = new QHBoxLayout(m_toolbar);
    tb->setContentsMargins(12, 4, 12, 4);
    tb->setSpacing(6);

    auto makeBtn = [this](const QString &iconName, const QString &text, const QString &tip) {
        auto *b = new QPushButton(QIcon::fromTheme(iconName), text, m_toolbar);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        b->setToolTip(tip);
        return b;
    };

    auto *addCodeBtn = makeBtn(QStringLiteral("list-add"), i18n("+ Code"), i18n("Add Python code cell"));
    auto *addMdBtn = makeBtn(QStringLiteral("list-add"), i18n("+ Markdown"), i18n("Add Markdown cell"));
    m_runAllBtn = makeBtn(QStringLiteral("media-playback-start"), i18n("Run All"), i18n("Run all code cells"));
    m_interruptBtn = makeBtn(QStringLiteral("media-playback-stop"), i18n("Stop"), i18n("Interrupt running execution"));
    m_interruptBtn->setEnabled(false);
    auto *restartBtn = makeBtn(QStringLiteral("system-reboot"), i18n("Restart"), i18n("Restart kernel"));
    auto *formatAllBtn = makeBtn(QStringLiteral("format-text-code"), i18n("Format"), i18n("Format all Python code cells (Ctrl+Shift+F in cell)"));
    auto *clearBtn = makeBtn(QStringLiteral("edit-clear"), i18n("Clear Outputs"), i18n("Clear all cell outputs"));
    m_pythonBtn = makeBtn(QStringLiteral("applications-development"), i18n("Python"), i18n("Select Python / virtualenv"));

    auto *zoomOutBtn = makeBtn(QStringLiteral("zoom-out"), QString(), i18n("Zoom out"));
    auto *zoomInBtn = makeBtn(QStringLiteral("zoom-in"), QString(), i18n("Zoom in"));
    auto *exportBtn = makeBtn(QStringLiteral("document-export"), i18n("HTML"), i18n("Export Notebook to HTML"));
    auto *jsonBtn = makeBtn(QStringLiteral("code-context"), i18n("{ } JSON"), i18n("View raw .ipynb JSON in Kate"));

    m_statusLabel = new QLabel(m_toolbar);

    connect(addCodeBtn, &QPushButton::clicked, this, [this]() { onAddCell(m_activeCellIndex, QStringLiteral("code")); });
    connect(addMdBtn, &QPushButton::clicked, this, [this]() { onAddCell(m_activeCellIndex, QStringLiteral("markdown")); });
    connect(m_runAllBtn, &QPushButton::clicked, this, &NotebookWidget::onRunAll);
    connect(m_interruptBtn, &QPushButton::clicked, m_kernel, &NotebookKernel::interrupt);
    connect(restartBtn, &QPushButton::clicked, this, [this]() {
        m_kernel->restart();
        for (auto *c : m_cellCards) {
            c->setRunning(false);
        }
    });
    connect(formatAllBtn, &QPushButton::clicked, this, &NotebookWidget::onFormatAll);
    connect(clearBtn, &QPushButton::clicked, this, &NotebookWidget::onClearOutputs);
    connect(m_pythonBtn, &QPushButton::clicked, this, &NotebookWidget::onSelectPython);
    connect(zoomOutBtn, &QPushButton::clicked, this, [this]() {
        m_zoomOffset = qMax(-5, m_zoomOffset - 1);
        updateThemeStyles();
    });
    connect(zoomInBtn, &QPushButton::clicked, this, [this]() {
        m_zoomOffset = qMin(10, m_zoomOffset + 1);
        updateThemeStyles();
    });
    connect(exportBtn, &QPushButton::clicked, this, &NotebookWidget::onExportHtml);
    connect(jsonBtn, &QPushButton::clicked, this, [this]() {
        bool unchangedReadOnly = false;
        if (m_doc && !m_doc->isReadWrite() && !m_doc->isModified()) {
            const QJsonArray cells = m_rootObj.value(QStringLiteral("cells")).toArray();
            unchangedReadOnly = cells.size() == m_cellCards.size()
                && QJsonDocument::fromJson(m_doc->text().toUtf8()).object() == m_rootObj;
            for (int i = 0; unchangedReadOnly && i < cells.size(); ++i) {
                unchangedReadOnly = joinJsonStr(cells.at(i).toObject().value(QStringLiteral("source"))) == m_cellCards.at(i)->source();
            }
        }
        if (!m_validJson || unchangedReadOnly || syncDocumentFromCells()) {
            Q_EMIT viewJsonRequested();
        }
    });

    tb->addWidget(addCodeBtn);
    tb->addWidget(addMdBtn);
    tb->addWidget(m_runAllBtn);
    tb->addWidget(m_interruptBtn);
    tb->addWidget(restartBtn);
    tb->addWidget(formatAllBtn);
    tb->addWidget(clearBtn);
    tb->addWidget(m_pythonBtn);
    tb->addStretch(1);
    tb->addWidget(m_statusLabel);
    tb->addWidget(zoomOutBtn);
    tb->addWidget(zoomInBtn);
    tb->addWidget(exportBtn);
    tb->addWidget(jsonBtn);
}

void NotebookWidget::applyAppearance(const KSyntaxHighlighting::Theme &theme, const QFont &monoFont)
{
    m_theme = theme.isValid() ? theme : m_repo.defaultTheme(KSyntaxHighlighting::Repository::DarkTheme);
    if (!monoFont.family().isEmpty()) {
        m_monoFont = monoFont;
    }
    m_pal = MarkdownRenderer::buildPalette(m_theme, QApplication::palette());
    updateThemeStyles();
}

void NotebookWidget::updateThemeStyles()
{
    const QColor barBg = m_pal.isDark ? m_pal.background.darker(118) : m_pal.tableHeaderBackground;
    m_toolbar->setStyleSheet(
        QStringLiteral(
            "QWidget { background-color: %1; color: %2; border-bottom: 1px solid %3; }"
            "QPushButton { background-color: transparent; border: 1px solid transparent; border-radius: 5px; padding: 3px 8px; font-size: 11px; }"
            "QPushButton:hover { background-color: %4; border-color: %3; }"
            "QLabel { border: none; color: %5; font-size: 11px; }")
            .arg(barBg.name(QColor::HexRgb),
                 m_pal.foreground.name(QColor::HexRgb),
                 m_pal.borderColor.name(QColor::HexRgb),
                 m_pal.codeBackground.name(QColor::HexRgb),
                 m_pal.quoteText.name(QColor::HexRgb)));

    QPalette p = palette();
    p.setColor(QPalette::Window, m_pal.background);
    p.setColor(QPalette::Base, m_pal.background);
    p.setColor(QPalette::Text, m_pal.foreground);
    setPalette(p);
    setAutoFillBackground(true);

    m_scrollArea->setStyleSheet(QStringLiteral("QScrollArea { background-color: %1; border: none; }").arg(m_pal.background.name(QColor::HexRgb)));
    m_cellsHost->setObjectName(QStringLiteral("CellsHost"));
    m_cellsHost->setStyleSheet(QStringLiteral("QWidget#CellsHost { background-color: %1; }").arg(m_pal.background.name(QColor::HexRgb)));

    if (m_errorBanner) {
        m_errorBanner->setStyleSheet(
            QStringLiteral("background-color: %1; color: %2; font-weight: bold;")
                .arg(m_pal.errorBackground.name(QColor::HexRgb), m_pal.errorForeground.name(QColor::HexRgb)));
    }

    for (CellCardWidget *card : m_cellCards) {
        card->applyTheme(m_pal, m_theme, QApplication::font(), m_monoFont, m_zoomOffset);
    }
    updateStatusLabel();
}

void NotebookWidget::updateStatusLabel()
{
    if (!m_doc) {
        return;
    }
    const QString docName = m_doc->documentName().isEmpty() ? QStringLiteral("Notebook.ipynb") : m_doc->documentName();
    setWindowTitle(m_doc->isModified() ? QString(docName + QStringLiteral(" *")) : docName);
    if (m_pythonBtn) {
        const QString pyName = QFileInfo(m_kernel->pythonExecutable()).fileName();
        m_pythonBtn->setText(pyName.isEmpty() ? QStringLiteral("Python") : pyName);
        m_pythonBtn->setToolTip(m_kernel->pythonExecutable());
    }

    if (m_statusLabel) {
        QString txt = QStringLiteral("%1 cells · %2").arg(m_cellCards.size()).arg(m_kernelInfo);
        if (!m_lspName.isEmpty()) {
            txt.append(QStringLiteral(" · LSP: %1").arg(m_lspName));
        }
        m_statusLabel->setText(txt);
    }
}

void NotebookWidget::reloadFromDocument(bool force)
{
    if (!m_doc) {
        return;
    }
    const QString text = m_doc->text();
    if (!force && text == m_lastSyncedText) {
        return;
    }
    m_lastSyncedText = text;

    if (text.trimmed().isEmpty()) {
        m_validJson = true;
        if (!m_doc->isReadWrite()) {
            m_errorBanner->setText(i18n("This notebook is read-only. Switch to { } JSON to see Kate's warning, or check the file permissions."));
            m_errorBanner->show();
        } else {
            m_errorBanner->hide();
        }
        m_rootObj = QJsonObject{
            {QStringLiteral("nbformat"), 4},
            {QStringLiteral("nbformat_minor"), 5},
            {QStringLiteral("metadata"), QJsonObject{
                {QStringLiteral("kernelspec"), QJsonObject{
                    {QStringLiteral("display_name"), QStringLiteral("Python 3")},
                    {QStringLiteral("language"), QStringLiteral("python")},
                    {QStringLiteral("name"), QStringLiteral("python3")},
                }},
            }},
            {QStringLiteral("cells"), QJsonArray{
                QJsonObject{
                    {QStringLiteral("cell_type"), QStringLiteral("code")},
                    {QStringLiteral("execution_count"), QJsonValue::Null},
                    {QStringLiteral("metadata"), QJsonObject()},
                    {QStringLiteral("outputs"), QJsonArray()},
                    {QStringLiteral("source"), QJsonArray()},
                },
            }},
        };
        m_notebookLang = QStringLiteral("python");
        rebuildCells();
        syncDocumentFromCells();
        return;
    }

    QJsonParseError err;
    const QJsonDocument jdoc = QJsonDocument::fromJson(text.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !jdoc.isObject()) {
        m_validJson = false;
        m_parseError = err.errorString();
        m_errorBanner->setText(
            i18n("Invalid .ipynb JSON (offset %1): %2 — switch to { } JSON to fix or keep editing.",
                 err.offset, err.errorString()));
        m_errorBanner->show();
        return;
    }

    m_validJson = true;
    m_errorBanner->hide();
    m_rootObj = jdoc.object();
    const QJsonObject meta = m_rootObj.value(QStringLiteral("metadata")).toObject();
    m_notebookLang = meta.value(QStringLiteral("kernelspec")).toObject().value(QStringLiteral("language")).toString();
    if (m_notebookLang.isEmpty()) {
        m_notebookLang = meta.value(QStringLiteral("language_info")).toObject().value(QStringLiteral("name")).toString();
    }
    if (m_notebookLang.isEmpty()) {
        m_notebookLang = QStringLiteral("python");
    }

    rebuildCells();
}

void NotebookWidget::rebuildCells()
{
    for (CellCardWidget *c : m_cellCards) {
        m_cellsLayout->removeWidget(c);
        c->deleteLater();
    }
    m_cellCards.clear();

    QJsonArray cells = m_rootObj.value(QStringLiteral("cells")).toArray();
    if (cells.isEmpty() && m_rootObj.contains(QStringLiteral("worksheets"))) {
        const QJsonArray ws = m_rootObj.value(QStringLiteral("worksheets")).toArray();
        if (!ws.isEmpty()) {
            cells = ws.first().toObject().value(QStringLiteral("cells")).toArray();
        }
    }

    for (int i = 0; i < cells.size(); ++i) {
        auto *card = new CellCardWidget(
            i,
            cells.at(i).toObject(),
            m_notebookLang,
            m_repo,
            m_mdRenderer,
            m_pal,
            m_theme,
            QApplication::font(),
            m_monoFont,
            m_zoomOffset,
            m_cellsHost);

        connect(card, &CellCardWidget::activated, this, &NotebookWidget::setActiveCell);
        connect(card, &CellCardWidget::sourceEdited, this, [this](int idx, const QString &) {
            Q_UNUSED(idx);
            if (m_doc && m_doc->isReadWrite()) {
                m_doc->setModified(true);
            }
            m_docSyncTimer.start();
            m_lspSyncTimer.start();
        });
        connect(card, &CellCardWidget::runRequested, this, &NotebookWidget::onRunCell);
        connect(card, &CellCardWidget::moveRequested, this, &NotebookWidget::onMoveCell);
        connect(card, &CellCardWidget::deleteRequested, this, &NotebookWidget::onDeleteCell);
        connect(card, &CellCardWidget::addBelowRequested, this, &NotebookWidget::onAddCell);
        connect(card, &CellCardWidget::completionRequested, this, [this](int idx, const QString &expr, int line, int col) {
            m_pendingCompMerge.remove(idx);
            if (m_lsp && m_lsp->isReady()) {
                syncLspDocument();
                if (m_cellVirtualStartLines.contains(idx)) {
                    m_lsp->requestCompletion(m_cellVirtualStartLines.value(idx) + line, col, idx, expr);
                }
            }
            QString allCode;
            for (const CellCardWidget *c : m_cellCards) {
                if (c->cellType() == QStringLiteral("code")) {
                    allCode.append(c->source());
                    allCode.append(QLatin1Char('\n'));
                }
            }
            m_kernel->requestCompletions(idx, expr, allCode);
        });
        connect(card, &CellCardWidget::hoverRequested, this, [this](int idx, int line, int col, const QPoint &globalPos) {
            if (m_lsp && m_lsp->isReady()) {
                syncLspDocument();
                if (m_cellVirtualStartLines.contains(idx)) {
                    m_lsp->requestHover(m_cellVirtualStartLines.value(idx) + line, col, idx, globalPos);
                }
            }
        });
        connect(card, &CellCardWidget::formatRequested, this, &NotebookWidget::onFormatCell);

        if (auto *editor = card->findChild<CellCodeEditor *>()) {
            editor->setReadOnly(m_doc && !m_doc->isReadWrite());
        }
        m_cellsLayout->addWidget(card);
        m_cellCards.append(card);
    }

    if (!m_cellCards.isEmpty()) {
        m_activeCellIndex = qBound(0, m_activeCellIndex, m_cellCards.size() - 1);
        m_cellCards.at(m_activeCellIndex)->setActive(true);
    }
    syncLspDocument();
    updateStatusLabel();
}

void NotebookWidget::syncLspDocument()
{
    if (!m_lsp || !m_lsp->isAvailable()) {
        return;
    }
    m_cellVirtualStartLines.clear();
    QString virtualText;
    int currentLine = 0;

    for (int i = 0; i < m_cellCards.size(); ++i) {
        const CellCardWidget *c = m_cellCards.at(i);
        if (c->cellType() != QStringLiteral("code")) {
            continue;
        }
        const QString src = c->source();
        const QString trimmed = src.trimmed();
        // Comment out IPython magics/shell escapes in the virtual .py so LSP doesn't flag syntax errors on %pwd / !pip
        QStringList sanitizedLines = src.split(QLatin1Char('\n'));
        for (QString &ln : sanitizedLines) {
            const QString t = ln.trimmed();
            if (t.startsWith(QLatin1Char('%')) || t.startsWith(QLatin1Char('!'))) {
                ln = QStringLiteral("# ") + ln;
            }
        }
        m_cellVirtualStartLines.insert(i, currentLine);
        virtualText.append(sanitizedLines.join(QLatin1Char('\n')));
        virtualText.append(QStringLiteral("\n\n"));
        currentLine += sanitizedLines.size() + 1;
        Q_UNUSED(trimmed);
    }

    m_lsp->updateDocument(virtualText);
}

void NotebookWidget::onLspDiagnostics(const QList<LspDiagnostic> &diagnostics)
{
    QHash<int, QList<LspDiagnostic>> perCell;
    for (const LspDiagnostic &d : diagnostics) {
        for (auto it = m_cellVirtualStartLines.cbegin(); it != m_cellVirtualStartLines.cend(); ++it) {
            const int cellIdx = it.key();
            const int startLine = it.value();
            if (cellIdx < 0 || cellIdx >= m_cellCards.size()) {
                continue;
            }
            const int linesInCell = m_cellCards.at(cellIdx)->lineCount();
            if (d.line >= startLine && d.line < startLine + linesInCell) {
                LspDiagnostic local = d;
                local.line = d.line - startLine;
                perCell[cellIdx].append(local);
                break;
            }
        }
    }

    for (int i = 0; i < m_cellCards.size(); ++i) {
        if (m_cellCards.at(i)->cellType() == QStringLiteral("code")) {
            m_cellCards.at(i)->setDiagnostics(perCell.value(i));
        }
    }
}

bool NotebookWidget::canModifyNotebook()
{
    if (!m_doc || !m_validJson) {
        return false;
    }
    if (!m_doc->isReadWrite()) {
        m_errorBanner->setText(i18n("The notebook is read-only. Changes cannot be saved."));
        m_errorBanner->show();
        return false;
    }
    return true;
}

bool NotebookWidget::syncDocumentFromCells()
{
    m_docSyncTimer.stop();
    if (!m_doc || !m_validJson) {
        return false;
    }

    QJsonArray cells = m_rootObj.value(QStringLiteral("cells")).toArray();
    if (cells.size() != m_cellCards.size()) {
        m_errorBanner->setText(i18n("Cannot synchronize notebook cells. Changes have not been saved."));
        m_errorBanner->show();
        return false;
    }
    for (int i = 0; i < m_cellCards.size(); ++i) {
        QJsonObject c = cells.at(i).toObject();
        c.insert(QStringLiteral("source"), splitToJsonLines(m_cellCards.at(i)->source()));
        cells[i] = c;
    }
    m_rootObj.insert(QStringLiteral("cells"), cells);
    return writeDocumentFromRoot();
}

bool NotebookWidget::writeDocumentFromRoot()
{
    const QString serialized = QString::fromUtf8(QJsonDocument(m_rootObj).toJson(QJsonDocument::Indented));
    if (serialized == m_doc->text()) {
        m_lastSyncedText = serialized;
        m_errorBanner->hide();
        return true;
    }

    m_updatingDoc = true;
    const bool updated = m_doc->setText(serialized);
    m_updatingDoc = false;
    if (!updated) {
        m_errorBanner->setText(i18n("Cannot update the notebook document. Check whether it is read-only. Changes have not been saved."));
        m_errorBanner->show();
        return false;
    }
    m_lastSyncedText = serialized;
    m_errorBanner->hide();
    return true;
}

bool NotebookWidget::eventFilter(QObject *watched, QEvent *event)
{
    if ((event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) && isVisible()) {
        auto *ke = static_cast<QKeyEvent *>(event);
        if (ke->matches(QKeySequence::Save)) {
            auto *w = qobject_cast<QWidget *>(watched);
            bool belongsToNotebook = w && (w == this || isAncestorOf(w));
            if (w && !belongsToNotebook) {
                for (const CellCardWidget *card : m_cellCards) {
                    if (const auto *editor = card->findChild<CellCodeEditor *>(); editor && editor->ownsCompletionPopup(w)) {
                        belongsToNotebook = true;
                        break;
                    }
                }
            }
            if (belongsToNotebook) {
                if (event->type() == QEvent::ShortcutOverride) {
                    ke->accept();
                    return true;
                }
                if (!ke->isAutoRepeat()) {
                    saveNotebook();
                }
                return true;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void NotebookWidget::saveNotebook()
{
    if (!syncDocumentFromCells()) {
        return;
    }

    if (m_doc->documentSave()) {
        m_errorBanner->hide();
        return;
    }
    m_errorBanner->setText(i18n("The notebook could not be saved. Changes remain unsaved."));
    m_errorBanner->show();
    updateStatusLabel();
}

void NotebookWidget::onFormatCell(int index)
{
    if (!canModifyNotebook() || index < 0 || index >= m_cellCards.size()) {
        return;
    }
    if (m_cellCards.at(index)->cellType() == QStringLiteral("code")) {
        m_kernel->requestFormat(index, m_cellCards.at(index)->source());
    }
}

void NotebookWidget::onFormatAll()
{
    if (!canModifyNotebook()) {
        return;
    }
    for (int i = 0; i < m_cellCards.size(); ++i) {
        if (m_cellCards.at(i)->cellType() == QStringLiteral("code")) {
            m_kernel->requestFormat(i, m_cellCards.at(i)->source());
        }
    }
}

void NotebookWidget::setActiveCell(int index)
{
    if (index < 0 || index >= m_cellCards.size()) {
        return;
    }
    m_activeCellIndex = index;
    for (int i = 0; i < m_cellCards.size(); ++i) {
        m_cellCards.at(i)->setActive(i == index);
    }
}

void NotebookWidget::onRunAll()
{
    if (!canModifyNotebook() || !syncDocumentFromCells()) {
        return;
    }
    for (int i = 0; i < m_cellCards.size(); ++i) {
        if (m_cellCards.at(i)->cellType() == QStringLiteral("code")) {
            m_kernel->enqueueCell(i, m_cellCards.at(i)->source());
        }
    }
}

void NotebookWidget::onRunCell(int index, bool advanceNext)
{
    if (!canModifyNotebook() || index < 0 || index >= m_cellCards.size()) {
        return;
    }
    if (!syncDocumentFromCells()) {
        return;
    }
    if (m_cellCards.at(index)->cellType() == QStringLiteral("code")) {
        m_kernel->enqueueCell(index, m_cellCards.at(index)->source());
    }
    if (advanceNext) {
        if (index + 1 < m_cellCards.size()) {
            setActiveCell(index + 1);
            m_cellCards.at(index + 1)->focusEditor();
        } else {
            onAddCell(index, QStringLiteral("code"));
        }
    }
}

void NotebookWidget::onAddCell(int afterIndex, const QString &cellType)
{
    if (!canModifyNotebook() || !syncDocumentFromCells()) {
        return;
    }
    QJsonArray cells = m_rootObj.value(QStringLiteral("cells")).toArray();
    QJsonObject newCell{
        {QStringLiteral("cell_type"), cellType},
        {QStringLiteral("metadata"), QJsonObject()},
        {QStringLiteral("source"), QJsonArray()},
    };
    if (cellType == QStringLiteral("code")) {
        newCell.insert(QStringLiteral("execution_count"), QJsonValue::Null);
        newCell.insert(QStringLiteral("outputs"), QJsonArray());
    }

    const int insertPos = (afterIndex < 0 || afterIndex >= cells.size()) ? cells.size() : (afterIndex + 1);
    cells.insert(insertPos, newCell);
    const QJsonObject previousRoot = m_rootObj;
    m_rootObj.insert(QStringLiteral("cells"), cells);
    if (!writeDocumentFromRoot()) {
        m_rootObj = previousRoot;
        return;
    }
    m_activeCellIndex = insertPos;

    rebuildCells();
    if (insertPos >= 0 && insertPos < m_cellCards.size()) {
        m_cellCards.at(insertPos)->focusEditor();
    }
}

void NotebookWidget::onMoveCell(int index, int delta)
{
    const int target = index + delta;
    QJsonArray cells = m_rootObj.value(QStringLiteral("cells")).toArray();
    if (!canModifyNotebook() || index < 0 || index >= cells.size() || target < 0 || target >= cells.size()) {
        return;
    }
    if (!syncDocumentFromCells()) {
        return;
    }
    cells = m_rootObj.value(QStringLiteral("cells")).toArray();
    const QJsonValue item = cells.at(index);
    cells.removeAt(index);
    cells.insert(target, item);
    const QJsonObject previousRoot = m_rootObj;
    m_rootObj.insert(QStringLiteral("cells"), cells);
    if (!writeDocumentFromRoot()) {
        m_rootObj = previousRoot;
        return;
    }
    m_activeCellIndex = target;
    rebuildCells();
}

void NotebookWidget::onDeleteCell(int index)
{
    QJsonArray cells = m_rootObj.value(QStringLiteral("cells")).toArray();
    if (!canModifyNotebook() || index < 0 || index >= cells.size()) {
        return;
    }
    if (!syncDocumentFromCells()) {
        return;
    }
    cells = m_rootObj.value(QStringLiteral("cells")).toArray();
    cells.removeAt(index);
    const QJsonObject previousRoot = m_rootObj;
    m_rootObj.insert(QStringLiteral("cells"), cells);
    if (!writeDocumentFromRoot()) {
        m_rootObj = previousRoot;
        return;
    }
    m_activeCellIndex = qMax(0, index - 1);
    rebuildCells();
}

void NotebookWidget::onClearOutputs()
{
    if (!canModifyNotebook() || !syncDocumentFromCells()) {
        return;
    }
    QJsonArray cells = m_rootObj.value(QStringLiteral("cells")).toArray();
    for (int i = 0; i < cells.size(); ++i) {
        QJsonObject c = cells.at(i).toObject();
        if (c.value(QStringLiteral("cell_type")).toString() == QStringLiteral("code")) {
            c.insert(QStringLiteral("execution_count"), QJsonValue::Null);
            c.insert(QStringLiteral("outputs"), QJsonArray());
            cells[i] = c;
        }
    }
    const QJsonObject previousRoot = m_rootObj;
    m_rootObj.insert(QStringLiteral("cells"), cells);
    if (!writeDocumentFromRoot()) {
        m_rootObj = previousRoot;
        return;
    }
    rebuildCells();
}

void NotebookWidget::onSelectPython()
{
    const QString startDir = m_kernel->workingDirectory().isEmpty()
        ? QDir::homePath()
        : m_kernel->workingDirectory();
    const QString chosen = QFileDialog::getOpenFileName(this, i18n("Select Python Executable"), startDir);
    if (chosen.isEmpty()) {
        return;
    }
    m_customPythonChosen = true;
    m_kernel->setPythonExecutable(chosen);
    if (m_lsp && m_doc) {
        const QString workDir = m_kernel->workingDirectory();
        const QString docUri = m_doc->url().isLocalFile()
            ? QUrl::fromLocalFile(workDir + QStringLiteral("/._kate_") + QFileInfo(m_doc->url().toLocalFile()).completeBaseName() + QStringLiteral(".py")).toString()
            : QUrl::fromLocalFile(QDir::tempPath() + QStringLiteral("/._kate_notebook_%1.py").arg(reinterpret_cast<quintptr>(this))).toString();
        m_lsp->configure(workDir, docUri, chosen);
    }
    updateStatusLabel();
}

void NotebookWidget::onExportHtml()
{
    if (!syncDocumentFromCells()) {
        return;
    }

    QString suggested = QStringLiteral("notebook.html");
    if (m_doc->url().isLocalFile()) {
        const QFileInfo fi(m_doc->url().toLocalFile());
        suggested = fi.absolutePath() + QStringLiteral("/") + fi.completeBaseName() + QStringLiteral(".html");
    }
    const QString outPath = QFileDialog::getSaveFileName(this, i18n("Export Notebook as HTML"), suggested, i18n("HTML Files (*.html *.htm)"));
    if (outPath.isEmpty()) {
        return;
    }

    NotebookRenderOptions opts;
    opts.theme = m_theme;
    opts.fallbackPalette = QApplication::palette();
    opts.uiFont = QApplication::font();
    opts.monoFont = m_monoFont;
    opts.zoomOffset = m_zoomOffset;
    opts.interactiveLinks = false;

    QFile file(outPath);
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        QTextStream out(&file);
        out << m_notebookRenderer.exportHtml(m_doc->text().toUtf8(), opts);
    }
}

void NotebookWidget::onKernelStateChanged(bool, bool busy, const QString &info)
{
    m_kernelInfo = info;
    if (m_interruptBtn) {
        m_interruptBtn->setEnabled(busy);
    }
    updateStatusLabel();
}

void NotebookWidget::onCellStarted(int index)
{
    m_cellTimers[index].start();
    if (index >= 0 && index < m_cellCards.size()) {
        m_cellCards.at(index)->setRunning(true);
    }
}

void NotebookWidget::onCellFinished(int index, int executionCount, const QJsonArray &outputs, bool hadError)
{
    qint64 elapsedMs = -1;
    if (m_cellTimers.contains(index)) {
        elapsedMs = m_cellTimers.take(index).elapsed();
    }
    if (index >= 0 && index < m_cellCards.size()) {
        m_cellCards.at(index)->setOutputs(executionCount, outputs, hadError, elapsedMs);
    }

    QJsonArray cells = m_rootObj.value(QStringLiteral("cells")).toArray();
    if (index >= 0 && index < cells.size()) {
        QJsonObject c = cells.at(index).toObject();
        if (c.value(QStringLiteral("cell_type")).toString() == QStringLiteral("code")) {
            c.insert(QStringLiteral("execution_count"), executionCount > 0 ? QJsonValue(executionCount) : QJsonValue::Null);
            c.insert(QStringLiteral("outputs"), outputs);
            cells[index] = c;
            m_rootObj.insert(QStringLiteral("cells"), cells);
            syncDocumentFromCells();
        }
    }
}

} // namespace KateNotebook
