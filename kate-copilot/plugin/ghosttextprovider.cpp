#include "ghosttextprovider.h"

#include <KTextEditor/Document>
#include <KTextEditor/View>
#include <QFont>
#include <QFontMetricsF>
#include <QLabel>
#include <QPainter>
#include <QPalette>
#include <QRegularExpression>
#include <QVariantMap>
#include <cmath>

GhostTextProvider::GhostTextProvider(QObject *parent)
    : KTextEditor::InlineNoteProvider()
{
    setParent(parent);
}

GhostTextProvider::~GhostTextProvider()
{
    clearGhostState(m_publishedView.data());
    hideMultilinePopup();
    if (m_popup) {
        m_popup->deleteLater();
    }
}

namespace
{
KTextEditor::Cursor clampCursor(KTextEditor::Document *doc, const KTextEditor::Cursor &c)
{
    if (!doc || doc->lines() <= 0) {
        return c;
    }
    const int line = qBound(0, c.line(), doc->lines() - 1);
    const int col = qBound(0, c.column(), qMax(0, doc->lineLength(line)));
    return KTextEditor::Cursor(line, col);
}

KTextEditor::Range normalizedRangeForDoc(KTextEditor::Document *doc,
                                          const KTextEditor::Cursor &fallbackPos,
                                          const KTextEditor::Range &raw)
{
    if (!raw.isValid()) {
        return KTextEditor::Range(fallbackPos, fallbackPos);
    }
    const KTextEditor::Cursor s = clampCursor(doc, raw.start());
    const KTextEditor::Cursor e = clampCursor(doc, raw.end());
    if (e < s) {
        return KTextEditor::Range(s, s);
    }
    return KTextEditor::Range(s, e);
}

KTextEditor::Cursor endCursorAfterInsert(const KTextEditor::Cursor &start, const QString &text)
{
    const QStringList lines = text.split(QLatin1Char('\n'));
    if (lines.size() == 1) {
        return KTextEditor::Cursor(start.line(), start.column() + lines.first().size());
    }
    return KTextEditor::Cursor(start.line() + static_cast<int>(lines.size()) - 1, lines.last().size());
}
} // namespace

void GhostTextProvider::setSuggestion(KTextEditor::View *view, const KTextEditor::Cursor &pos, const QString &suggestion)
{
    if (suggestion.isEmpty()) {
        clear();
        return;
    }
    setSuggestion(view, pos, GhostSuggestion{suggestion, KTextEditor::Range::invalid()});
}

void GhostTextProvider::setSuggestion(KTextEditor::View *view, const KTextEditor::Cursor &pos, const GhostSuggestion &suggestion)
{
    if (suggestion.text.isEmpty()) {
        clear();
        return;
    }
    setSuggestions(view, pos, QList<GhostSuggestion>{suggestion});
}

void GhostTextProvider::setSuggestions(KTextEditor::View *view, const KTextEditor::Cursor &pos, const QStringList &candidates)
{
    QList<GhostSuggestion> rich;
    rich.reserve(candidates.size());
    for (const QString &c : candidates) {
        if (!c.isEmpty()) {
            rich.append(GhostSuggestion{c, KTextEditor::Range::invalid()});
        }
    }
    setSuggestions(view, pos, rich);
}

void GhostTextProvider::setSuggestions(KTextEditor::View *view, const KTextEditor::Cursor &pos, const QList<GhostSuggestion> &candidates)
{
    KTextEditor::Document *doc = view ? view->document() : nullptr;
    QList<GhostSuggestion> clean;
    for (const GhostSuggestion &c : candidates) {
        if (c.text.isEmpty()) {
            continue;
        }
        GhostSuggestion item = c;
        if (item.replaceRange.isValid() && doc) {
            item.replaceRange = normalizedRangeForDoc(doc, pos, item.replaceRange);
            if (item.replaceRange.end() > item.replaceRange.start() && doc->text(item.replaceRange) == item.text) {
                continue; // skip no-op suggestion
            }
        }
        if (!clean.contains(item)) {
            clean.append(item);
        }
    }
    if (!view || !pos.isValid() || clean.isEmpty()) {
        clear();
        return;
    }

    const int oldLine = m_pos.isValid() ? m_pos.line() : -1;
    KTextEditor::View *oldView = m_publishedView.data();
    if (oldView && oldView != view) {
        clearGhostState(oldView);
    }
    m_view = view;
    m_pos = pos;
    m_candidates = clean;
    m_candidateIndex = 0;
    applyCurrentCandidate();

    if (oldLine >= 0 && oldLine != m_pos.line()) {
        Q_EMIT inlineNotesChanged(oldLine);
    }
    Q_EMIT inlineNotesChanged(m_pos.line());
}

