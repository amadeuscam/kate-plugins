#include "gitdelegates.h"

#include "blameparser.h"

#include <QAbstractItemView>
#include <QEvent>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHelpEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include <algorithm>

namespace {

void paintVectorChevron(QPainter *painter, const QRectF &box, bool expanded, const QColor &color)
{
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    QPen pen(color, 1.75, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter->setPen(pen);
    painter->setBrush(Qt::NoBrush);

    const qreal cx = box.center().x();
    const qreal cy = box.center().y();
    QPainterPath path;
    if (expanded) {
        // Crisp downward chevron (8x5)
        path.moveTo(cx - 4.0, cy - 2.0);
        path.lineTo(cx, cy + 2.5);
        path.lineTo(cx + 4.0, cy - 2.0);
    } else {
        // Crisp rightward chevron (5x8)
        path.moveTo(cx - 2.0, cy - 4.0);
        path.lineTo(cx + 2.5, cy);
        path.lineTo(cx - 2.0, cy + 4.0);
    }
    painter->drawPath(path);
    painter->restore();
}

} // namespace

GitFileRowDelegate::GitFileRowDelegate(bool enableStagingActions, QObject *parent)
    : QStyledItemDelegate(parent)
    , m_enableStagingActions(enableStagingActions)
{
}

void GitFileRowDelegate::setThemeColors(const QColor &fg,
                                        const QColor &bg,
                                        const QColor &panel,
                                        const QColor &border,
                                        const QColor &accent,
                                        bool isDark)
{
    m_fg = fg;
    m_bg = bg;
    m_panel = panel;
    m_border = border;
    m_accent = accent;
    m_isDark = isDark;
}

QColor GitFileRowDelegate::colorForStatus(const QString &status)
{
    if (status == QLatin1String("U") || status == QLatin1String("?")) {
        return QColor(QStringLiteral("#34d399")); // Emerald green
    }
    if (status == QLatin1String("A")) {
        return QColor(QStringLiteral("#4ade80")); // Bright green
    }
    if (status == QLatin1String("D")) {
        return QColor(QStringLiteral("#f87171")); // Coral red
    }
    if (status == QLatin1String("R") || status == QLatin1String("C")) {
        return QColor(QStringLiteral("#a78bfa")); // Violet
    }
    return QColor(QStringLiteral("#fbbf24")); // Amber for M
}

QIcon GitFileRowDelegate::iconForFile(const QString &fileName) const
{
    const QString lower = fileName.toLower();
    if (lower.endsWith(QLatin1String(".py"))) {
        const QIcon ic = QIcon::fromTheme(QStringLiteral("text-x-python"));
        if (!ic.isNull()) {
            return ic;
        }
    } else if (lower.endsWith(QLatin1String(".ipynb"))) {
        const QIcon ic = QIcon::fromTheme(QStringLiteral("application-x-ipynb+json"));
        if (!ic.isNull()) {
            return ic;
        }
    } else if (lower.endsWith(QLatin1String(".pdf"))) {
        const QIcon ic = QIcon::fromTheme(QStringLiteral("application-pdf"));
        if (!ic.isNull()) {
            return ic;
        }
    } else if (lower.endsWith(QLatin1String(".md")) || lower.endsWith(QLatin1String(".markdown"))) {
        const QIcon ic = QIcon::fromTheme(QStringLiteral("text-markdown"));
        if (!ic.isNull()) {
            return ic;
        }
    }

    const QMimeType mt = m_mimeDb.mimeTypeForFile(fileName, QMimeDatabase::MatchExtension);
    if (mt.isValid()) {
        QIcon ic = QIcon::fromTheme(mt.iconName());
        if (!ic.isNull()) {
            return ic;
        }
        ic = QIcon::fromTheme(mt.genericIconName());
        if (!ic.isNull()) {
            return ic;
        }
    }
    return QIcon::fromTheme(QStringLiteral("text-plain"));
}

QRect GitFileRowDelegate::primaryActionRect(const QRect &rowRect) const
{
    // Rightmost hover button (just left of the status pill)
    const int btnSize = 20;
    const int y = rowRect.top() + (rowRect.height() - btnSize) / 2;
    return QRect(rowRect.right() - 28 - btnSize - 4, y, btnSize, btnSize);
}

QRect GitFileRowDelegate::secondaryActionRect(const QRect &rowRect) const
{
    // Second hover button (left of primaryActionRect, for Discard on unstaged/untracked)
    const QRect p = primaryActionRect(rowRect);
    return QRect(p.left() - p.width() - 4, p.top(), p.width(), p.height());
}

QRect GitFileRowDelegate::viewDiffActionRect(const QRect &rowRect, bool staged) const
{
    // Eye button to open diff in editor tab (immediately left of the leftmost staging button)
    const QRect anchor = staged ? primaryActionRect(rowRect) : secondaryActionRect(rowRect);
    return QRect(anchor.left() - anchor.width() - 4, anchor.top(), anchor.width(), anchor.height());
}

QSize GitFileRowDelegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    const QString kind = index.data(GitLensRoles::ItemKind).toString();
    if (kind == QLatin1String("group")) {
        return QSize(option.rect.width(), std::max(28, option.fontMetrics.height() + 12));
    }
    return QSize(option.rect.width(), std::max(26, option.fontMetrics.height() + 9));
}

void GitFileRowDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    if (!painter) {
        return;
    }
    const QString kind = index.data(GitLensRoles::ItemKind).toString();
    const QRect r = option.rect;
    const bool selected = option.state.testFlag(QStyle::State_Selected);
    const bool hovered = option.state.testFlag(QStyle::State_MouseOver);

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);

    // ── Section Group Header (STAGED / CHANGES / UNTRACKED) ─────────────────
    if (kind == QLatin1String("group")) {
        const bool expanded = option.state.testFlag(QStyle::State_Open);
        QColor hdrBg = m_panel;
        hdrBg.setAlpha(m_isDark ? 190 : 210);
        painter->fillRect(r.adjusted(-100, 0, 0, 0), hdrBg);

        QColor sep = m_border;
        sep.setAlpha(140);
        painter->fillRect(QRect(r.left() - 100, r.bottom(), r.width() + 100, 1), sep);

        // Crisp vector expand/collapse chevron
        QColor chevCol = m_fg;
        chevCol.setAlpha(210);
        paintVectorChevron(painter, QRectF(r.left() + 4, r.top(), 16, r.height()), expanded, chevCol);

        QFont hf = option.font;
        hf.setBold(true);
        if (hf.pointSizeF() > 2.0) {
            hf.setPointSizeF(std::max(8.0, hf.pointSizeF() * 0.92));
        }
        hf.setLetterSpacing(QFont::AbsoluteSpacing, 0.5);
        painter->setFont(hf);

        const QString title = index.data(GitLensRoles::ItemDisplay).toString().toUpper();
        const int count = index.data(GitLensRoles::ItemCount).toInt();
        const QString badgeColKey = index.data(GitLensRoles::ItemStatus).toString();
        const QColor badgeCol = colorForStatus(badgeColKey);

        QColor titleCol = m_fg;
        titleCol.setAlpha(215);
        painter->setPen(titleCol);
        painter->drawText(r.adjusted(24, 0, -44, 0), Qt::AlignLeft | Qt::AlignVCenter, title);

        // Rounded count pill on the right
        QFont cf = option.font;
        cf.setBold(true);
        if (cf.pointSizeF() > 2.0) {
            cf.setPointSizeF(std::max(8.0, cf.pointSizeF() * 0.88));
        }
        const QFontMetrics cfm(cf);
        const QString cntTxt = QString::number(count);
        const int pw = std::max(22, cfm.horizontalAdvance(cntTxt) + 12);
        const int ph = std::min(r.height() - 8, cfm.height() + 4);
        const QRectF pillRect(r.right() - pw - 8, r.top() + (r.height() - ph) * 0.5, pw, ph);

        QColor pillBg = badgeCol;
        pillBg.setAlpha(m_isDark ? 42 : 34);
        painter->setBrush(pillBg);
        painter->setPen(QPen(badgeCol, 1.0));
        painter->drawRoundedRect(pillRect, ph * 0.5, ph * 0.5);
        painter->setFont(cf);
        painter->setPen(m_isDark ? badgeCol.lighter(135) : badgeCol.darker(145));
        painter->drawText(pillRect, Qt::AlignCenter, cntTxt);

        painter->restore();
        return;
    }

    // ── Row Background (Selection / Hover) ──────────────────────────────────
    if (selected) {
        QColor sel = m_accent;
        sel.setAlpha(m_isDark ? 46 : 36);
        painter->setPen(Qt::NoPen);
        painter->setBrush(sel);
        painter->drawRoundedRect(r.adjusted(2, 1, -4, -1), 5.0, 5.0);
        painter->fillRect(QRect(r.left() + 2, r.top() + 4, 2, r.height() - 8), m_accent);
    } else if (hovered) {
        QColor hov = m_fg;
        hov.setAlpha(m_isDark ? 18 : 14);
        painter->setPen(Qt::NoPen);
        painter->setBrush(hov);
        painter->drawRoundedRect(r.adjusted(2, 1, -4, -1), 5.0, 5.0);
    }

    // ── Compact Folder Row ──────────────────────────────────────────────────
    if (kind == QLatin1String("folder")) {
        const bool expanded = option.state.testFlag(QStyle::State_Open);
        const QString folderName = index.data(GitLensRoles::ItemDisplay).toString();
        const int count = index.data(GitLensRoles::ItemCount).toInt();

        // Crisp vector chevron arrow
        QColor chevCol = m_fg;
        chevCol.setAlpha(205);
        paintVectorChevron(painter, QRectF(r.left() + 2, r.top(), 16, r.height()), expanded, chevCol);

        const int iconSize = 15;
        const QIcon folderIcon = QIcon::fromTheme(expanded ? QStringLiteral("folder-open") : QStringLiteral("folder"));
        const int ix = r.left() + 20;
        const int iy = r.top() + (r.height() - iconSize) / 2;
        if (!folderIcon.isNull()) {
            folderIcon.paint(painter, QRect(ix, iy, iconSize, iconSize));
        }

        const int countW = 30;
        const int textLeft = ix + iconSize + 6;
        const int textAvail = std::max(20, r.right() - countW - textLeft - 6);
        QFont ff = option.font;
        ff.setWeight(QFont::Medium);
        painter->setFont(ff);
        QColor fCol = m_fg;
        fCol.setAlpha(220);
        painter->setPen(fCol);
        painter->drawText(QRect(textLeft, r.top(), textAvail, r.height()),
                          Qt::AlignLeft | Qt::AlignVCenter,
                          QFontMetrics(ff).elidedText(folderName, Qt::ElideMiddle, textAvail));

        QFont cf = option.font;
        if (cf.pointSizeF() > 2.0) {
            cf.setPointSizeF(std::max(8.0, cf.pointSizeF() * 0.90));
        }
        painter->setFont(cf);
        QColor muted = m_fg;
        muted.setAlpha(120);
        painter->setPen(muted);
        painter->drawText(QRect(r.right() - countW - 8, r.top(), countW, r.height()),
                          Qt::AlignRight | Qt::AlignVCenter,
                          QString::number(count));

        painter->restore();
        return;
    }

    // ── File Row (Changes or Commit Changed File) ───────────────────────────
    const QString fileName = index.data(GitLensRoles::ItemDisplay).toString();
    const QString subDir = index.data(GitLensRoles::ItemSubtext).toString();
    const QString status = index.data(GitLensRoles::ItemStatus).toString();
    const bool staged = index.data(GitLensRoles::ItemStaged).toBool();
    const int ins = index.data(GitLensRoles::ItemIns).toInt();
    const int del = index.data(GitLensRoles::ItemDel).toInt();
    const QColor stColor = colorForStatus(status);

    // 1. File icon
    const int iconSize = 15;
    const int ix = r.left() + 6;
    const int iy = r.top() + (r.height() - iconSize) / 2;
    iconForFile(fileName).paint(painter, QRect(ix, iy, iconSize, iconSize));

    // 2. Right-side status badge pill (U / M / A / D / R)
    int rightEdge = r.right() - 8;
    if (!status.isEmpty()) {
        QFont bf = option.font;
        bf.setBold(true);
        if (bf.pointSizeF() > 2.0) {
            bf.setPointSizeF(std::max(8.0, bf.pointSizeF() * 0.88));
        }
        const int bw = 18;
        const int bh = 16;
        const QRectF badgeR(rightEdge - bw, r.top() + (r.height() - bh) * 0.5, bw, bh);
        QColor bg = stColor;
        bg.setAlpha(m_isDark ? 42 : 34);
        painter->setBrush(bg);
        painter->setPen(QPen(stColor, 1.0));
        painter->drawRoundedRect(badgeR, 4.0, 4.0);
        painter->setFont(bf);
        painter->setPen(m_isDark ? stColor.lighter(130) : stColor.darker(145));
        painter->drawText(badgeR, Qt::AlignCenter, status);
        rightEdge = static_cast<int>(badgeR.left()) - 6;
    }

    // 3. Optional hover quick-action buttons (👁 View Diff, + Stage / - Unstage / ↶ Discard) OR +ins -del stat chips
    if (m_enableStagingActions && (hovered || selected)) {
        auto paintMiniBtn = [&](const QRect &br, const QString &glyph, const QColor &col) {
            QColor bg = col;
            bg.setAlpha(m_isDark ? 36 : 28);
            painter->setBrush(bg);
            painter->setPen(QPen(col, 1.0));
            painter->drawRoundedRect(br, 4.0, 4.0);
            QFont gf = option.font;
            gf.setBold(true);
            painter->setFont(gf);
            painter->setPen(m_isDark ? col.lighter(135) : col.darker(140));
            painter->drawText(br, Qt::AlignCenter, glyph);
        };
        auto paintEyeBtn = [&](const QRect &br, const QColor &col) {
            QColor bg = col;
            bg.setAlpha(m_isDark ? 36 : 28);
            painter->setBrush(bg);
            painter->setPen(QPen(col, 1.0));
            painter->drawRoundedRect(br, 4.0, 4.0);

            const qreal cx = br.center().x() + 0.5;
            const qreal cy = br.center().y() + 0.5;
            QPainterPath eye;
            eye.moveTo(cx - 5.6, cy);
            eye.cubicTo(cx - 3.0, cy - 3.8, cx + 3.0, cy - 3.8, cx + 5.6, cy);
            eye.cubicTo(cx + 3.0, cy + 3.8, cx - 3.0, cy + 3.8, cx - 5.6, cy);

            const QColor glyphCol = m_isDark ? col.lighter(135) : col.darker(140);
            painter->setPen(QPen(glyphCol, 1.25, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter->setBrush(Qt::NoBrush);
            painter->drawPath(eye);
            painter->setPen(Qt::NoPen);
            painter->setBrush(glyphCol);
            painter->drawEllipse(QPointF(cx, cy), 1.75, 1.75);
        };

        const QRect pBtn = primaryActionRect(r);
        const QRect eyeBtn = viewDiffActionRect(r, staged);
        if (staged) {
            paintMiniBtn(pBtn, QStringLiteral("−"), QColor(QStringLiteral("#fbbf24")));
        } else {
            paintMiniBtn(pBtn, QStringLiteral("+"), QColor(QStringLiteral("#4ade80")));
            const QRect sBtn = secondaryActionRect(r);
            paintMiniBtn(sBtn, QStringLiteral("↶"), QColor(QStringLiteral("#f87171")));
        }
        paintEyeBtn(eyeBtn, m_accent);
        rightEdge = std::min(rightEdge, eyeBtn.left() - 6);
    } else if (!m_enableStagingActions && (ins > 0 || del > 0)) {
        QFont sf = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        if (option.font.pointSizeF() > 2.0) {
            sf.setPointSizeF(std::max(8.0, option.font.pointSizeF() * 0.90));
        }
        const QFontMetrics sfm(sf);
        painter->setFont(sf);
        if (del > 0) {
            const QString dt = QStringLiteral("−%1").arg(del);
            const int dw = sfm.horizontalAdvance(dt) + 4;
            painter->setPen(QColor(QStringLiteral("#f87171")));
            painter->drawText(QRect(rightEdge - dw, r.top(), dw, r.height()), Qt::AlignRight | Qt::AlignVCenter, dt);
            rightEdge -= dw + 4;
        }
        if (ins > 0) {
            const QString it = QStringLiteral("+%1").arg(ins);
            const int iw = sfm.horizontalAdvance(it) + 4;
            painter->setPen(QColor(QStringLiteral("#4ade80")));
            painter->drawText(QRect(rightEdge - iw, r.top(), iw, r.height()), Qt::AlignRight | Qt::AlignVCenter, it);
            rightEdge -= iw + 6;
        }
    }

    // 4. Two-tone filename + optional muted relative directory
    const int textLeft = ix + iconSize + 6;
    const int availW = std::max(24, rightEdge - textLeft);

    QFont nameFont = option.font;
    if (status == QLatin1String("D")) {
        nameFont.setStrikeOut(true);
    }
    const QFontMetrics nfm(nameFont);
    const QString shownName = subDir.isEmpty() ? nfm.elidedText(fileName, Qt::ElideMiddle, availW)
                                               : nfm.elidedText(fileName, Qt::ElideRight, std::min(availW, nfm.horizontalAdvance(fileName) + 2));
    const int nameW = std::min(availW, nfm.horizontalAdvance(shownName));

    painter->setFont(nameFont);
    QColor nameCol = m_fg;
    if (status == QLatin1String("D")) {
        nameCol.setAlpha(155);
    }
    painter->setPen(nameCol);
    painter->drawText(QRect(textLeft, r.top(), nameW + 2, r.height()), Qt::AlignLeft | Qt::AlignVCenter, shownName);

    if (!subDir.isEmpty() && availW - nameW > 26) {
        QFont dirFont = option.font;
        if (dirFont.pointSizeF() > 2.0) {
            dirFont.setPointSizeF(std::max(8.0, dirFont.pointSizeF() * 0.92));
        }
        const QFontMetrics dfm(dirFont);
        const int dirLeft = textLeft + nameW + 7;
        const int dirAvail = rightEdge - dirLeft;
        if (dirAvail > 20) {
            QColor dirCol = m_fg;
            dirCol.setAlpha(115);
            painter->setFont(dirFont);
            painter->setPen(dirCol);
            painter->drawText(QRect(dirLeft, r.top(), dirAvail, r.height()),
                              Qt::AlignLeft | Qt::AlignVCenter,
                              dfm.elidedText(subDir, Qt::ElideLeft, dirAvail));
        }
    }

    painter->restore();
}

bool GitFileRowDelegate::consumeHandledClick()
{
    if (!m_handledActionClick) {
        return false;
    }
    m_handledActionClick = false;
    return true;
}

bool GitFileRowDelegate::editorEvent(QEvent *event,
                                     QAbstractItemModel *model,
                                     const QStyleOptionViewItem &option,
                                     const QModelIndex &index)
{
    if (m_enableStagingActions && event && event->type() == QEvent::MouseButtonPress) {
        m_handledActionClick = false;
    }
    if (m_enableStagingActions && event && event->type() == QEvent::MouseButtonRelease) {
        auto *me = static_cast<QMouseEvent *>(event);
        if (me->button() == Qt::LeftButton && index.data(GitLensRoles::ItemKind).toString() == QLatin1String("file")) {
            const QString rel = index.data(GitLensRoles::ItemPath).toString();
            const bool staged = index.data(GitLensRoles::ItemStaged).toBool();
            const bool untracked = index.data(GitLensRoles::ItemUntracked).toBool();
            if (!rel.isEmpty()) {
                if (viewDiffActionRect(option.rect, staged).contains(me->pos())) {
                    m_handledActionClick = true;
                    Q_EMIT viewDiffClicked(rel, staged);
                    return true;
                }
                if (primaryActionRect(option.rect).contains(me->pos())) {
                    m_handledActionClick = true;
                    if (staged) {
                        Q_EMIT unstageClicked(rel);
                    } else {
                        Q_EMIT stageClicked(rel);
                    }
                    return true;
                }
                if (!staged && secondaryActionRect(option.rect).contains(me->pos())) {
                    m_handledActionClick = true;
                    Q_EMIT discardClicked(rel, untracked);
                    return true;
                }
            }
        }
    }
    return QStyledItemDelegate::editorEvent(event, model, option, index);
}

bool GitFileRowDelegate::helpEvent(QHelpEvent *event,
                                   QAbstractItemView *view,
                                   const QStyleOptionViewItem &option,
                                   const QModelIndex &index)
{
    if (m_enableStagingActions && event && event->type() == QEvent::ToolTip
        && index.data(GitLensRoles::ItemKind).toString() == QLatin1String("file")) {
        const bool staged = index.data(GitLensRoles::ItemStaged).toBool();
        const QPoint pos = event->pos();
        if (viewDiffActionRect(option.rect, staged).contains(pos)) {
            QToolTip::showText(event->globalPos(), QStringLiteral("Open diff in editor tab"), view);
            return true;
        }
        if (primaryActionRect(option.rect).contains(pos)) {
            QToolTip::showText(event->globalPos(), staged ? QStringLiteral("Unstage file") : QStringLiteral("Stage file"), view);
            return true;
        }
        if (!staged && secondaryActionRect(option.rect).contains(pos)) {
            QToolTip::showText(event->globalPos(), QStringLiteral("Discard local changes"), view);
            return true;
        }
    }
    return QStyledItemDelegate::helpEvent(event, view, option, index);
}

// ── GitHistoryDelegate ───────────────────────────────────────────────────────

GitHistoryDelegate::GitHistoryDelegate(const QList<GitCommit> *commits, QObject *parent)
    : QStyledItemDelegate(parent)
    , m_commits(commits)
{
}

void GitHistoryDelegate::setThemeColors(const QColor &fg, const QColor &bg, const QColor &accent, bool isDark)
{
    m_fg = fg;
    m_bg = bg;
    m_accent = accent;
    m_isDark = isDark;
}

QSize GitHistoryDelegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    Q_UNUSED(index);
    return QSize(option.rect.width(), std::max(44, option.fontMetrics.height() * 2 + 12));
}

void GitHistoryDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    if (!painter || !m_commits) {
        return;
    }
    const int rowIdx = index.data(GitLensRoles::CommitIndex).toInt();
    if (rowIdx < 0 || rowIdx >= m_commits->size()) {
        return;
    }
    const GitCommit &c = m_commits->at(rowIdx);
    const QRect r = option.rect;

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);

    if (option.state.testFlag(QStyle::State_Selected)) {
        QColor sel = m_accent;
        sel.setAlpha(m_isDark ? 48 : 36);
        painter->fillRect(r, sel);
        painter->fillRect(QRect(r.left(), r.top(), 3, r.height()), m_accent);
    } else if (option.state.testFlag(QStyle::State_MouseOver)) {
        QColor hov = m_fg;
        hov.setAlpha(18);
        painter->fillRect(r, hov);
    }

    // Vertical timeline line + colored age dot
    const qreal cx = r.left() + 14.0;
    const qreal cy = r.top() + r.height() * 0.5;
    QColor lineCol = m_fg;
    lineCol.setAlpha(38);
    painter->setPen(QPen(lineCol, 1.5));
    if (rowIdx > 0) {
        painter->drawLine(QPointF(cx, r.top()), QPointF(cx, cy - 4.0));
    }
    if (rowIdx + 1 < m_commits->size()) {
        painter->drawLine(QPointF(cx, cy + 4.0), QPointF(cx, r.bottom() + 1.0));
    }
    const QColor dotCol = gitHeatmapColorForAge(c.timestamp);
    painter->setBrush(dotCol);
    painter->setPen(QPen(m_bg, 1.4));
    painter->drawEllipse(QPointF(cx, cy), 4.0, 4.0);

    const int textLeft = r.left() + 28;
    const int textRight = r.right() - 8;
    const int topH = r.height() / 2;

    // Top line: bold summary
    QFont sumFont = option.font;
    sumFont.setBold(true);
    painter->setFont(sumFont);
    painter->setPen(m_fg);
    painter->drawText(QRect(textLeft, r.top() + 3, std::max(20, textRight - textLeft), topH),
                      Qt::AlignLeft | Qt::AlignVCenter,
                      QFontMetrics(sumFont).elidedText(c.summary, Qt::ElideRight, std::max(20, textRight - textLeft)));

    // Bottom line: author · relative age (left) + short SHA pill (right)
    QFont shaFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (option.font.pointSizeF() > 2.0) {
        shaFont.setPointSizeF(std::max(8.0, option.font.pointSizeF() * 0.90));
    }
    const QFontMetrics shaFm(shaFont);
    const int shaW = shaFm.horizontalAdvance(c.shortHash) + 10;
    const int shaH = shaFm.height() + 2;
    const QRectF shaRect(textRight - shaW, r.top() + topH + (r.height() - topH - shaH) * 0.5 - 1.0, shaW, shaH);
    QColor shaBg = m_accent;
    shaBg.setAlpha(m_isDark ? 34 : 24);
    painter->setBrush(shaBg);
    painter->setPen(Qt::NoPen);
    painter->drawRoundedRect(shaRect, 3.0, 3.0);
    painter->setFont(shaFont);
    painter->setPen(m_accent);
    painter->drawText(shaRect, Qt::AlignCenter, c.shortHash);

    QFont metaFont = option.font;
    if (metaFont.pointSizeF() > 2.0) {
        metaFont.setPointSizeF(std::max(8.0, metaFont.pointSizeF() * 0.92));
    }
    QColor metaCol = m_fg;
    metaCol.setAlpha(150);
    painter->setFont(metaFont);
    painter->setPen(metaCol);
    const QString meta = QStringLiteral("%1 · %2").arg(c.author, formatGitRelativeAge(c.timestamp));
    const int metaAvail = std::max(20, static_cast<int>(shaRect.left()) - textLeft - 6);
    painter->drawText(QRect(textLeft, r.top() + topH - 1, metaAvail, r.height() - topH),
                      Qt::AlignLeft | Qt::AlignVCenter,
                      QFontMetrics(metaFont).elidedText(meta, Qt::ElideRight, metaAvail));

    QColor sep = m_fg;
    sep.setAlpha(18);
    painter->fillRect(QRect(textLeft, r.bottom(), r.width() - 28, 1), sep);

    painter->restore();
}
