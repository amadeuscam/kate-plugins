/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "notebookpopups.h"

#include <KLocalizedString>

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QDesktopServices>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QScrollBar>
#include <QTextBrowser>
#include <QVBoxLayout>
#include <QtMath>

namespace KateNotebook
{

namespace
{

QColor blendClr(const QColor &a, const QColor &b, qreal bWeight)
{
    const qreal aw = 1.0 - bWeight;
    return QColor::fromRgbF(
        a.redF() * aw + b.redF() * bWeight,
        a.greenF() * aw + b.greenF() * bWeight,
        a.blueF() * aw + b.blueF() * bWeight,
        1.0);
}

QColor popupSurface(const RenderPalette &pal)
{
    return pal.isDark ? blendClr(pal.background, pal.codeBackground, 0.55) : pal.background;
}

QColor popupBorder(const RenderPalette &pal)
{
    return pal.isDark ? blendClr(pal.borderColor, pal.foreground, 0.14) : pal.borderColor;
}

QString cleanCompletionDetail(QString detail)
{
    detail = detail.simplified();
    if (detail.startsWith(QStringLiteral("<class '")) && detail.endsWith(QStringLiteral("'>"))) {
        detail = QStringLiteral("class ") + detail.mid(8, detail.size() - 10);
    }
    return detail;
}

QString formatHoverMarkdown(const QString &raw)
{
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    // If LSP returned plain text (no markdown fence or headings), style the first signature line nicely
    if (!trimmed.contains(QStringLiteral("```")) && !trimmed.contains(QStringLiteral("**"))) {
        const QStringList lines = trimmed.split(QLatin1Char('\n'));
        if (!lines.isEmpty()) {
            const QString first = lines.first().trimmed();
            const bool looksLikeSig = first.startsWith(QStringLiteral("def "))
                || first.startsWith(QStringLiteral("class "))
                || first.startsWith(QStringLiteral("(function)"))
                || first.startsWith(QStringLiteral("(method)"))
                || first.startsWith(QStringLiteral("(class)"))
                || first.startsWith(QStringLiteral("(variable)"))
                || first.startsWith(QStringLiteral("(parameter)"))
                || first.contains(QStringLiteral("->"));
            if (looksLikeSig) {
                QString out = QStringLiteral("```python\n") + first + QStringLiteral("\n```");
                if (lines.size() > 1) {
                    const QString rest = lines.mid(1).join(QLatin1Char('\n')).trimmed();
                    if (!rest.isEmpty()) {
                        out.append(QStringLiteral("\n\n") + rest);
                    }
                }
                return out;
            }
        }
    }
    return trimmed;
}

} // namespace

QString slimScrollbarSheet(const RenderPalette &pal)
{
    const QColor thumb = pal.isDark
        ? blendClr(pal.background, pal.foreground, 0.22)
        : blendClr(pal.background, pal.foreground, 0.25);
    const QColor thumbHover = pal.isDark
        ? blendClr(pal.background, pal.foreground, 0.38)
        : blendClr(pal.background, pal.foreground, 0.42);
    return QStringLiteral(
               "QScrollBar:vertical {"
               "  background: transparent;"
               "  width: 7px;"
               "  margin: 3px 1px 3px 1px;"
               "}"
               "QScrollBar::handle:vertical {"
               "  background: %1;"
               "  border-radius: 3px;"
               "  min-height: 24px;"
               "}"
               "QScrollBar::handle:vertical:hover { background: %2; }"
               "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }"
               "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: none; }"
               "QScrollBar:horizontal {"
               "  background: transparent;"
               "  height: 7px;"
               "  margin: 1px 3px 1px 3px;"
               "}"
               "QScrollBar::handle:horizontal {"
               "  background: %1;"
               "  border-radius: 3px;"
               "  min-width: 24px;"
               "}"
               "QScrollBar::handle:horizontal:hover { background: %2; }"
               "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0px; }"
               "QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: none; }")
        .arg(thumb.name(QColor::HexRgb), thumbHover.name(QColor::HexRgb));
}

QString styledMenuSheet(const RenderPalette &pal)
{
    const QColor bg = popupSurface(pal);
    const QColor border = popupBorder(pal);
    const QColor selBg = blendClr(bg, pal.promptInColor, pal.isDark ? 0.22 : 0.16);
    return QStringLiteral(
               "QMenu {"
               "  background-color: %1;"
               "  color: %2;"
               "  border: 1px solid %3;"
               "  border-radius: 8px;"
               "  padding: 4px;"
               "}"
               "QMenu::item {"
               "  padding: 5px 14px 5px 10px;"
               "  border-radius: 5px;"
               "  margin: 1px 2px;"
               "  font-size: 11px;"
               "}"
               "QMenu::item:selected {"
               "  background-color: %4;"
               "  color: %2;"
               "}"
               "QMenu::separator {"
               "  height: 1px;"
               "  background: %3;"
               "  margin: 4px 8px;"
               "}")
        .arg(bg.name(QColor::HexRgb),
             pal.foreground.name(QColor::HexRgb),
             border.name(QColor::HexRgb),
             selBg.name(QColor::HexRgb));
}

QString styledCompletionPopupSheet(const RenderPalette &pal)
{
    const QColor bg = popupSurface(pal);
    const QColor border = popupBorder(pal);
    return QStringLiteral(
               "QListView {"
               "  background-color: %1;"
               "  color: %2;"
               "  border: 1px solid %3;"
               "  border-radius: 8px;"
               "  padding: 4px 3px;"
               "  outline: 0;"
               "}")
               .arg(bg.name(QColor::HexRgb),
                    pal.foreground.name(QColor::HexRgb),
                    border.name(QColor::HexRgb))
        + slimScrollbarSheet(pal);
}

// --- CompletionItemDelegate ---

CompletionItemDelegate::CompletionItemDelegate(QObject *parent)
    : QStyledItemDelegate(parent)
{
}

void CompletionItemDelegate::setPalette(const RenderPalette &pal)
{
    m_pal = pal;
}

CompletionItemDelegate::KindVisual CompletionItemDelegate::visualForKind(int kind) const
{
    const QColor cFunc = m_pal.successColor.isValid() ? m_pal.successColor : QColor(QStringLiteral("#A9DC76"));
    const QColor cClass = m_pal.warningColor.isValid() ? m_pal.warningColor : QColor(QStringLiteral("#FFD866"));
    const QColor cVar = m_pal.infoColor.isValid() ? m_pal.infoColor : QColor(QStringLiteral("#78DCE8"));
    const QColor cMod = m_pal.ansiColors[5].isValid() ? m_pal.ansiColors[5] : QColor(QStringLiteral("#AB9DF2"));
    const QColor cKw = m_pal.promptOutColor.isValid() ? m_pal.promptOutColor : QColor(QStringLiteral("#FF6188"));

    switch (kind) {
    case 2: return {QStringLiteral("m"), cFunc};   // Method
    case 3: return {QStringLiteral("f"), cFunc};   // Function
    case 4: return {QStringLiteral("c"), cClass};  // Constructor
    case 5: return {QStringLiteral("a"), cVar};    // Field
    case 6: return {QStringLiteral("v"), cVar};    // Variable
    case 7: return {QStringLiteral("C"), cClass};  // Class
    case 8: return {QStringLiteral("I"), cClass};  // Interface
    case 9: return {QStringLiteral("M"), cMod};    // Module
    case 10: return {QStringLiteral("p"), cVar};   // Property
    case 14: return {QStringLiteral("k"), cKw};    // Keyword
    case 21: return {QStringLiteral("K"), cMod};   // Constant
    default: return {QStringLiteral("•"), m_pal.quoteText.isValid() ? m_pal.quoteText : cVar};
    }
}

QSize CompletionItemDelegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    const QString label = index.data(kCompletionLabelRole).toString();
    const QString detail = cleanCompletionDetail(index.data(kCompletionDetailRole).toString());