bool GhostTextProvider::advanceByTypedText(KTextEditor::View *view, const KTextEditor::Cursor &newCursor, const QString &typedText)
{
    if (!hasSuggestion() || m_view.data() != view || typedText.isEmpty() || !m_suggestion.startsWith(typedText)) {
        return false;
    }
    const QString rest = m_suggestion.mid(typedText.size());
    if (rest.isEmpty()) {
        clear();
        return true;
    }

    KTextEditor::Range nextRange = KTextEditor::Range::invalid();
    if (m_replaceRange.isValid() && m_replaceRange.end() > m_replaceRange.start()) {
        const KTextEditor::Cursor oldPos = m_pos;
        const int oldEndLine = m_replaceRange.end().line();
        const int oldEndCol = m_replaceRange.end().column();
        if (!typedText.contains(QLatin1Char('\n'))) {
            const int shiftedEndCol = (oldEndLine == oldPos.line()) ? (oldEndCol + typedText.size()) : oldEndCol;
            nextRange = KTextEditor::Range(newCursor, KTextEditor::Cursor(oldEndLine, shiftedEndCol));
        } else {
            const int nlCount = static_cast<int>(typedText.count(QLatin1Char('\n')));
            const int newEndLine = oldEndLine + nlCount;
            const int newEndCol = (oldEndLine == oldPos.line())
                ? (newCursor.column() + qMax(0, oldEndCol - oldPos.column()))
                : oldEndCol;
            nextRange = KTextEditor::Range(newCursor, KTextEditor::Cursor(newEndLine, newEndCol));
        }
    }
    setSuggestion(view, newCursor, GhostSuggestion{rest, nextRange});
    return true;
}

void GhostTextProvider::applyCurrentCandidate()
{
    if (m_candidates.isEmpty() || m_candidateIndex < 0 || m_candidateIndex >= m_candidates.size()) {
        clear();
        return;
    }
    const GhostSuggestion &cur = m_candidates.at(m_candidateIndex);
    m_suggestion = cur.text;
    m_replaceRange = cur.replaceRange;
    updateDisplayStrings();
    updateMultilinePopup();
    publishGhostState();
}

bool GhostTextProvider::nextSuggestion()
{
    if (!hasSuggestion() || m_candidates.size() <= 1) {
        return false;
    }
    m_candidateIndex = (m_candidateIndex + 1) % static_cast<int>(m_candidates.size());
    applyCurrentCandidate();
    Q_EMIT inlineNotesChanged(m_pos.line());
    return true;
}

bool GhostTextProvider::previousSuggestion()
{
    if (!hasSuggestion() || m_candidates.size() <= 1) {
        return false;
    }
    const int n = static_cast<int>(m_candidates.size());
    m_candidateIndex = (m_candidateIndex - 1 + n) % n;
    applyCurrentCandidate();
    Q_EMIT inlineNotesChanged(m_pos.line());
    return true;
}

void GhostTextProvider::clear()
{
    hideMultilinePopup();
    KTextEditor::View *prevView = m_publishedView.data();
    if (!hasSuggestion() && m_candidates.isEmpty()) {
        if (prevView) {
            clearGhostState(prevView);
        }
        return;
    }
    const int oldLine = m_pos.isValid() ? m_pos.line() : -1;
    m_view = nullptr;
    m_pos = KTextEditor::Cursor::invalid();
    m_candidates.clear();
    m_candidateIndex = 0;
    m_suggestion.clear();
    m_replaceRange = KTextEditor::Range::invalid();
    m_firstLine.clear();
    m_badgeText.clear();
    m_extraLinesPreview.clear();
    m_extraLines = 0;
    m_popupLineCount = 0;
    clearGhostState(prevView);
    if (oldLine >= 0) {
        Q_EMIT inlineNotesChanged(oldLine);
    } else {
        Q_EMIT inlineNotesReset();
    }
}

