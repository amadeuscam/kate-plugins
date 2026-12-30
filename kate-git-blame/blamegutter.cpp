#include "blamegutter.h"

#include <KTextEditor/View>
#include <KSyntaxHighlighting/Theme>
#include <QFontMetricsF>
#include <QHelpEvent>
#include <QPainter>
#include <QToolTip>
#include <algorithm>
#include <cmath>

BlameAnnotationModel::BlameAnnotationModel(QObject *parent)
    : KTextEditor::AnnotationModel()
{
    setParent(parent);
}

void BlameAnnotationModel::setLines(const QVector<BlameLine> &lines)
{
    m_lines = lines;
    Q_EMIT reset();
}

const BlameLine *BlameAnnotationModel::lineAt(int line) const
{
    if (line < 0 || line >= m_lines.size()) {
        return nullptr;
    }
    return &m_lines.at(line);
}

QVariant BlameAnnotationModel::data(int line, Qt::ItemDataRole role) const
{
    const BlameLine *bl = lineAt(line);
    if (!bl) {
        return {};
    }

    if (static_cast<int>(role) == static_cast<int>(KTextEditor::AnnotationModel::GroupIdentifierRole)) {
        return bl->uncommitted ? QStringLiteral("UNCOMMITTED") : bl->hash;
    }

    switch (role) {
    case Qt::DisplayRole:
        if (bl->uncommitted) {
            return QStringLiteral("Uncommitted");
        }
        return QStringLiteral("%1 · %2").arg(bl->author, bl->relativeAge());
    case Qt::ToolTipRole: {
        if (bl->uncommitted) {
            return QStringLiteral("<b>Uncommitted changes</b><br/>This line has not been committed yet.");
        }
        return QStringLiteral(
                   "<b>%1</b><br/>"
                   "%2 &lt;%3&gt;<br/>"
                   "%4 (%5)<br/>"
                   "<code>%6</code>")
            .arg(bl->summary.toHtmlEscaped(),
                 bl->author.toHtmlEscaped(),
                 bl->email.toHtmlEscaped(),
                 bl->dateTime.toHtmlEscaped(),
                 bl->relativeAge().toHtmlEscaped(),
                 bl->hash.left(12));
    }
    case Qt::BackgroundRole:
        return bl->heatmapColor();
    default:
        return {};
    }
}

BlameHeatmapDelegate::BlameHeatmapDelegate(QObject *parent)
    : KTextEditor::AbstractAnnotationItemDelegate(parent)
{
}

QSize BlameHeatmapDelegate::sizeHint(const KTextEditor::StyleOptionAnnotationItem &option,
                                     KTextEditor::AnnotationModel *model,
                                     int line) const
{
    Q_UNUSED(model);
    Q_UNUSED(line);
    const int h = std::max(14, qCeil(option.contentFontMetrics.height()));
    const int w = std::clamp(qCeil(option.contentFontMetrics.horizontalAdvance(QStringLiteral("Author Name · 12mo ago"))) + 22, 165, 235);
    return QSize(w, h);
}

void BlameHeatmapDelegate::paint(QPainter *painter,
                                 const KTextEditor::StyleOptionAnnotationItem &option,
                                 KTextEditor::AnnotationModel *model,
                                 int line) const
{
    if (!painter || !model) {
        return;
    }

    auto *blameModel = qobject_cast<BlameAnnotationModel *>(model);
    const BlameLine *bl = blameModel ? blameModel->lineAt(line) : nullptr;

    QColor bgColor = option.palette.color(QPalette::Window);
    QColor fgColor = option.palette.color(QPalette::WindowText);
    if (option.view) {
        const auto theme = option.view->theme();
        const QColor iconBg(theme.editorColor(KSyntaxHighlighting::Theme::IconBorder));
        const QColor textFg(theme.textColor(KSyntaxHighlighting::Theme::Normal));
        if (iconBg.isValid()) {
            bgColor = iconBg;
        }
        if (textFg.isValid()) {
            fgColor = textFg;
        }
    }

    const QRect r = option.rect;
    painter->save();

    // Base gutter background
    painter->fillRect(r, bgColor);

    if (!bl) {
        painter->restore();
        return;
    }

    const QColor heat = bl->heatmapColor();
    const bool hovered = option.state.testFlag(QStyle::State_MouseOver);
    const bool isGroupStart = option.annotationItemGroupingPosition.testFlag(KTextEditor::StyleOptionAnnotationItem::GroupBegin)
        || option.annotationItemGroupingPosition == KTextEditor::StyleOptionAnnotationItem::InvalidGroupPosition;

    // Subtle heatmap wash on hover or very gently across the cell
    QColor wash = heat;
    wash.setAlpha(hovered ? 48 : 16);
    painter->fillRect(r.adjusted(0, 0, -4, 0), wash);

    // Crisp 3px GitLens-style age heatmap bar on the right edge of the gutter
    painter->fillRect(QRect(r.right() - 3, r.top(), 3, r.height()), heat);

    // Subtle top divider between different commit groups
    if (isGroupStart && option.wrappedLine == 0) {
        QColor sep = fgColor;
        sep.setAlpha(32);
        painter->fillRect(QRect(r.left(), r.top(), r.width() - 4, 1), sep);
    }

    // Only draw author + age on the first line of each consecutive commit group (clean GitLens style)
    if (isGroupStart && option.wrappedLine == 0) {
        QFont f = option.view ? option.view->font() : painter->font();
        if (f.pointSizeF() > 2.0) {
            f.setPointSizeF(std::max(7.5, f.pointSizeF() - 1.0));
        }
        painter->setFont(f);
        const QFontMetrics fm(f);

        const QString age = bl->uncommitted ? QStringLiteral("now") : bl->relativeAge();
        const int ageW = fm.horizontalAdvance(age) + 6;
        const QRect textArea = r.adjusted(6, 0, -8, 0);

        // Age right-aligned in slightly brighter heat-tinted color
        QColor ageColor = fgColor;
        ageColor.setAlpha(hovered ? 235 : 145);
        painter->setPen(ageColor);
        painter->drawText(QRect(textArea.right() - ageW, textArea.top(), ageW, textArea.height()),
                          Qt::AlignRight | Qt::AlignVCenter,
                          age);

        // Author left-aligned, elided cleanly
        const int availAuthor = std::max(24, textArea.width() - ageW - 6);
        const QString authorText = bl->uncommitted ? QStringLiteral("Uncommitted") : bl->author;
        const QString elided = fm.elidedText(authorText, Qt::ElideRight, availAuthor);
        QColor authorColor = fgColor;
        authorColor.setAlpha(hovered ? 255 : 195);
        painter->setPen(authorColor);
        painter->drawText(QRect(textArea.left(), textArea.top(), availAuthor, textArea.height()),
                          Qt::AlignLeft | Qt::AlignVCenter,
                          elided);
    }

    painter->restore();
}

bool BlameHeatmapDelegate::helpEvent(QHelpEvent *event,
                                     KTextEditor::View *view,
                                     const KTextEditor::StyleOptionAnnotationItem &option,
                                     KTextEditor::AnnotationModel *model,
                                     int line)
{
    if (!event || !model || event->type() != QEvent::ToolTip) {
        return false;
    }
    const QString tip = model->data(line, Qt::ToolTipRole).toString();
    if (tip.isEmpty()) {
        return false;
    }
    QToolTip::showText(event->globalPos(), tip, view, option.rect);
    return true;
}

void BlameHeatmapDelegate::hideTooltip(KTextEditor::View *view)
{
    Q_UNUSED(view);
    QToolTip::hideText();
}