    QFont labelFont = option.font;
    labelFont.setBold(true);
    const QFontMetrics fm(labelFont);
    QFont detailFont = option.font;
    if (detailFont.pointSizeF() > 0) {
        detailFont.setPointSizeF(qMax(7.5, detailFont.pointSizeF() - 1.0));
    }
    const QFontMetrics dfm(detailFont);

    int w = 44 + fm.horizontalAdvance(label.isEmpty() ? index.data(Qt::DisplayRole).toString() : label);
    if (!detail.isEmpty()) {
        w += 22 + qMin(220, dfm.horizontalAdvance(detail));
    }
    const int h = qMax(28, fm.height() + 10);
    return QSize(qBound(240, w, 540), h);
}

void CompletionItemDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);

    const QRect r = option.rect.adjusted(3, 1, -3, -1);
    const bool selected = (option.state & QStyle::State_Selected);
    const bool hovered = (option.state & QStyle::State_MouseOver);

    const QColor bgSurface = popupSurface(m_pal);
    const QColor accent = m_pal.promptInColor.isValid() ? m_pal.promptInColor : QColor(QStringLiteral("#A9DC76"));
    const QColor fg = m_pal.foreground.isValid() ? m_pal.foreground : option.palette.text().color();
    const QColor muted = m_pal.quoteText.isValid() ? m_pal.quoteText : fg.darker(140);

    if (selected) {
        const QColor selFill = blendClr(bgSurface, accent, m_pal.isDark ? 0.22 : 0.16);
        const QColor selBorder = blendClr(bgSurface, accent, m_pal.isDark ? 0.50 : 0.40);
        QPainterPath pill;
        pill.addRoundedRect(r, 5.0, 5.0);
        painter->fillPath(pill, selFill);
        painter->setPen(QPen(selBorder, 1.0));
        painter->drawPath(pill);

        // Crisp left accent bar inside selected pill
        QRect bar(r.left() + 1, r.top() + 4, 3, r.height() - 8);
        QPainterPath barPath;
        barPath.addRoundedRect(bar, 1.5, 1.5);
        painter->fillPath(barPath, accent);
    } else if (hovered) {
        const QColor hovFill = blendClr(bgSurface, fg, m_pal.isDark ? 0.07 : 0.05);
        QPainterPath pill;
        pill.addRoundedRect(r, 5.0, 5.0);
        painter->fillPath(pill, hovFill);
    }

    // Color-coded rounded square kind badge
    const int kind = index.data(kCompletionKindRole).toInt();
    const KindVisual kv = visualForKind(kind);
    const int badgeSz = 18;
    const QRect badgeRect(r.left() + 9, r.top() + (r.height() - badgeSz) / 2, badgeSz, badgeSz);
    QColor badgeFill = kv.color;
    badgeFill.setAlpha(m_pal.isDark ? 38 : 30);
    QColor badgeBorder = kv.color;
    badgeBorder.setAlpha(m_pal.isDark ? 125 : 110);

    QPainterPath badgePath;
    badgePath.addRoundedRect(badgeRect, 4.5, 4.5);
    painter->fillPath(badgePath, badgeFill);
    painter->setPen(QPen(badgeBorder, 1.0));
    painter->drawPath(badgePath);

    QFont badgeFont = option.font;
    badgeFont.setBold(true);
    if (badgeFont.pointSizeF() > 0) {
        badgeFont.setPointSizeF(qMax(7.0, badgeFont.pointSizeF() - 1.5));
    }
    painter->setFont(badgeFont);
    painter->setPen(kv.color);
    painter->drawText(badgeRect, Qt::AlignCenter, kv.glyph);

    // Label + right-aligned detail
    QString label = index.data(kCompletionLabelRole).toString();
    if (label.isEmpty()) {
        label = index.data(Qt::DisplayRole).toString();
    }
    const QString detail = cleanCompletionDetail(index.data(kCompletionDetailRole).toString());

    const int textLeft = badgeRect.right() + 9;
    const int textRight = r.right() - 10;
    const int availW = qMax(40, textRight - textLeft);

    QFont baseFont = option.font;
    QFont boldFont = option.font;
    boldFont.setBold(true);
    QFont detailFont = option.font;
    if (detailFont.pointSizeF() > 0) {
        detailFont.setPointSizeF(qMax(7.5, detailFont.pointSizeF() - 1.2));
    }

    const QFontMetrics bfm(boldFont);
    const QFontMetrics dfm(detailFont);

    int detailW = 0;
    QString elidedDetail;
    if (!detail.isEmpty() && availW > 140) {
        const int maxDetailW = qMin(availW * 45 / 100, 230);
        elidedDetail = dfm.elidedText(detail, Qt::ElideRight, maxDetailW);
        detailW = dfm.horizontalAdvance(elidedDetail) + 12;
    }

    const int labelMaxW = qMax(40, availW - detailW);
    const QString elidedLabel = bfm.elidedText(label, Qt::ElideRight, labelMaxW);

    // Highlight matching prefix inside symbol name
    int matchIdx = -1;
    if (!m_prefix.isEmpty()) {
        matchIdx = elidedLabel.indexOf(m_prefix, 0, Qt::CaseInsensitive);
    }

    const int textY = r.top();
    const int textH = r.height();
    int curX = textLeft;

    if (matchIdx >= 0) {
        const QString before = elidedLabel.left(matchIdx);
        const QString matched = elidedLabel.mid(matchIdx, qMin(m_prefix.size(), elidedLabel.size() - matchIdx));
        const QString after = elidedLabel.mid(matchIdx + matched.size());

        painter->setFont(baseFont);
        painter->setPen(fg);
        if (!before.isEmpty()) {
            painter->drawText(QRect(curX, textY, labelMaxW, textH), Qt::AlignVCenter | Qt::AlignLeft, before);
            curX += QFontMetrics(baseFont).horizontalAdvance(before);
        }

        painter->setFont(boldFont);
        painter->setPen(accent);
        painter->drawText(QRect(curX, textY, labelMaxW, textH), Qt::AlignVCenter | Qt::AlignLeft, matched);
        curX += bfm.horizontalAdvance(matched);

        if (!after.isEmpty()) {
            painter->setFont(baseFont);
            painter->setPen(fg);
            painter->drawText(QRect(curX, textY, labelMaxW, textH), Qt::AlignVCenter | Qt::AlignLeft, after);
        }
    } else {
        painter->setFont(selected ? boldFont : baseFont);
        painter->setPen(fg);
        painter->drawText(QRect(curX, textY, labelMaxW, textH), Qt::AlignVCenter | Qt::AlignLeft, elidedLabel);
    }

    if (!elidedDetail.isEmpty()) {
        painter->setFont(detailFont);
        painter->setPen(selected ? blendClr(muted, fg, 0.35) : muted);
        painter->drawText(QRect(textLeft, textY, availW, textH), Qt::AlignVCenter | Qt::AlignRight, elidedDetail);
    }

    painter->restore();
}