void GhostTextProvider::onViewScrolled(KTextEditor::View *view)
{
    if (!hasSuggestion() || m_view.data() != view) {
        return;
    }
    updateMultilinePopup();
    publishGhostState();
}

bool GhostTextProvider::hasSuggestionAt(KTextEditor::View *view, const KTextEditor::Cursor &pos) const
{
    return hasSuggestion() && m_view == view && m_pos == pos;
}

void GhostTextProvider::updateDisplayStrings()
{
    const QStringList lines = m_suggestion.split(QLatin1Char('\n'));
    m_firstLine = lines.value(0);
    m_extraLines = qMax(0, static_cast<int>(lines.size()) - 1);

    m_firstLine.replace(QLatin1Char('\t'), QStringLiteral("    "));

    QStringList badgeParts;
    if (m_extraLines > 0) {
        if (m_firstLine.trimmed().isEmpty() && lines.size() > 1) {
            m_firstLine = QStringLiteral("↵");
        }
        badgeParts.append(m_extraLines == 1 ? QStringLiteral("+1 line") : QStringLiteral("+%1 lines").arg(m_extraLines));
    }
    if (m_candidates.size() > 1) {
        badgeParts.append(QStringLiteral("%1/%2 · Alt+]").arg(m_candidateIndex + 1).arg(m_candidates.size()));
    }
    if (!badgeParts.isEmpty()) {
        badgeParts.append(QStringLiteral("Tab"));
        m_badgeText = QStringLiteral("  [") + badgeParts.join(QStringLiteral(" · ")) + QStringLiteral("]");
    } else {
        m_badgeText.clear();
    }

    // Build preview of lines 2..N for the floating multiline ghost box
    if (m_extraLines > 0) {
        QStringList tail = lines.mid(1);
        constexpr int kMaxPreviewLines = 16;
        bool truncated = false;
        if (tail.size() > kMaxPreviewLines) {
            tail = tail.mid(0, kMaxPreviewLines);
            truncated = true;
        }
        QString joined = tail.join(QLatin1Char('\n'));
        joined.replace(QLatin1Char('\t'), QStringLiteral("    "));
        if (truncated) {
            const int moreLines = m_extraLines - kMaxPreviewLines;
            joined.append(moreLines == 1 ? QStringLiteral("\n… (+1 more line)") : QStringLiteral("\n… (+%1 more lines)").arg(moreLines));
        }
        m_extraLinesPreview = joined;
        m_popupLineCount = static_cast<int>(tail.size()) + (truncated ? 1 : 0);
    } else {
        m_extraLinesPreview.clear();
        m_popupLineCount = 0;
    }
}

void GhostTextProvider::updateMultilinePopup()
{
    if (!hasSuggestion() || m_extraLines <= 0 || m_extraLinesPreview.isEmpty() || !m_view || !m_view->isVisible()) {
        hideMultilinePopup();
        return;
    }

    const QPoint localCursor = m_view->cursorToCoordinate(m_pos);
    if (localCursor.x() < 0 || localCursor.y() < 0) {
        hideMultilinePopup();
        return;
    }

    if (!m_popup) {
        m_popup = new QLabel(nullptr,
                             Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput);
        m_popup->setAttribute(Qt::WA_ShowWithoutActivating);
        m_popup->setAttribute(Qt::WA_TransparentForMouseEvents);
        m_popup->setTextFormat(Qt::PlainText);
    }

    QFont editorFont = m_view->configValue(QStringLiteral("font")).value<QFont>();
    if (editorFont.family().isEmpty()) {
        editorFont = m_view->font();
    }
    editorFont.setItalic(true);
    m_popup->setFont(editorFont);

    const QPalette pal = m_view->palette();
    const QColor baseBg = pal.color(QPalette::Base);
    const bool isDark = baseBg.lightness() < 128;
    const QString bgCss = isDark ? QStringLiteral("rgba(35, 38, 41, 232)") : QStringLiteral("rgba(248, 249, 250, 238)");
    const QString fgCss = isDark ? QStringLiteral("rgba(170, 180, 190, 215)") : QStringLiteral("rgba(105, 112, 120, 225)");
    const QString borderCss = isDark ? QStringLiteral("rgba(90, 110, 130, 160)") : QStringLiteral("rgba(160, 170, 180, 180)");

    m_popup->setStyleSheet(QStringLiteral(
        "QLabel { background-color: %1; color: %2; border: 1px solid %3; "
        "border-radius: 4px; padding: 4px 8px; }")
                               .arg(bgCss, fgCss, borderCss));

    m_popup->setText(m_extraLinesPreview);
    m_popup->adjustSize();

    const int lineH = qMax(16, QFontMetrics(editorFont).height() + 4);
    const QPoint globalLineStart = m_view->mapToGlobal(QPoint(m_view->cursorToCoordinate(KTextEditor::Cursor(m_pos.line(), 0)).x(),
                                                              localCursor.y() + lineH));
    m_popup->move(globalLineStart);
    m_popup->show();
}