// --- RichInfoPopup ---

RichInfoPopup::RichInfoPopup(QWidget *parent)
    : QFrame(parent, Qt::ToolTip | Qt::FramelessWindowHint)
{
    setAttribute(Qt::WA_ShowWithoutActivating, true);
    setObjectName(QStringLiteral("RichInfoPopup"));
    setFrameShape(QFrame::NoFrame);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(1, 1, 1, 1);
    root->setSpacing(0);

    m_headerFrame = new QFrame(this);
    m_headerFrame->setObjectName(QStringLiteral("PopupHeader"));
    auto *hl = new QHBoxLayout(m_headerFrame);
    hl->setContentsMargins(10, 6, 10, 5);
    hl->setSpacing(6);

    m_badgeDot = new QLabel(m_headerFrame);
    m_badgeDot->setFixedSize(8, 8);
    m_badgeLabel = new QLabel(m_headerFrame);
    m_hintLabel = new QLabel(m_headerFrame);

    hl->addWidget(m_badgeDot);
    hl->addWidget(m_badgeLabel);
    hl->addStretch(1);
    hl->addWidget(m_hintLabel);
    root->addWidget(m_headerFrame);

    m_browser = new QTextBrowser(this);
    m_browser->setFrameShape(QFrame::NoFrame);
    m_browser->setOpenLinks(false);
    m_browser->setOpenExternalLinks(false);
    m_browser->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    m_browser->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_browser->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_browser->viewport()->setAutoFillBackground(false);
    connect(m_browser, &QTextBrowser::anchorClicked, this, [](const QUrl &url) {
        if (url.isValid() && !url.scheme().isEmpty()) {
            QDesktopServices::openUrl(url);
        }
    });
    root->addWidget(m_browser, 1);

    m_hideTimer.setSingleShot(true);
    connect(&m_hideTimer, &QTimer::timeout, this, &QWidget::hide);
}

void RichInfoPopup::setAppearance(const RenderPalette &pal,
                                  const KSyntaxHighlighting::Theme &theme,
                                  const QFont &uiFont,
                                  const QFont &monoFont,
                                  KSyntaxHighlighting::Repository *repo)
{
    m_pal = pal;
    m_theme = theme;
    m_uiFont = uiFont;
    m_monoFont = monoFont;
    m_repo = repo;
}

void RichInfoPopup::applyCardChrome(Kind kind, const QString &headerBadge)
{
    m_currentKind = kind;
    const QColor surface = popupSurface(m_pal);
    const QColor headerBg = m_pal.isDark ? surface.darker(112) : m_pal.tableHeaderBackground;
    const QColor border = popupBorder(m_pal);

    QColor dotColor = m_pal.infoColor.isValid() ? m_pal.infoColor : m_pal.promptInColor;
    QString hint;
    switch (kind) {
    case Kind::Hover:
        dotColor = m_pal.infoColor.isValid() ? m_pal.infoColor : m_pal.promptInColor;
        hint = i18n("Hover");
        break;
    case Kind::Signature:
        dotColor = m_pal.successColor.isValid() ? m_pal.successColor : m_pal.promptInColor;
        hint = i18n("Ctrl+Shift+Space");
        break;
    case Kind::Diagnostic:
        dotColor = m_pal.errorForeground;
        hint = i18n("LSP");
        break;
    case Kind::CompletionDoc:
        dotColor = m_pal.warningColor.isValid() ? m_pal.warningColor : m_pal.promptInColor;
        hint = i18n("Docs");
        break;
    }

    setStyleSheet(
        QStringLiteral(
            "QFrame#RichInfoPopup {"
            "  background-color: %1;"
            "  border: 1px solid %2;"
            "  border-radius: 8px;"
            "}"
            "QFrame#PopupHeader {"
            "  background-color: %3;"
            "  border: none;"
            "  border-bottom: 1px solid %2;"
            "  border-top-left-radius: 7px;"
            "  border-top-right-radius: 7px;"
            "}")
            .arg(surface.name(QColor::HexRgb),
                 border.name(QColor::HexRgb),
                 headerBg.name(QColor::HexRgb)));

    m_badgeDot->setStyleSheet(
        QStringLiteral("background-color: %1; border-radius: 4px; border: none;")
            .arg(dotColor.name(QColor::HexRgb)));
    m_badgeLabel->setText(headerBadge);
    m_badgeLabel->setStyleSheet(
        QStringLiteral("color: %1; font-size: 11px; font-weight: 600; background: transparent; border: none;")
            .arg(m_pal.foreground.name(QColor::HexRgb)));
    m_hintLabel->setText(hint);
    m_hintLabel->setStyleSheet(
        QStringLiteral("color: %1; font-size: 10px; background: transparent; border: none;")
            .arg(m_pal.quoteText.name(QColor::HexRgb)));

    m_browser->setStyleSheet(
        QStringLiteral("QTextBrowser { background: transparent; color: %1; border: none; padding: 4px 6px; }")
            .arg(m_pal.foreground.name(QColor::HexRgb))
        + slimScrollbarSheet(m_pal));
}