void GhostTextProvider::hideMultilinePopup()
{
    if (m_popup) {
        m_popup->hide();
    }
}

void GhostTextProvider::publishGhostState()
{
    if (!hasSuggestion() || !m_view) {
        clearGhostState(m_publishedView.data());
        return;
    }
    const int coveredExtra = (m_popup && m_popup->isVisible()) ? m_popupLineCount : 0;
    const QVariantMap state{
        {QStringLiteral("line"), m_pos.line()},
        {QStringLiteral("column"), m_pos.column()},
        {QStringLiteral("endLine"), m_pos.line() + coveredExtra},
    };
    m_publishedView = m_view;
    if (m_view->property("_kateInlineHoverOwner").toString() != QLatin1String("copilot")) {
        m_view->setProperty("_kateInlineHoverOwner", QStringLiteral("copilot"));
    }
    if (m_view->property("_kateCopilotGhostInline").toMap() != state) {
        m_view->setProperty("_kateCopilotGhostInline", state);
    }
}

void GhostTextProvider::clearGhostState(KTextEditor::View *view)
{
    if (view && !view->property("_kateCopilotGhostInline").isNull()) {
        view->setProperty("_kateCopilotGhostInline", QVariant());
    }
    if (m_publishedView.data() == view) {
        m_publishedView = nullptr;
    }
}

bool GhostTextProvider::acceptFull()
{
    if (!hasSuggestion() || !m_view || !m_view->document()) {
        return false;
    }
    QPointer<KTextEditor::View> view(m_view);
    KTextEditor::Document *doc = view->document();
    const KTextEditor::Cursor insertPos = m_pos;
    const KTextEditor::Range replaceRange = m_replaceRange;
    const QString text = m_suggestion;

    clear();

    const KTextEditor::Range effectiveRange = normalizedRangeForDoc(doc, insertPos, replaceRange);
    const bool useReplace = effectiveRange.end() > effectiveRange.start();
    const KTextEditor::Cursor opStart = useReplace ? effectiveRange.start() : insertPos;

    m_accepting = true;
    bool ok = false;
    {
        KTextEditor::Document::EditingTransaction tx(doc);
        ok = useReplace ? doc->replaceText(effectiveRange, text) : doc->insertText(insertPos, text);
    }
    m_accepting = false;

    if (ok && view) {
        view->setCursorPosition(endCursorAfterInsert(opStart, text));
        Q_EMIT suggestionAccepted();
    }
    return ok;
}

bool GhostTextProvider::acceptNextWord()
{
    if (!hasSuggestion() || !m_view || !m_view->document()) {
        return false;
    }
    static const QRegularExpression wordRe(QStringLiteral(R"(^(\s*\S+|\n))"));
    const QRegularExpressionMatch m = wordRe.match(m_suggestion);
    const QString chunk = m.hasMatch() ? m.captured(0) : m_suggestion;
    const QString remaining = m_suggestion.mid(chunk.size());
    if (remaining.isEmpty()) {
        return acceptFull();
    }

    QPointer<KTextEditor::View> view(m_view);
    KTextEditor::Document *doc = view->document();
    const KTextEditor::Cursor insertPos = m_pos;
    const KTextEditor::Range effectiveRange = normalizedRangeForDoc(doc, insertPos, m_replaceRange);
    const bool hasReplace = effectiveRange.end() > effectiveRange.start();

    bool useReplace = hasReplace;
    KTextEditor::Range nextReplaceRange = KTextEditor::Range::invalid();

    if (hasReplace && effectiveRange.start() == insertPos && effectiveRange.start().line() == effectiveRange.end().line()) {
        const QString existing = doc->text(effectiveRange);
        if (!existing.isEmpty() && remaining.endsWith(existing) && !chunk.startsWith(existing)) {
            // Preserve the trailing character(s) until the remaining suggestion finishes consuming them.
            useReplace = false;
            const KTextEditor::Cursor nextPos = endCursorAfterInsert(insertPos, chunk);
            const int newEndLine = effectiveRange.end().line() + (nextPos.line() - insertPos.line());
            const int newEndCol = (nextPos.line() == insertPos.line())
                ? (effectiveRange.end().column() + chunk.size())
                : (nextPos.column() + (effectiveRange.end().column() - insertPos.column()));
            nextReplaceRange = KTextEditor::Range(nextPos, KTextEditor::Cursor(newEndLine, newEndCol));
        }
    }

    clear();

    const KTextEditor::Cursor opStart = useReplace ? effectiveRange.start() : insertPos;

    m_accepting = true;
    bool ok = false;
    {
        KTextEditor::Document::EditingTransaction tx(doc);
        ok = useReplace ? doc->replaceText(effectiveRange, chunk) : doc->insertText(insertPos, chunk);
    }
    m_accepting = false;

    if (!ok || !view) {
        return ok;
    }

    const KTextEditor::Cursor nextPos = endCursorAfterInsert(opStart, chunk);
    view->setCursorPosition(nextPos);
    setSuggestion(view.data(), nextPos, GhostSuggestion{remaining, nextReplaceRange});
    Q_EMIT suggestionAccepted();
    return true;
}

QList<int> GhostTextProvider::inlineNotes(int line) const
{
    if (!hasSuggestion() || line != m_pos.line()) {
        return {};
    }
    return {m_pos.column()};
}

QSize GhostTextProvider::inlineNoteSize(const KTextEditor::InlineNote &note) const
{
    if (!hasSuggestion() || note.view() != m_view.data() || note.position() != m_pos) {
        return {};
    }
    QFont ghostFont = note.font();
    ghostFont.setItalic(true);
    const QFontMetricsF fm(ghostFont);
    const qreal w1 = fm.horizontalAdvance(m_firstLine);
    qreal w2 = 0.0;
    if (!m_badgeText.isEmpty()) {
        QFont badgeFont = note.font();
        badgeFont.setPointSizeF(qMax(7.0, badgeFont.pointSizeF() * 0.85));
        w2 = QFontMetricsF(badgeFont).horizontalAdvance(m_badgeText) + 4.0;
    }
    return QSize(static_cast<int>(std::ceil(w1 + w2)) + 2, note.lineHeight());
}

void GhostTextProvider::paintInlineNote(const KTextEditor::InlineNote &note, QPainter &painter, Qt::LayoutDirection) const
{
    if (!hasSuggestion() || note.view() != m_view.data() || note.position() != m_pos) {
        return;
    }

    painter.save();

    QFont ghostFont = note.font();
    ghostFont.setItalic(true);
    painter.setFont(ghostFont);

    QColor ghostColor = note.view()->palette().color(QPalette::Text);
    ghostColor.setAlpha(note.underMouse() ? 195 : 135);
    painter.setPen(ghostColor);

    const QFontMetricsF fm(ghostFont);
    const qreal baseline = fm.ascent() + (note.lineHeight() - fm.height()) / 2.0;
    painter.drawText(QPointF(0.0, baseline), m_firstLine);

    if (!m_badgeText.isEmpty()) {
        const qreal x = fm.horizontalAdvance(m_firstLine);
        QFont badgeFont = note.font();
        badgeFont.setPointSizeF(qMax(7.0, badgeFont.pointSizeF() * 0.85));
        painter.setFont(badgeFont);
        QColor badgeColor = note.view()->palette().color(QPalette::Link);
        badgeColor.setAlpha(170);
        painter.setPen(badgeColor);
        painter.drawText(QPointF(x + 2.0, baseline), m_badgeText);
    }

    painter.restore();
}

void GhostTextProvider::inlineNoteActivated(const KTextEditor::InlineNote &note, Qt::MouseButtons buttons, const QPoint &)
{
    if (buttons.testFlag(Qt::LeftButton) && note.view() == m_view.data()) {
        acceptFull();
    }
}