void RichInfoPopup::showMarkdown(Kind kind,
                                 const QString &headerBadge,
                                 const QString &markdownText,
                                 const QPoint &anchorGlobalPos,
                                 const QRect &avoidRect)
{
    const QString formatted = formatHoverMarkdown(markdownText);
    if (formatted.isEmpty()) {
        hide();
        return;
    }

    cancelHide();
    applyCardChrome(kind, headerBadge);

    if (m_repo) {
        MarkdownRenderer renderer(*m_repo);
        RenderOptions opts;
        opts.theme = m_theme;
        opts.fallbackPalette = QApplication::palette();
        opts.uiFont = m_uiFont.family().isEmpty() ? QFontDatabase::systemFont(QFontDatabase::GeneralFont) : m_uiFont;
        opts.monoFont = m_monoFont.family().isEmpty() ? QFontDatabase::systemFont(QFontDatabase::FixedFont) : m_monoFont;
        if (opts.uiFont.pointSizeF() > 0) {
            opts.uiFont.setPointSizeF(qMax(8.5, opts.uiFont.pointSizeF() - 0.5));
        }
        if (opts.monoFont.pointSizeF() > 0) {
            opts.monoFont.setPointSizeF(qMax(8.5, opts.monoFont.pointSizeF() - 0.5));
        }
        renderer.renderInto(m_browser->document(), formatted, opts);
        m_browser->document()->setDocumentMargin(6.0);
    } else {
        m_browser->setPlainText(formatted);
    }

    fitAndPosition(anchorGlobalPos, avoidRect);
    show();
    raise();
}

void RichInfoPopup::showDiagnostics(const QList<LspDiagnostic> &diagnostics, const QPoint &anchorGlobalPos)
{
    if (diagnostics.isEmpty()) {
        hide();
        return;
    }

    cancelHide();
    bool hasError = false;
    for (const LspDiagnostic &d : diagnostics) {
        if (d.severity <= 1) {
            hasError = true;
            break;
        }
    }
    applyCardChrome(Kind::Diagnostic, hasError ? i18n("Error") : i18n("Warning"));
    if (!hasError && m_pal.warningColor.isValid()) {
        m_badgeDot->setStyleSheet(
            QStringLiteral("background-color: %1; border-radius: 4px; border: none;")
                .arg(m_pal.warningColor.name(QColor::HexRgb)));
    }

    QString html;
    for (int i = 0; i < diagnostics.size(); ++i) {
        const LspDiagnostic &d = diagnostics.at(i);
        const bool isErr = d.severity <= 1;
        const QColor pillColor = isErr ? m_pal.errorForeground
                                       : (m_pal.warningColor.isValid() ? m_pal.warningColor : m_pal.promptOutColor);
        const QColor pillBg = blendClr(popupSurface(m_pal), pillColor, m_pal.isDark ? 0.20 : 0.14);
        const QString sevLabel = isErr ? i18n("ERROR") : (d.severity == 2 ? i18n("WARN") : i18n("INFO"));
        const QString srcTag = d.source.isEmpty()
            ? QString()
            : QStringLiteral(" <span style=\"color:%1;font-size:10px;\">[%2]</span>")
                  .arg(m_pal.quoteText.name(QColor::HexRgb), d.source.toHtmlEscaped());
        if (i > 0) {
            html.append(QStringLiteral("<hr style=\"border:none;border-top:1px solid %1;margin:6px 0;\"/>")
                            .arg(popupBorder(m_pal).name(QColor::HexRgb)));
        }
        html.append(
            QStringLiteral(
                "<div style=\"margin:2px 0;\">"
                "<span style=\"background-color:%1;color:%2;font-weight:bold;font-size:10px;padding:1px 5px;\">%3</span>%4"
                "<div style=\"color:%5;margin-top:4px;line-height:1.35;\">%6</div>"
                "</div>")
                .arg(pillBg.name(QColor::HexRgb),
                     pillColor.name(QColor::HexRgb),
                     sevLabel,
                     srcTag,
                     m_pal.foreground.name(QColor::HexRgb),
                     d.message.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br/>"))));
    }

    QFont uiF = m_uiFont.family().isEmpty() ? QFontDatabase::systemFont(QFontDatabase::GeneralFont) : m_uiFont;
    if (uiF.pointSizeF() > 0) {
        uiF.setPointSizeF(qMax(8.5, uiF.pointSizeF() - 0.5));
    }
    m_browser->document()->setDefaultFont(uiF);
    m_browser->document()->setDocumentMargin(6.0);
    m_browser->setHtml(html);

    fitAndPosition(anchorGlobalPos, QRect());
    show();
    raise();
}

void RichInfoPopup::fitAndPosition(const QPoint &anchorGlobalPos, const QRect &avoidRect)
{
    const int minW = (m_currentKind == Kind::CompletionDoc) ? 260 : 280;
    const int maxW = (m_currentKind == Kind::CompletionDoc) ? 420 : 540;
    const int maxH = (m_currentKind == Kind::CompletionDoc) ? 280 : 340;

    m_browser->document()->setTextWidth(-1);
    const int idealW = qCeil(m_browser->document()->idealWidth()) + 28;
    const int targetW = qBound(minW, idealW, maxW);

    m_browser->document()->setTextWidth(targetW - 18);
    const int docH = qCeil(m_browser->document()->size().height()) + 16;
    const int headerH = m_headerFrame->sizeHint().height();
    const int targetH = qBound(64, headerH + docH + 8, maxH);

    resize(targetW, targetH);

    QRect screenGeo;
    if (QScreen *scr = QGuiApplication::screenAt(anchorGlobalPos)) {
        screenGeo = scr->availableGeometry();
    } else if (QScreen *primary = QGuiApplication::primaryScreen()) {
        screenGeo = primary->availableGeometry();
    }

    int x = anchorGlobalPos.x();
    int y = anchorGlobalPos.y() + 8;

    if (avoidRect.isValid()) {
        // Companion card: try to the right of avoidRect, then left
        x = avoidRect.right() + 6;
        y = avoidRect.top();
        if (screenGeo.isValid() && x + targetW > screenGeo.right() - 8) {
            x = avoidRect.left() - targetW - 6;
        }
    }

    if (screenGeo.isValid()) {
        if (x + targetW > screenGeo.right() - 8) {
            x = qMax(screenGeo.left() + 8, screenGeo.right() - targetW - 8);
        }
        if (x < screenGeo.left() + 8) {
            x = screenGeo.left() + 8;
        }
        if (y + targetH > screenGeo.bottom() - 8) {
            y = anchorGlobalPos.y() - targetH - 12;
        }
        if (y < screenGeo.top() + 8) {
            y = screenGeo.top() + 8;
        }
    }

    move(x, y);
}

void RichInfoPopup::scheduleHide(int delayMs)
{
    if (isVisible()) {
        m_hideTimer.start(delayMs);
    }
}

void RichInfoPopup::cancelHide()
{
    m_hideTimer.stop();
}

void RichInfoPopup::enterEvent(QEnterEvent *event)
{
    cancelHide();
    QFrame::enterEvent(event);
}

void RichInfoPopup::leaveEvent(QEvent *event)
{
    scheduleHide(180);
    QFrame::leaveEvent(event);
}

} // namespace KateNotebook
