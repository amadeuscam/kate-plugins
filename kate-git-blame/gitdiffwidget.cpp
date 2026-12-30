#include "gitdiffwidget.h"

#include <KSyntaxHighlighting/AbstractHighlighter>
#include <KSyntaxHighlighting/Definition>
#include <KSyntaxHighlighting/Format>
#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/State>
#include <KTextEditor/Editor>

#include <QApplication>
#include <QClipboard>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMimeDatabase>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace {

QColor blendCols(const QColor &a, const QColor &b, qreal t)
{
    const qreal k = qBound<qreal>(0.0, t, 1.0);
    return QColor::fromRgbF(a.redF() * (1.0 - k) + b.redF() * k,
                            a.greenF() * (1.0 - k) + b.greenF() * k,
                            a.blueF() * (1.0 - k) + b.blueF() * k);
}

KSyntaxHighlighting::Repository &sharedSyntaxRepo()
{
    static KSyntaxHighlighting::Repository repo;
    return repo;
}

struct SyntaxSpan {
    int start = 0;
    int length = 0;
    QColor fg;
    bool bold = false;
    bool italic = false;
};

class LineSyntaxCollector : public KSyntaxHighlighting::AbstractHighlighter {
public:
    LineSyntaxCollector(const KSyntaxHighlighting::Definition &def, const KSyntaxHighlighting::Theme &theme)
    {
        setTheme(theme);
        setDefinition(def);
    }

    QList<SyntaxSpan> highlight(const QString &line, KSyntaxHighlighting::State &state)
    {
        m_spans.clear();
        state = highlightLine(line, state);
        return m_spans;
    }

protected:
    void applyFormat(int offset, int length, const KSyntaxHighlighting::Format &format) override
    {
        if (length <= 0) {
            return;
        }
        SyntaxSpan sp;
        sp.start = offset;
        sp.length = length;
        if (format.hasTextColor(theme())) {
            sp.fg = format.textColor(theme());
        }
        sp.bold = format.isBold(theme());
        sp.italic = format.isItalic(theme());
        m_spans.append(sp);
    }

private:
    QList<SyntaxSpan> m_spans;
};

// 5 GitHub-style green/red stat squares widget
class DiffStatBlocksWidget : public QWidget {
public:
    explicit DiffStatBlocksWidget(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setFixedSize(46, 12);
    }

    void setStats(int ins, int del)
    {
        m_ins = ins;
        m_del = del;
        setVisible(ins + del > 0);
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const int total = m_ins + m_del;
        if (total <= 0) {
            return;
        }
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        int greenBlocks = qRound(5.0 * static_cast<double>(m_ins) / static_cast<double>(total));
        int redBlocks = 5 - greenBlocks;
        if (m_ins > 0 && greenBlocks == 0) {
            greenBlocks = 1;
            redBlocks = 4;
        }
        if (m_del > 0 && redBlocks == 0) {
            redBlocks = 1;
            greenBlocks = 4;
        }
        for (int i = 0; i < 5; ++i) {
            const QColor col = (i < greenBlocks) ? QColor(QStringLiteral("#22c55e")) : QColor(QStringLiteral("#ef4444"));
            p.setPen(Qt::NoPen);
            p.setBrush(col);
            p.drawRoundedRect(QRectF(i * 9 + 1, 2, 7, 8), 1.5, 1.5);
        }
    }

private:
    int m_ins = 0;
    int m_del = 0;
};

QString expandTabs(const QString &s, QList<DiffHighlightSpan> *wordSpans = nullptr, QList<SyntaxSpan> *synSpans = nullptr)
{
    if (!s.contains(QLatin1Char('\t'))) {
        return s;
    }
    QString out;
    out.reserve(s.size() + 16);
    QList<int> colMap;
    colMap.resize(s.size() + 1);
    int col = 0;
    for (int i = 0; i < s.size(); ++i) {
        colMap[i] = out.size();
        if (s.at(i) == QLatin1Char('\t')) {
            const int spaces = 4 - (col % 4);
            out.append(QString(spaces, QLatin1Char(' ')));
            col += spaces;
        } else {
            out.append(s.at(i));
            ++col;
        }
    }
    colMap[s.size()] = out.size();

    auto remap = [&](int start, int length, int &outStart, int &outLen) {
        const int a = qBound(0, start, s.size());
        const int b = qBound(a, start + length, s.size());
        outStart = colMap[a];
        outLen = colMap[b] - colMap[a];
    };

    if (wordSpans) {
        for (DiffHighlightSpan &sp : *wordSpans) {
            remap(sp.start, sp.length, sp.start, sp.length);
        }
    }
    if (synSpans) {
        for (SyntaxSpan &sp : *synSpans) {
            remap(sp.start, sp.length, sp.start, sp.length);
        }
    }
    return out;
}

QIcon makeEyeIcon(const QColor &color)
{
    QPixmap pm(32, 32);
    pm.setDevicePixelRatio(2.0);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    QPen pen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    // Crisp almond eye outline (16x16 logical)
    QPainterPath eye;
    eye.moveTo(1.5, 8.0);
    eye.cubicTo(4.0, 3.3, 12.0, 3.3, 14.5, 8.0);
    eye.cubicTo(12.0, 12.7, 4.0, 12.7, 1.5, 8.0);
    p.drawPath(eye);

    // Iris + pupil
    p.setBrush(color);
    p.setPen(Qt::NoPen);
    p.drawEllipse(QPointF(8.0, 8.0), 2.3, 2.3);
    return QIcon(pm);
}

QIcon iconForDiffPath(const QString &path)
{
    static QMimeDatabase db;
    const QString lower = path.toLower();
    if (lower.endsWith(QLatin1String(".py"))) {
        const QIcon ic = QIcon::fromTheme(QStringLiteral("text-x-python"));
        if (!ic.isNull()) {
            return ic;
        }
    }
    const QMimeType mt = db.mimeTypeForFile(QFileInfo(path).fileName(), QMimeDatabase::MatchExtension);
    if (mt.isValid()) {
        const QIcon ic = QIcon::fromTheme(mt.iconName());
        if (!ic.isNull()) {
            return ic;
        }
    }
    return QIcon::fromTheme(QStringLiteral("text-plain"));
}

} // namespace

// ── Virtualized High-DPI Syntax-Highlighted Diff Canvas ──────────────────────

class DiffCanvasWidget : public QWidget {
public:
    enum class RowType {
        FileBanner,
        HunkHeader,
        UnifiedLine,
        SplitLine,
        MessageRow,
    };

    struct VisualRow {
        RowType type = RowType::UnifiedLine;
        int y = 0;
        int height = 20;

        // FileBanner
        QString filePath;
        int fileIns = 0;
        int fileDel = 0;
        bool isNewFile = false;
        bool isDeletedFile = false;
        bool isCollapsed = false;

        // HunkHeader / MessageRow
        QString label;
        QString hunkRange;

        // UnifiedLine or SplitLine left/right
        bool hasLeft = false;
        bool hasRight = false;
        DiffLine left;
        DiffLine right;
        QList<SyntaxSpan> leftSyntax;
        QList<SyntaxSpan> rightSyntax;
    };

    explicit DiffCanvasWidget(GitDiffWidget *owner)
        : QWidget(owner)
        , m_owner(owner)
    {
        setFocusPolicy(Qt::StrongFocus);
        setMouseTracking(true);
        setContextMenuPolicy(Qt::CustomContextMenu);
        connect(this, &QWidget::customContextMenuRequested, this, [this](const QPoint &pt) {
            QMenu menu(this);
            if (m_selStartRow >= 0 && m_selEndRow >= 0) {
                menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy")), QStringLiteral("Copy Selected Lines"), this, [this]() {
                    copySelectedLines();
                });
            }
            menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy")), QStringLiteral("Copy Raw Patch"), this, [this]() {
                QApplication::clipboard()->setText(m_owner->diffText());
            });
            menu.addSeparator();
            menu.addAction(m_owner->isSplitMode() ? QStringLiteral("Switch to Unified View") : QStringLiteral("Switch to Side-by-Side Split View"),
                           this,
                           [this]() { m_owner->setSplitMode(!m_owner->isSplitMode()); });
            menu.exec(mapToGlobal(pt));
        });
    }

    void setRows(QList<VisualRow> rows, int totalHeight, int maxLineWidthPx)
    {
        m_rows = std::move(rows);
        m_totalHeight = totalHeight;
        m_maxContentWidth = maxLineWidthPx;
        m_selStartRow = -1;
        m_selEndRow = -1;
        updateGeometryForViewport();
        update();
    }

    void updateGeometryForViewport()
    {
        const int vpW = m_owner->m_scrollArea ? m_owner->m_scrollArea->viewport()->width() : 640;
        const int vpH = m_owner->m_scrollArea ? m_owner->m_scrollArea->viewport()->height() : 320;
        const int targetW = m_owner->isSplitMode() ? std::max(vpW, 320) : std::max(vpW, m_maxContentWidth);
        const int targetH = std::max(vpH, m_totalHeight + 24);
        resize(targetW, targetH);
        setMinimumSize(targetW, targetH);
    }

    void copySelectedLines() const
    {
        if (m_selStartRow < 0 || m_selEndRow < 0 || m_rows.isEmpty()) {
            return;
        }
        const int lo = qBound(0, std::min(m_selStartRow, m_selEndRow), m_rows.size() - 1);
        const int hi = qBound(0, std::max(m_selStartRow, m_selEndRow), m_rows.size() - 1);
        QStringList lines;
        for (int i = lo; i <= hi; ++i) {
            const VisualRow &r = m_rows.at(i);
            if (r.type == RowType::UnifiedLine) {
                lines.append(r.left.text);
            } else if (r.type == RowType::SplitLine) {
                if (r.hasRight) {
                    lines.append(r.right.text);
                } else if (r.hasLeft) {
                    lines.append(r.left.text);
                }
            }
        }
        if (!lines.isEmpty()) {
            QApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
        }
    }

    bool hasRowSelection() const { return m_selStartRow >= 0 && m_selEndRow >= 0; }

protected:
    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton) {
            const int row = rowAtY(static_cast<int>(event->position().y()));
            if (row >= 0 && row < m_rows.size() && m_rows.at(row).type == RowType::FileBanner) {
                const QString path = m_rows.at(row).filePath;
                m_owner->toggleFileCollapsed(path);
                event->accept();
                return;
            }
            m_dragging = (row >= 0);
            m_selStartRow = row;
            m_selEndRow = row;
            update();
        }
        QWidget::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        const int row = rowAtY(static_cast<int>(event->position().y()));
        if (!m_dragging) {
            const bool overBanner = (row >= 0 && row < m_rows.size() && m_rows.at(row).type == RowType::FileBanner);
            setCursor(overBanner ? Qt::PointingHandCursor : Qt::ArrowCursor);
        } else if (row >= 0 && row != m_selEndRow) {
            m_selEndRow = row;
            update();
        }
        QWidget::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton) {
            m_dragging = false;
        }
        QWidget::mouseReleaseEvent(event);
    }

    void paintEvent(QPaintEvent *event) override
    {
        QPainter p(this);
        p.fillRect(event->rect(), m_owner->m_bgCol);

        if (m_rows.isEmpty()) {
            return;
        }

        const int visTop = event->rect().top();
        const int visBot = event->rect().bottom();

        // Binary search first visible row
        auto it = std::lower_bound(m_rows.cbegin(), m_rows.cend(), visTop, [](const VisualRow &r, int y) {
            return r.y + r.height < y;
        });

        QFont codeFont = m_owner->m_codeFont;
        if (m_owner->m_fontDeltaPt != 0.0 && codeFont.pointSizeF() > 2.0) {
            codeFont.setPointSizeF(qBound(7.0, codeFont.pointSizeF() + m_owner->m_fontDeltaPt, 28.0));
        }
        const QFontMetricsF fm(codeFont);
        const qreal baselineOffset = (std::max(19.0, static_cast<qreal>(qCeil(fm.height()) + 5)) + fm.ascent() - fm.descent()) * 0.5;
        const int selLo = (m_selStartRow >= 0 && m_selEndRow >= 0) ? std::min(m_selStartRow, m_selEndRow) : -1;
        const int selHi = (m_selStartRow >= 0 && m_selEndRow >= 0) ? std::max(m_selStartRow, m_selEndRow) : -1;

        for (; it != m_rows.cend() && it->y <= visBot; ++it) {
            const int idx = static_cast<int>(std::distance(m_rows.cbegin(), it));
            const VisualRow &row = *it;
            const bool isSelected = (idx >= selLo && idx <= selHi);

            switch (row.type) {
            case RowType::MessageRow:
                paintMessageRow(p, row);
                break;
            case RowType::FileBanner:
                paintFileBanner(p, row);
                break;
            case RowType::HunkHeader:
                paintHunkHeader(p, row);
                break;
            case RowType::UnifiedLine:
                paintUnifiedLine(p, row, codeFont, fm, baselineOffset, isSelected);
                break;
            case RowType::SplitLine:
                paintSplitLine(p, row, codeFont, fm, baselineOffset, isSelected);
                break;
            }
        }
    }

private:
    int rowAtY(int y) const
    {
        auto it = std::lower_bound(m_rows.cbegin(), m_rows.cend(), y, [](const VisualRow &r, int py) {
            return r.y + r.height <= py;
        });
        if (it != m_rows.cend() && y >= it->y && y < it->y + it->height) {
            return static_cast<int>(std::distance(m_rows.cbegin(), it));
        }
        return -1;
    }

    void paintMessageRow(QPainter &p, const VisualRow &row) const
    {
        QColor fg = m_owner->m_fgCol;
        fg.setAlpha(170);
        p.setPen(fg);
        p.drawText(QRect(16, row.y, width() - 32, row.height), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap, row.label);
    }

    void paintFileBanner(QPainter &p, const VisualRow &row) const
    {
        const QRect r(0, row.y, width(), row.height);
        p.fillRect(r, m_owner->m_panelCol);
        p.fillRect(QRect(0, r.top(), width(), 1), m_owner->m_borderCol);
        p.fillRect(QRect(0, r.bottom(), width(), 1), m_owner->m_borderCol);

        // Crisp vector collapse/expand chevron on the left edge
        p.save();
        p.setRenderHint(QPainter::Antialiasing, true);
        QColor chevCol = m_owner->m_fgCol;
        chevCol.setAlpha(190);
        p.setPen(QPen(chevCol, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const qreal cx = 14.0;
        const qreal cy = r.top() + r.height() * 0.5;
        if (row.isCollapsed) {
            p.drawLine(QPointF(cx - 2.0, cy - 4.0), QPointF(cx + 2.5, cy));
            p.drawLine(QPointF(cx + 2.5, cy), QPointF(cx - 2.0, cy + 4.0));
        } else {
            p.drawLine(QPointF(cx - 4.0, cy - 2.0), QPointF(cx, cy + 2.5));
            p.drawLine(QPointF(cx, cy + 2.5), QPointF(cx + 4.0, cy - 2.0));
        }
        p.restore();

        const int iconSize = 16;
        iconForDiffPath(row.filePath).paint(&p, QRect(26, r.top() + (r.height() - iconSize) / 2, iconSize, iconSize));

        const QFileInfo fi(row.filePath);
        const QString name = fi.fileName();
        const QString dir = (fi.path() == QLatin1String(".")) ? QString() : fi.path();

        QFont bf = font();
        bf.setBold(true);
        const QFontMetrics bfm(bf);
        p.setFont(bf);
        p.setPen(m_owner->m_fgCol);
        const int nameX = 48;
        const int nameW = bfm.horizontalAdvance(name);
        p.drawText(QRect(nameX, r.top(), nameW + 4, r.height()), Qt::AlignLeft | Qt::AlignVCenter, name);

        if (!dir.isEmpty()) {
            QFont df = font();
            QColor muted = m_owner->m_fgCol;
            muted.setAlpha(130);
            p.setFont(df);
            p.setPen(muted);
            p.drawText(QRect(nameX + nameW + 8, r.top(), std::max(0, width() - nameX - nameW - 140), r.height()),
                       Qt::AlignLeft | Qt::AlignVCenter,
                       dir);
        }

        // Right-side +ins / -del pills
        QFont sf = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        sf.setBold(true);
        p.setFont(sf);
        const QFontMetrics sfm(sf);
        int rx = width() - 12;
        if (row.fileDel > 0) {
            const QString dt = QStringLiteral("−%1").arg(row.fileDel);
            const int dw = sfm.horizontalAdvance(dt) + 8;
            p.setPen(QColor(QStringLiteral("#f87171")));
            p.drawText(QRect(rx - dw, r.top(), dw, r.height()), Qt::AlignRight | Qt::AlignVCenter, dt);
            rx -= dw + 6;
        }
        if (row.fileIns > 0) {
            const QString it = QStringLiteral("+%1").arg(row.fileIns);
            const int iw = sfm.horizontalAdvance(it) + 8;
            p.setPen(QColor(QStringLiteral("#4ade80")));
            p.drawText(QRect(rx - iw, r.top(), iw, r.height()), Qt::AlignRight | Qt::AlignVCenter, it);
        }
    }

    void paintHunkHeader(QPainter &p, const VisualRow &row) const
    {
        const QRect r(0, row.y, width(), row.height);
        const QColor bg = m_owner->m_isDark ? QColor(30, 58, 95, 76) : QColor(219, 234, 254, 180);
        p.fillRect(r, bg);
        QColor border = m_owner->m_accentCol;
        border.setAlpha(65);
        p.fillRect(QRect(0, r.top(), width(), 1), border);
        p.fillRect(QRect(0, r.bottom(), width(), 1), border);

        p.save();
        p.setRenderHint(QPainter::Antialiasing, true);

        QFont pillFont = m_owner->m_codeFont;
        if (pillFont.pointSizeF() > 2.0) {
            pillFont.setPointSizeF(std::max(8.0, pillFont.pointSizeF() - 1.0));
        }
        pillFont.setBold(true);
        const QFontMetrics pfm(pillFont);
        const int pw = pfm.horizontalAdvance(row.hunkRange) + 14;
        const int ph = std::min(r.height() - 6, pfm.height() + 4);
        const QRectF pill(10, r.top() + (r.height() - ph) * 0.5, pw, ph);

        QColor pillBg = m_owner->m_accentCol;
        pillBg.setAlpha(m_owner->m_isDark ? 45 : 35);
        p.setBrush(pillBg);
        p.setPen(QPen(m_owner->m_accentCol, 1.0));
        p.drawRoundedRect(pill, 4.0, 4.0);
        p.setFont(pillFont);
        p.setPen(m_owner->m_isDark ? m_owner->m_accentCol.lighter(130) : m_owner->m_accentCol.darker(140));
        p.drawText(pill, Qt::AlignCenter, row.hunkRange);

        if (!row.label.isEmpty()) {
            QFont cf = m_owner->m_codeFont;
            if (cf.pointSizeF() > 2.0) {
                cf.setPointSizeF(std::max(8.0, cf.pointSizeF() - 0.5));
            }
            p.setFont(cf);
            QColor ctxCol = m_owner->m_fgCol;
            ctxCol.setAlpha(185);
            p.setPen(ctxCol);
            p.drawText(QRect(static_cast<int>(pill.right()) + 10, r.top(), width() - static_cast<int>(pill.right()) - 20, r.height()),
                       Qt::AlignLeft | Qt::AlignVCenter,
                       row.label);
        }
        p.restore();
    }

    void paintCodeRuns(QPainter &p,
                       const QString &text,
                       const QList<SyntaxSpan> &synSpans,
                       const QList<DiffHighlightSpan> &wordSpans,
                       DiffLineKind kind,
                       const QFont &codeFont,
                       const QFontMetricsF &fm,
                       int xStart,
                       int yTop,
                       int rowHeight,
                       qreal baselineOffset,
                       int clipRight,
                       int scrollOffsetX = 0) const
    {
        p.save();
        p.setClipRect(QRect(xStart, yTop, std::max(0, clipRight - xStart), rowHeight));
        const qreal drawOriginX = static_cast<qreal>(xStart - scrollOffsetX);

        // 1. Word-level (intra-line) diff highlights underneath the text
        if (!wordSpans.isEmpty()) {
            const QColor wordBg = (kind == DiffLineKind::Added)
                ? (m_owner->m_codeIsDark ? QColor(34, 197, 94, 96) : QColor(34, 197, 94, 88))
                : (m_owner->m_codeIsDark ? QColor(248, 81, 73, 108) : QColor(239, 68, 68, 84));
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setPen(Qt::NoPen);
            p.setBrush(wordBg);
            for (const DiffHighlightSpan &sp : wordSpans) {
                if (sp.start < 0 || sp.length <= 0 || sp.start >= text.size()) {
                    continue;
                }
                const int len = std::min<int>(sp.length, static_cast<int>(text.size()) - sp.start);
                const qreal sx = drawOriginX + fm.horizontalAdvance(text.left(sp.start));
                const qreal sw = std::max<qreal>(3.0, fm.horizontalAdvance(text.mid(sp.start, len)));
                p.drawRoundedRect(QRectF(sx - 0.5, yTop + 1.5, sw + 1.0, rowHeight - 3.0), 2.5, 2.5);
            }
        }

        // 2. Syntax-highlighted text runs using Kate's KSyntaxHighlighting spans
        const qreal baseY = yTop + baselineOffset;
        if (synSpans.isEmpty()) {
            p.setFont(codeFont);
            p.setPen(m_owner->m_codeFgCol);
            p.drawText(QPointF(drawOriginX, baseY), text);
        } else {
            int pos = 0;
            qreal curX = drawOriginX;
            auto drawChunk = [&](int start, int len, const QColor &col, bool bold, bool italic) {
                if (len <= 0 || start >= text.size()) {
                    return;
                }
                const QString chunk = text.mid(start, std::min<int>(len, static_cast<int>(text.size()) - start));
                QFont f = codeFont;
                if (bold) {
                    f.setBold(true);
                }
                if (italic) {
                    f.setItalic(true);
                }
                p.setFont(f);
                p.setPen(col.isValid() ? col : m_owner->m_codeFgCol);
                p.drawText(QPointF(curX, baseY), chunk);
                curX += QFontMetricsF(f).horizontalAdvance(chunk);
            };

            for (const SyntaxSpan &sp : synSpans) {
                if (sp.start > pos) {
                    drawChunk(pos, sp.start - pos, m_owner->m_codeFgCol, false, false);
                }
                const int s = std::max(pos, sp.start);
                const int e = std::min<int>(static_cast<int>(text.size()), sp.start + sp.length);
                if (e > s) {
                    drawChunk(s, e - s, sp.fg, sp.bold, sp.italic);
                    pos = e;
                }
            }
            if (pos < text.size()) {
                drawChunk(pos, text.size() - pos, m_owner->m_codeFgCol, false, false);
            }
        }
        p.restore();
    }

    QColor lineBgColor(DiffLineKind kind) const
    {
        if (kind == DiffLineKind::Added) {
            return m_owner->m_codeIsDark ? QColor(22, 163, 74, 42) : QColor(34, 197, 94, 38);
        }
        if (kind == DiffLineKind::Removed) {
            return m_owner->m_codeIsDark ? QColor(220, 38, 38, 46) : QColor(239, 68, 68, 36);
        }
        return {};
    }

    QColor gutterTintColor(DiffLineKind kind) const
    {
        if (kind == DiffLineKind::Added) {
            return m_owner->m_codeIsDark ? QColor(22, 163, 74, 62) : QColor(34, 197, 94, 58);
        }
        if (kind == DiffLineKind::Removed) {
            return m_owner->m_codeIsDark ? QColor(220, 38, 38, 66) : QColor(239, 68, 68, 54);
        }
        return {};
    }

    void paintUnifiedLine(QPainter &p,
                          const VisualRow &row,
                          const QFont &codeFont,
                          const QFontMetricsF &fm,
                          qreal baselineOffset,
                          bool selected) const
    {
        const bool showOld = m_owner->m_hasOldLines;
        const int oldW = showOld ? m_owner->m_oldNumW : 0;
        const int newW = m_owner->m_newNumW;
        const int signW = 16;
        const int gutterW = oldW + newW + 6;
        const int codeX = gutterW + signW + 4;

        // Gutter background
        p.fillRect(QRect(0, row.y, gutterW, row.height), m_owner->m_gutterCol);
        const QColor gTint = gutterTintColor(row.left.kind);
        if (gTint.isValid()) {
            p.fillRect(QRect(0, row.y, gutterW, row.height), gTint);
        }

        // Code line background
        const QColor bg = lineBgColor(row.left.kind);
        if (bg.isValid()) {
            p.fillRect(QRect(gutterW, row.y, width() - gutterW, row.height), bg);
        }
        if (selected) {
            QColor sel = m_owner->m_accentCol;
            sel.setAlpha(44);
            p.fillRect(QRect(gutterW, row.y, width() - gutterW, row.height), sel);
        }

        // Gutter right divider + 3px accent bar for +/-
        p.fillRect(QRect(gutterW - 1, row.y, 1, row.height), m_owner->m_borderCol);
        if (row.left.kind == DiffLineKind::Added) {
            p.fillRect(QRect(gutterW, row.y, 3, row.height), QColor(QStringLiteral("#22c55e")));
        } else if (row.left.kind == DiffLineKind::Removed) {
            p.fillRect(QRect(gutterW, row.y, 3, row.height), QColor(QStringLiteral("#ef4444")));
        }

        // Dynamic line numbers (compact single column for new/untracked files, tight dual column otherwise)
        QFont numFont = codeFont;
        if (numFont.pointSizeF() > 2.0) {
            numFont.setPointSizeF(std::max(8.0, numFont.pointSizeF() - 1.0));
        }
        p.setFont(numFont);
        QColor numCol = m_owner->m_fgCol;
        numCol.setAlpha(120);
        p.setPen(numCol);
        if (showOld && row.left.oldLine > 0) {
            p.drawText(QRect(2, row.y, oldW - 4, row.height), Qt::AlignRight | Qt::AlignVCenter, QString::number(row.left.oldLine));
        }
        if (row.left.newLine > 0) {
            p.drawText(QRect(oldW + 2, row.y, newW - 2, row.height), Qt::AlignRight | Qt::AlignVCenter, QString::number(row.left.newLine));
        }

        // + / - sign
        if (row.left.kind != DiffLineKind::Context) {
            QFont sf = codeFont;
            sf.setBold(true);
            p.setFont(sf);
            p.setPen(row.left.kind == DiffLineKind::Added ? QColor(QStringLiteral("#4ade80")) : QColor(QStringLiteral("#f87171")));
            p.drawText(QRect(gutterW + 4, row.y, signW - 4, row.height),
                       Qt::AlignCenter,
                       row.left.kind == DiffLineKind::Added ? QStringLiteral("+") : QStringLiteral("−"));
        }

        paintCodeRuns(p,
                      row.left.text,
                      row.leftSyntax,
                      row.left.wordHighlights,
                      row.left.kind,
                      codeFont,
                      fm,
                      codeX,
                      row.y,
                      row.height,
                      baselineOffset,
                      width() - 4);
    }

    void paintSplitHalf(QPainter &p,
                        bool hasLine,
                        const DiffLine &dl,
                        const QList<SyntaxSpan> &syn,
                        int halfX,
                        int halfW,
                        int rowY,
                        int rowH,
                        bool isRightSide,
                        const QFont &codeFont,
                        const QFontMetricsF &fm,
                        qreal baselineOffset,
                        bool selected) const
    {
        const int numW = 42;
        const int signW = 16;
        const int codeX = halfX + numW + signW + 4;

        if (!hasLine) {
            // Clean subtle diagonal-hatched alignment filler (VS Code Split Diff style)
            QColor fillerBg = m_owner->m_isDark ? QColor(255, 255, 255, 7) : QColor(0, 0, 0, 7);
            p.fillRect(QRect(halfX, rowY, halfW, rowH), fillerBg);
            p.save();
            p.setClipRect(QRect(halfX, rowY, halfW, rowH));
            QBrush hatch(m_owner->m_isDark ? QColor(255, 255, 255, 13) : QColor(0, 0, 0, 14), Qt::BDiagPattern);
            p.fillRect(QRect(halfX, rowY, halfW, rowH), hatch);
            p.restore();
            return;
        }

        // Gutter
        p.fillRect(QRect(halfX, rowY, numW, rowH), m_owner->m_gutterCol);
        const QColor gTint = gutterTintColor(dl.kind);
        if (gTint.isValid()) {
            p.fillRect(QRect(halfX, rowY, numW, rowH), gTint);
        }

        // Code area background
        const QColor bg = lineBgColor(dl.kind);
        if (bg.isValid()) {
            p.fillRect(QRect(halfX + numW, rowY, halfW - numW, rowH), bg);
        }
        if (selected) {
            QColor sel = m_owner->m_accentCol;
            sel.setAlpha(44);
            p.fillRect(QRect(halfX + numW, rowY, halfW - numW, rowH), sel);
        }

        p.fillRect(QRect(halfX + numW - 1, rowY, 1, rowH), m_owner->m_borderCol);
        if (dl.kind == DiffLineKind::Added) {
            p.fillRect(QRect(halfX + numW, rowY, 3, rowH), QColor(QStringLiteral("#22c55e")));
        } else if (dl.kind == DiffLineKind::Removed) {
            p.fillRect(QRect(halfX + numW, rowY, 3, rowH), QColor(QStringLiteral("#ef4444")));
        }

        // Line number
        QFont numFont = codeFont;
        if (numFont.pointSizeF() > 2.0) {
            numFont.setPointSizeF(std::max(8.0, numFont.pointSizeF() - 1.0));
        }
        p.setFont(numFont);
        QColor numCol = m_owner->m_fgCol;
        numCol.setAlpha(115);
        p.setPen(numCol);
        const int ln = isRightSide ? dl.newLine : dl.oldLine;
        if (ln > 0) {
            p.drawText(QRect(halfX + 2, rowY, numW - 6, rowH), Qt::AlignRight | Qt::AlignVCenter, QString::number(ln));
        }

        // +/- indicator
        if (dl.kind != DiffLineKind::Context) {
            QFont sf = codeFont;
            sf.setBold(true);
            p.setFont(sf);
            p.setPen(dl.kind == DiffLineKind::Added ? QColor(QStringLiteral("#4ade80")) : QColor(QStringLiteral("#f87171")));
            p.drawText(QRect(halfX + numW + 3, rowY, signW - 2, rowH),
                       Qt::AlignCenter,
                       dl.kind == DiffLineKind::Added ? QStringLiteral("+") : QStringLiteral("−"));
        }

        paintCodeRuns(p,
                      dl.text,
                      syn,
                      dl.wordHighlights,
                      dl.kind,
                      codeFont,
                      fm,
                      codeX,
                      rowY,
                      rowH,
                      baselineOffset,
                      halfX + halfW - 4,
                      m_owner->m_splitScrollX);
    }

    void paintSplitLine(QPainter &p,
                        const VisualRow &row,
                        const QFont &codeFont,
                        const QFontMetricsF &fm,
                        qreal baselineOffset,
                        bool selected) const
    {
        const int halfW = width() / 2;
        paintSplitHalf(p, row.hasLeft, row.left, row.leftSyntax, 0, halfW, row.y, row.height, false, codeFont, fm, baselineOffset, selected);
        paintSplitHalf(p, row.hasRight, row.right, row.rightSyntax, halfW + 1, width() - halfW - 1, row.y, row.height, true, codeFont, fm, baselineOffset, selected);
        p.fillRect(QRect(halfW, row.y, 1, row.height), m_owner->m_borderCol);
    }

    GitDiffWidget *m_owner = nullptr;
    QList<VisualRow> m_rows;
    int m_totalHeight = 0;
    int m_maxContentWidth = 640;
    bool m_dragging = false;
    int m_selStartRow = -1;
    int m_selEndRow = -1;
};

// ── GitDiffWidget ────────────────────────────────────────────────────────────

GitDiffWidget::GitDiffWidget(bool compactMode, QWidget *parent)
    : QWidget(parent)
    , m_compactMode(compactMode)
    , m_splitMode(!compactMode) // Default to Split (side-by-side) in full editor tabs, Unified in sidebar
{
    setWindowIcon(QIcon::fromTheme(QStringLiteral("vcs-diff")));
    m_codeFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (auto *ed = KTextEditor::Editor::instance()) {
        m_theme = ed->theme();
        const QFont ef = ed->font();
        if (!ef.family().isEmpty()) {
            m_codeFont = ef;
        }
    }

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ── Header Bar ───────────────────────────────────────────────────────────
    m_header = new QWidget(this);
    m_header->setObjectName(QStringLiteral("GitDiffHeader"));
    auto *hb = new QHBoxLayout(m_header);
    hb->setContentsMargins(10, 7, 10, 7);
    hb->setSpacing(8);

    m_fileIconLbl = new QLabel(m_header);
    m_fileIconLbl->setFixedSize(18, 18);
    m_fileIconLbl->setAlignment(Qt::AlignCenter);
    m_fileIconLbl->setVisible(false);
    hb->addWidget(m_fileIconLbl, 0, Qt::AlignVCenter);

    auto *titleBox = new QVBoxLayout();
    titleBox->setContentsMargins(0, 0, 0, 0);
    titleBox->setSpacing(1);

    m_titleLbl = new QLabel(QStringLiteral("Diff"), m_header);
    QFont tf = m_titleLbl->font();
    tf.setBold(true);
    m_titleLbl->setFont(tf);
    m_titleLbl->setTextInteractionFlags(Qt::TextSelectableByMouse);
    titleBox->addWidget(m_titleLbl);

    m_subtitleLbl = new QLabel(m_header);
    QFont sf = m_subtitleLbl->font();
    if (sf.pointSizeF() > 2.0) {
        sf.setPointSizeF(std::max(8.0, sf.pointSizeF() * 0.90));
    }
    m_subtitleLbl->setFont(sf);
    m_subtitleLbl->setObjectName(QStringLiteral("GitDiffSubtitle"));
    m_subtitleLbl->setTextInteractionFlags(Qt::TextSelectableByMouse);
    titleBox->addWidget(m_subtitleLbl);
    hb->addLayout(titleBox, 1);

    // Stat badges (+147 -34, plus 5 stat squares in full-tab mode only)
    m_statInsLbl = new QLabel(m_header);
    m_statInsLbl->setObjectName(QStringLiteral("GitStatIns"));
    m_statInsLbl->setVisible(false);
    hb->addWidget(m_statInsLbl);

    m_statDelLbl = new QLabel(m_header);
    m_statDelLbl->setObjectName(QStringLiteral("GitStatDel"));
    m_statDelLbl->setVisible(false);
    hb->addWidget(m_statDelLbl);

    if (!m_compactMode) {
        auto *blocks = new DiffStatBlocksWidget(m_header);
        blocks->setVisible(false);
        m_statBlocks = blocks;
        hb->addWidget(m_statBlocks);
    }

    // Unified / Split toggle buttons (full tab only — sidebar mini-diff stays clean Unified with pop-out button)
    m_unifiedBtn = new QToolButton(m_header);
    m_unifiedBtn->setAutoRaise(true);
    m_unifiedBtn->setCheckable(true);
    m_unifiedBtn->setChecked(!m_splitMode);
    m_unifiedBtn->setText(QStringLiteral("Unified"));
    m_unifiedBtn->setToolTip(QStringLiteral("Unified inline diff"));
    connect(m_unifiedBtn, &QToolButton::clicked, this, [this]() { setSplitMode(false); });

    m_splitBtn = new QToolButton(m_header);
    m_splitBtn->setAutoRaise(true);
    m_splitBtn->setCheckable(true);
    m_splitBtn->setChecked(m_splitMode);
    m_splitBtn->setText(QStringLiteral("Split"));
    m_splitBtn->setToolTip(QStringLiteral("Side-by-side split diff"));
    connect(m_splitBtn, &QToolButton::clicked, this, [this]() { setSplitMode(true); });

    if (!m_compactMode) {
        hb->addWidget(m_unifiedBtn);
        hb->addWidget(m_splitBtn);
    } else {
        m_unifiedBtn->hide();
        m_splitBtn->hide();
    }

    // Collapse / Expand all file banners (shown on multi-file diffs)
    m_collapseFilesBtn = new QToolButton(m_header);
    m_collapseFilesBtn->setAutoRaise(true);
    m_collapseFilesBtn->setIcon(QIcon::fromTheme(QStringLiteral("collapse-all")));
    m_collapseFilesBtn->setToolTip(QStringLiteral("Collapse all files in diff"));
    m_collapseFilesBtn->setCursor(Qt::PointingHandCursor);
    m_collapseFilesBtn->setVisible(false);
    connect(m_collapseFilesBtn, &QToolButton::clicked, this, &GitDiffWidget::toggleCollapseAllFiles);
    hb->addWidget(m_collapseFilesBtn);

    // Hunk navigation (↑ 1/3 ↓)
    m_prevHunkBtn = new QToolButton(m_header);
    m_prevHunkBtn->setAutoRaise(true);
    m_prevHunkBtn->setIcon(QIcon::fromTheme(QStringLiteral("go-up")));
    m_prevHunkBtn->setToolTip(QStringLiteral("Previous change hunk (Alt+Up)"));
    connect(m_prevHunkBtn, &QToolButton::clicked, this, [this]() {
        if (!m_hunkRowY.isEmpty()) {
            jumpToHunk((m_currentHunk <= 0) ? (m_hunkRowY.size() - 1) : (m_currentHunk - 1));
        }
    });
    hb->addWidget(m_prevHunkBtn);

    m_hunkCountLbl = new QLabel(m_header);
    m_hunkCountLbl->setVisible(false);
    hb->addWidget(m_hunkCountLbl);

    m_nextHunkBtn = new QToolButton(m_header);
    m_nextHunkBtn->setAutoRaise(true);
    m_nextHunkBtn->setIcon(QIcon::fromTheme(QStringLiteral("go-down")));
    m_nextHunkBtn->setToolTip(QStringLiteral("Next change hunk (Alt+Down)"));
    connect(m_nextHunkBtn, &QToolButton::clicked, this, [this]() {
        if (!m_hunkRowY.isEmpty()) {
            jumpToHunk((m_currentHunk + 1) % m_hunkRowY.size());
        }
    });
    hb->addWidget(m_nextHunkBtn);

    // Copy SHA pill
    m_copyShaBtn = new QToolButton(m_header);
    m_copyShaBtn->setObjectName(QStringLiteral("GitDiffShaBtn"));
    m_copyShaBtn->setAutoRaise(true);
    m_copyShaBtn->setIcon(QIcon::fromTheme(QStringLiteral("edit-copy")));
    m_copyShaBtn->setText(QStringLiteral("SHA"));
    m_copyShaBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_copyShaBtn->setToolTip(QStringLiteral("Copy commit SHA"));
    m_copyShaBtn->setVisible(false);
    connect(m_copyShaBtn, &QToolButton::clicked, this, [this]() {
        if (!m_commitHash.isEmpty()) {
            QApplication::clipboard()->setText(m_commitHash);
            m_copyShaBtn->setText(QStringLiteral("Copied"));
            QTimer::singleShot(1400, this, [this]() {
                if (m_copyShaBtn) {
                    m_copyShaBtn->setText(m_commitHash.left(7));
                }
            });
        }
    });
    hb->addWidget(m_copyShaBtn);

    if (m_compactMode) {
        m_openTabBtn = new QToolButton(m_header);
        m_openTabBtn->setObjectName(QStringLiteral("GitDiffViewBtn"));
        m_openTabBtn->setAutoRaise(false);
        m_openTabBtn->setIcon(makeEyeIcon(m_fgCol));
        m_openTabBtn->setIconSize(QSize(16, 16));
        m_openTabBtn->setFixedSize(26, 26);
        m_openTabBtn->setCursor(Qt::PointingHandCursor);
        m_openTabBtn->setToolTip(QStringLiteral("View full diff in editor tab (Side-by-Side / Unified)"));
        connect(m_openTabBtn, &QToolButton::clicked, this, [this]() {
            Q_EMIT openInFullTabRequested(m_title, m_subtitle, m_rawDiffText, m_commitHash);
        });
        hb->addWidget(m_openTabBtn);
    }

    root->addWidget(m_header);

    // ── Scrollable Diff Canvas ───────────────────────────────────────────────
    m_scrollArea = new QScrollArea(this);
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    m_scrollArea->setWidgetResizable(false);
    m_scrollArea->viewport()->installEventFilter(this);

    m_canvas = new DiffCanvasWidget(this);
    m_scrollArea->setWidget(m_canvas);
    root->addWidget(m_scrollArea, 1);

    // Synchronized per-pane horizontal scrollbar for Side-by-Side Split mode
    m_splitHScrollBar = new QScrollBar(Qt::Horizontal, this);
    m_splitHScrollBar->setVisible(false);
    connect(m_splitHScrollBar, &QScrollBar::valueChanged, this, [this](int val) {
        m_splitScrollX = std::max(0, val);
        if (m_canvas) {
            m_canvas->update();
        }
    });
    root->addWidget(m_splitHScrollBar);

    if (m_theme.isValid()) {
        applyTheme(m_theme);
    } else {
        applyStylesheet();
    }
    clearDiff();
}

void GitDiffWidget::setDiffContent(const QString &title,
                                   const QString &subtitle,
                                   const QString &diffText,
                                   const QString &commitHash)
{
    m_title = title;
    m_subtitle = subtitle;
    m_commitHash = commitHash;
    m_rawDiffText = diffText;
    m_placeholder.clear();

    setWindowTitle(title);
    m_titleLbl->setText(title);
    m_subtitleLbl->setText(subtitle);
    m_subtitleLbl->setVisible(!subtitle.isEmpty());

    m_copyShaBtn->setVisible(!commitHash.isEmpty());
    if (!commitHash.isEmpty()) {
        m_copyShaBtn->setText(commitHash.left(7));
    }
    if (m_openTabBtn) {
        m_openTabBtn->setEnabled(!diffText.isEmpty());
    }

    m_files = GitDiffParser::parse(diffText);
    m_collapsedFiles.clear();
    if (m_files.size() > 1) {
        for (const DiffFile &f : m_files) {
            m_collapsedFiles.insert(f.displayPath);
        }
    }
    m_splitScrollX = 0;
    if (m_splitHScrollBar) {
        m_splitHScrollBar->setValue(0);
    }
    m_totalIns = 0;
    m_totalDel = 0;
    for (const DiffFile &f : m_files) {
        m_totalIns += f.insertions;
        m_totalDel += f.deletions;
    }

    if (m_fileIconLbl) {
        const QString iconPath = !m_files.isEmpty() ? m_files.first().displayPath : subtitle;
        if (!iconPath.isEmpty()) {
            m_fileIconLbl->setPixmap(iconForDiffPath(iconPath).pixmap(16, 16));
            m_fileIconLbl->setVisible(true);
        } else {
            m_fileIconLbl->setVisible(false);
        }
    }

    updateStatBadges();
    rebuildVisualRows();
    m_scrollArea->verticalScrollBar()->setValue(0);
    m_scrollArea->horizontalScrollBar()->setValue(0);
}

void GitDiffWidget::setCommitDetails(const GitCommitDetails &details, const QString &focusedFile)
{
    m_focusedFile = focusedFile;
    if (!details.valid) {
        clearDiff(details.error.isEmpty() ? QStringLiteral("Unable to load commit details.") : details.error);
        return;
    }

    const QString title = focusedFile.isEmpty()
        ? QStringLiteral("%1 — %2").arg(details.commit.shortHash, details.commit.summary)
        : QStringLiteral("%1 @ %2").arg(focusedFile, details.commit.shortHash);

    const QString subtitle = QStringLiteral("%1 · %2 · %3 %4")
                                 .arg(details.commit.author, details.commit.dateTime)
                                 .arg(details.files.size())
                                 .arg(details.files.size() == 1 ? QStringLiteral("file") : QStringLiteral("files"));

    setDiffContent(title, subtitle, details.diffText, details.commit.hash);
}

void GitDiffWidget::clearDiff(const QString &placeholder)
{
    m_title = QStringLiteral("Diff");
    m_subtitle.clear();
    m_commitHash.clear();
    m_rawDiffText.clear();
    m_placeholder = placeholder;
    m_files.clear();
    m_collapsedFiles.clear();
    m_totalIns = 0;
    m_totalDel = 0;
    m_hunkRowY.clear();
    m_currentHunk = -1;

    m_titleLbl->setText(QStringLiteral("Diff"));
    m_subtitleLbl->clear();
    m_subtitleLbl->setVisible(false);
    if (m_fileIconLbl) {
        m_fileIconLbl->setVisible(false);
    }
    m_copyShaBtn->setVisible(false);
    if (m_openTabBtn) {
        m_openTabBtn->setEnabled(false);
    }
    updateStatBadges();
    rebuildVisualRows();
}

void GitDiffWidget::setSplitMode(bool split)
{
    if (m_splitMode == split) {
        return;
    }
    m_splitMode = split;
    if (m_unifiedBtn) {
        m_unifiedBtn->setChecked(!split);
    }
    if (m_splitBtn) {
        m_splitBtn->setChecked(split);
    }
    rebuildVisualRows();
}

void GitDiffWidget::updateStatBadges()
{
    m_statInsLbl->setVisible(m_totalIns > 0);
    m_statInsLbl->setText(QStringLiteral("+%1").arg(m_totalIns));
    m_statDelLbl->setVisible(m_totalDel > 0);
    m_statDelLbl->setText(QStringLiteral("−%1").arg(m_totalDel));
    if (m_statBlocks) {
        if (auto *blocks = static_cast<DiffStatBlocksWidget *>(m_statBlocks)) {
            blocks->setStats(m_totalIns, m_totalDel);
        }
    }
}

void GitDiffWidget::updateHunkCounter()
{
    const bool hasHunks = !m_hunkRowY.isEmpty();
    m_prevHunkBtn->setEnabled(hasHunks);
    m_nextHunkBtn->setEnabled(hasHunks);
    m_hunkCountLbl->setVisible(hasHunks);
    if (hasHunks) {
        const int shown = (m_currentHunk >= 0) ? (m_currentHunk + 1) : 1;
        m_hunkCountLbl->setText(QStringLiteral("%1/%2").arg(shown).arg(m_hunkRowY.size()));
    }
}

void GitDiffWidget::jumpToHunk(int hunkIdx)
{
    if (hunkIdx < 0 || hunkIdx >= m_hunkRowY.size()) {
        return;
    }
    m_currentHunk = hunkIdx;
    updateHunkCounter();
    m_scrollArea->verticalScrollBar()->setValue(std::max(0, m_hunkRowY.at(hunkIdx) - 12));
}

void GitDiffWidget::rebuildVisualRows()
{
    QList<DiffCanvasWidget::VisualRow> rows;
    m_hunkRowY.clear();
    m_currentHunk = -1;

    const QFont effectiveCodeFont = m_codeFont;
    QFont resolvedFont = effectiveCodeFont;
    if (m_fontDeltaPt != 0.0 && resolvedFont.pointSizeF() > 2.0) {
        resolvedFont.setPointSizeF(qBound(7.0, resolvedFont.pointSizeF() + m_fontDeltaPt, 28.0));
    }
    const QFontMetricsF fm(resolvedFont);
    const int codeRowH = std::max(19, qCeil(fm.height()) + 5);
    const int hunkRowH = 26;
    const int fileRowH = 34;

    // Measure actual max line numbers to keep gutter compact (single column if new/untracked file)
    int maxOld = 0;
    int maxNew = 0;
    for (const DiffFile &f : m_files) {
        for (const DiffHunk &h : f.hunks) {
            for (const DiffLine &dl : h.lines) {
                if (dl.oldLine > maxOld) {
                    maxOld = dl.oldLine;
                }
                if (dl.newLine > maxNew) {
                    maxNew = dl.newLine;
                }
            }
        }
    }
    m_hasOldLines = (maxOld > 0);
    QFont numFont = resolvedFont;
    if (numFont.pointSizeF() > 2.0) {
        numFont.setPointSizeF(std::max(8.0, numFont.pointSizeF() - 1.0));
    }
    const QFontMetrics nfm(numFont);
    const int oldDigits = std::max(2, static_cast<int>(QString::number(std::max(1, maxOld)).size()));
    const int newDigits = std::max(2, static_cast<int>(QString::number(std::max(1, maxNew)).size()));
    m_oldNumW = m_hasOldLines ? (nfm.horizontalAdvance(QString(oldDigits, QLatin1Char('9'))) + 10) : 0;
    m_newNumW = nfm.horizontalAdvance(QString(newDigits, QLatin1Char('9'))) + 10;

    int y = 4;
    int maxWidthPx = 640;
    m_maxSplitCodePx = 0;

    if (m_files.isEmpty()) {
        DiffCanvasWidget::VisualRow msg;
        msg.type = DiffCanvasWidget::RowType::MessageRow;
        msg.y = 14;
        msg.height = 80;
        msg.label = !m_rawDiffText.isEmpty() ? m_rawDiffText : m_placeholder;
        rows.append(msg);
        m_canvas->setRows(std::move(rows), 120, maxWidthPx);
        updateHunkCounter();
        return;
    }

    auto &repo = sharedSyntaxRepo();
    const bool showFileBanners = (m_files.size() > 1) || m_files.first().isBinary;

    for (const DiffFile &file : m_files) {
        const bool collapsed = showFileBanners && m_collapsedFiles.contains(file.displayPath);
        if (showFileBanners) {
            if (y > 4) {
                y += collapsed ? 2 : 10;
            }
            DiffCanvasWidget::VisualRow fb;
            fb.type = DiffCanvasWidget::RowType::FileBanner;
            fb.y = y;
            fb.height = fileRowH;
            fb.filePath = file.displayPath;
            fb.fileIns = file.insertions;
            fb.fileDel = file.deletions;
            fb.isNewFile = file.isNewFile;
            fb.isDeletedFile = file.isDeletedFile;
            fb.isCollapsed = collapsed;
            rows.append(std::move(fb));
            y += fileRowH;
        }

        if (collapsed) {
            continue;
        }

        if (file.isBinary) {
            DiffCanvasWidget::VisualRow bm;
            bm.type = DiffCanvasWidget::RowType::MessageRow;
            bm.y = y;
            bm.height = 30;
            bm.label = QStringLiteral("Binary file changed (%1)").arg(file.displayPath);
            rows.append(std::move(bm));
            y += 30;
            continue;
        }

        const KSyntaxHighlighting::Definition def = repo.definitionForFileName(file.displayPath);
        const bool useSyntax = def.isValid() && m_theme.isValid();
        std::unique_ptr<LineSyntaxCollector> oldHl;
        std::unique_ptr<LineSyntaxCollector> newHl;
        if (useSyntax) {
            oldHl = std::make_unique<LineSyntaxCollector>(def, m_theme);
            newHl = std::make_unique<LineSyntaxCollector>(def, m_theme);
        }

        for (const DiffHunk &hunk : file.hunks) {
            if (y > 0) {
                y += 6;
            }
            m_hunkRowY.append(y);

            DiffCanvasWidget::VisualRow hr;
            hr.type = DiffCanvasWidget::RowType::HunkHeader;
            hr.y = y;
            hr.height = hunkRowH;
            hr.hunkRange = QStringLiteral("L%1 → L%2").arg(hunk.oldStart).arg(hunk.newStart);
            hr.label = hunk.headerText;
            rows.append(std::move(hr));
            y += hunkRowH;

            KSyntaxHighlighting::State oldState;
            KSyntaxHighlighting::State newState;

            if (!m_splitMode) {
                for (const DiffLine &dl : hunk.lines) {
                    DiffCanvasWidget::VisualRow vr;
                    vr.type = DiffCanvasWidget::RowType::UnifiedLine;
                    vr.y = y;
                    vr.height = codeRowH;
                    vr.hasLeft = true;
                    vr.left = dl;

                    if (useSyntax) {
                        if (dl.kind == DiffLineKind::Removed) {
                            vr.leftSyntax = oldHl->highlight(dl.text, oldState);
                        } else if (dl.kind == DiffLineKind::Added) {
                            vr.leftSyntax = newHl->highlight(dl.text, newState);
                        } else {
                            // Context line advances both states cleanly
                            (void)oldHl->highlight(dl.text, oldState);
                            vr.leftSyntax = newHl->highlight(dl.text, newState);
                        }
                    }
                    vr.left.text = expandTabs(vr.left.text, &vr.left.wordHighlights, &vr.leftSyntax);
                    const int gutterTotal = (m_hasOldLines ? m_oldNumW : 0) + m_newNumW + 32;
                    const int lineW = gutterTotal + qCeil(fm.horizontalAdvance(vr.left.text)) + 24;
                    maxWidthPx = std::max(maxWidthPx, lineW);
                    rows.append(std::move(vr));
                    y += codeRowH;
                }
            } else {
                const QList<SplitDiffRow> splitRows = GitDiffParser::buildSplitRows(hunk);
                for (const SplitDiffRow &sr : splitRows) {
                    DiffCanvasWidget::VisualRow vr;
                    vr.type = DiffCanvasWidget::RowType::SplitLine;
                    vr.y = y;
                    vr.height = codeRowH;
                    vr.hasLeft = sr.hasLeft;
                    vr.hasRight = sr.hasRight;
                    vr.left = sr.left;
                    vr.right = sr.right;

                    if (useSyntax) {
                        if (vr.hasLeft) {
                            vr.leftSyntax = oldHl->highlight(vr.left.text, oldState);
                        }
                        if (vr.hasRight) {
                            vr.rightSyntax = newHl->highlight(vr.right.text, newState);
                        }
                    }
                    if (vr.hasLeft) {
                        vr.left.text = expandTabs(vr.left.text, &vr.left.wordHighlights, &vr.leftSyntax);
                        m_maxSplitCodePx = std::max(m_maxSplitCodePx, qCeil(fm.horizontalAdvance(vr.left.text)));
                    }
                    if (vr.hasRight) {
                        vr.right.text = expandTabs(vr.right.text, &vr.right.wordHighlights, &vr.rightSyntax);
                        m_maxSplitCodePx = std::max(m_maxSplitCodePx, qCeil(fm.horizontalAdvance(vr.right.text)));
                    }
                    rows.append(std::move(vr));
                    y += codeRowH;
                }
            }
        }
    }

    if (!m_hunkRowY.isEmpty()) {
        m_currentHunk = 0;
    }
    m_canvas->setRows(std::move(rows), y, maxWidthPx);
    updateHunkCounter();
    updateCollapseAllButton();
    updateSplitHScrollBar();
}

void GitDiffWidget::updateSplitHScrollBar()
{
    if (!m_splitHScrollBar || !m_scrollArea) {
        return;
    }
    if (!m_splitMode || m_files.isEmpty()) {
        m_splitScrollX = 0;
        m_splitHScrollBar->setVisible(false);
        return;
    }
    const int vpW = std::max(200, m_scrollArea->viewport()->width());
    const int halfCodeW = std::max(80, vpW / 2 - 66); // numW(42) + signW(16) + margins(8)
    const int maxScroll = std::max(0, m_maxSplitCodePx + 24 - halfCodeW);
    m_splitHScrollBar->setRange(0, maxScroll);
    m_splitHScrollBar->setPageStep(halfCodeW);
    m_splitHScrollBar->setSingleStep(28);
    m_splitHScrollBar->setVisible(maxScroll > 0);
    if (m_splitScrollX > maxScroll) {
        m_splitScrollX = maxScroll;
        m_splitHScrollBar->setValue(maxScroll);
    }
}

void GitDiffWidget::toggleFileCollapsed(const QString &filePath)
{
    if (filePath.isEmpty()) {
        return;
    }
    if (m_collapsedFiles.contains(filePath)) {
        m_collapsedFiles.remove(filePath);
    } else {
        m_collapsedFiles.insert(filePath);
    }
    rebuildVisualRows();
}

void GitDiffWidget::toggleCollapseAllFiles()
{
    if (m_files.size() <= 1) {
        return;
    }
    const bool allCollapsed = (m_collapsedFiles.size() >= m_files.size());
    m_collapsedFiles.clear();
    if (!allCollapsed) {
        for (const DiffFile &f : m_files) {
            m_collapsedFiles.insert(f.displayPath);
        }
    }
    rebuildVisualRows();
}

void GitDiffWidget::updateCollapseAllButton()
{
    if (!m_collapseFilesBtn) {
        return;
    }
    const bool multiFile = (m_files.size() > 1);
    m_collapseFilesBtn->setVisible(multiFile);
    if (!multiFile) {
        return;
    }
    const bool allCollapsed = (m_collapsedFiles.size() >= m_files.size());
    m_collapseFilesBtn->setIcon(QIcon::fromTheme(allCollapsed ? QStringLiteral("expand-all") : QStringLiteral("collapse-all")));
    m_collapseFilesBtn->setToolTip(allCollapsed ? QStringLiteral("Expand all %1 files").arg(m_files.size())
                                                : QStringLiteral("Collapse all %1 files").arg(m_files.size()));
}

void GitDiffWidget::setEditorFont(const QFont &font)
{
    if (font.family().isEmpty()) {
        return;
    }
    if (m_codeFont != font) {
        m_codeFont = font;
        rebuildVisualRows();
    }
}

void GitDiffWidget::refreshChromeAndFont()
{
    if (auto *ed = KTextEditor::Editor::instance()) {
        const QFont ef = ed->font();
        if (!ef.family().isEmpty()) {
            m_codeFont = ef;
        }
        if (ed->theme().isValid()) {
            m_theme = ed->theme();
        }
    }
    applyTheme(m_theme);
}

void GitDiffWidget::applyTheme(const KSyntaxHighlighting::Theme &theme)
{
    if (theme.isValid()) {
        m_theme = theme;
    }
    if (auto *ed = KTextEditor::Editor::instance()) {
        const QFont ef = ed->font();
        if (!ef.family().isEmpty()) {
            m_codeFont = ef;
        }
    }

    // UI chrome (header, buttons, borders) uses Kate's native QPalette (BreezeDark / window scheme),
    // while ONLY the code canvas uses the active editor syntax theme's background, gutter, and syntax colors.
    const QPalette pal = QApplication::palette();
    const QColor winBg = pal.color(QPalette::Window);
    const QColor baseBg = pal.color(QPalette::Base);
    const QColor midCol = pal.color(QPalette::Mid);
    const QColor txtCol = pal.color(QPalette::WindowText);
    const QColor hiCol = pal.color(QPalette::Highlight);

    m_isDark = winBg.lightness() < 128;
    m_panelCol = winBg.isValid() ? winBg : m_panelCol;
    m_fgCol = txtCol.isValid() ? txtCol : m_fgCol;
    m_borderCol = midCol.isValid() ? blendCols(m_panelCol, midCol, 0.72) : blendCols(m_panelCol, m_fgCol, 0.16);
    m_accentCol = hiCol.isValid() ? hiCol : m_accentCol;

    // Code canvas follows the active editor theme
    const QColor edBg = m_theme.isValid() ? QColor(m_theme.editorColor(KSyntaxHighlighting::Theme::BackgroundColor)) : QColor();
    const QColor edIcon = m_theme.isValid() ? QColor(m_theme.editorColor(KSyntaxHighlighting::Theme::IconBorder)) : QColor();
    const QColor edFg = m_theme.isValid() ? QColor(m_theme.textColor(KSyntaxHighlighting::Theme::Normal)) : QColor();
    m_bgCol = edBg.isValid() ? edBg : (baseBg.isValid() ? baseBg : winBg);
    m_codeIsDark = m_bgCol.lightness() < 128;
    m_gutterCol = (edIcon.isValid() && edIcon != m_bgCol)
        ? edIcon
        : blendCols(m_bgCol, m_codeIsDark ? QColor(Qt::white) : QColor(Qt::black), 0.04);
    m_codeFgCol = edFg.isValid() ? edFg : m_fgCol;

    applyStylesheet();
    if (m_openTabBtn) {
        m_openTabBtn->setIcon(makeEyeIcon(m_fgCol));
    }
    rebuildVisualRows();
}

void GitDiffWidget::applyStylesheet()
{
    const QString scrollThumb = m_isDark ? QStringLiteral("rgba(148,163,184,0.42)") : QStringLiteral("rgba(71,85,105,0.38)");
    const QString scrollHover = m_isDark ? QStringLiteral("rgba(148,163,184,0.68)") : QStringLiteral("rgba(71,85,105,0.62)");

    setStyleSheet(QStringLiteral(
                      "#GitDiffHeader { background-color: %1; border-bottom: 1px solid %2; color: %3; }"
                      "#GitDiffHeader QLabel { color: %3; background: transparent; }"
                      "#GitDiffHeader QLabel#GitDiffSubtitle { color: rgba(%11,%12,%13,0.62); }"
                      "#GitStatIns { color: #4ade80; font-weight: 700; background-color: rgba(34,197,94,0.16); border-radius: 4px; padding: 1px 6px; }"
                      "#GitStatDel { color: #f87171; font-weight: 700; background-color: rgba(239,68,68,0.16); border-radius: 4px; padding: 1px 6px; }"
                      "#GitDiffShaBtn { background-color: rgba(%5,%6,%7,0.18); color: %4; border: 1px solid rgba(%5,%6,%7,0.40); border-radius: 5px; padding: 2px 7px; font-weight: 600; }"
                      "#GitDiffHeader QToolButton#GitDiffViewBtn { background-color: rgba(%5,%6,%7,0.16); border: 1px solid rgba(%5,%6,%7,0.42); border-radius: 5px; padding: 3px; }"
                      "#GitDiffHeader QToolButton#GitDiffViewBtn:hover { background-color: rgba(%5,%6,%7,0.30); border-color: %4; }"
                      "#GitDiffHeader QToolButton { color: %3; border: 1px solid transparent; border-radius: 5px; padding: 2px 5px; }"
                      "#GitDiffHeader QToolButton:hover { background-color: rgba(128,128,128,0.18); border-color: %2; }"
                      "#GitDiffHeader QToolButton:checked { background-color: rgba(%5,%6,%7,0.24); color: %4; border-color: %4; font-weight: 600; }"
                      "QScrollArea { background-color: %8; }"
                      "QScrollBar:vertical { background: %1; width: 14px; margin: 0px; border-left: 1px solid %2; }"
                      "QScrollBar::handle:vertical { background: %9; border-radius: 5px; min-height: 32px; margin: 3px 2px; }"
                      "QScrollBar::handle:vertical:hover { background: %10; }"
                      "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }"
                      "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: none; }"
                      "QScrollBar:horizontal { background: %1; height: 15px; margin: 0px; border-top: 1px solid %2; }"
                      "QScrollBar::handle:horizontal { background: %9; border-radius: 5px; min-width: 40px; margin: 2px 4px; }"
                      "QScrollBar::handle:horizontal:hover { background: %10; }"
                      "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0px; }"
                      "QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: none; }")
                      .arg(m_panelCol.name(),
                           m_borderCol.name(),
                           m_fgCol.name(),
                           m_accentCol.name(),
                           QString::number(m_accentCol.red()),
                           QString::number(m_accentCol.green()),
                           QString::number(m_accentCol.blue()),
                           m_bgCol.name(),
                           scrollThumb,
                           scrollHover,
                           QString::number(m_fgCol.red()),
                           QString::number(m_fgCol.green()),
                           QString::number(m_fgCol.blue())));
}

void GitDiffWidget::keyPressEvent(QKeyEvent *event)
{
    if (event->matches(QKeySequence::Copy) && m_canvas && m_canvas->hasRowSelection()) {
        m_canvas->copySelectedLines();
        event->accept();
        return;
    }
    if (event->modifiers() == Qt::AltModifier && !m_hunkRowY.isEmpty()) {
        if (event->key() == Qt::Key_Down) {
            jumpToHunk((m_currentHunk + 1) % m_hunkRowY.size());
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Up) {
            jumpToHunk((m_currentHunk <= 0) ? (m_hunkRowY.size() - 1) : (m_currentHunk - 1));
            event->accept();
            return;
        }
    }
    if (event->modifiers() == Qt::ControlModifier) {
        if (event->key() == Qt::Key_Plus || event->key() == Qt::Key_Equal) {
            m_fontDeltaPt = qBound(-6.0, m_fontDeltaPt + 1.0, 12.0);
            rebuildVisualRows();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Minus) {
            m_fontDeltaPt = qBound(-6.0, m_fontDeltaPt - 1.0, 12.0);
            rebuildVisualRows();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_0) {
            m_fontDeltaPt = 0.0;
            rebuildVisualRows();
            event->accept();
            return;
        }
    }
    QWidget::keyPressEvent(event);
}

bool GitDiffWidget::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_scrollArea->viewport()) {
        if (event->type() == QEvent::Resize && m_canvas) {
            m_canvas->updateGeometryForViewport();
            updateSplitHScrollBar();
        } else if (event->type() == QEvent::Wheel) {
            auto *we = static_cast<QWheelEvent *>(event);
            if (we->modifiers() & Qt::ControlModifier) {
                const int dy = we->angleDelta().y();
                if (dy != 0) {
                    m_fontDeltaPt = qBound(-6.0, m_fontDeltaPt + (dy > 0 ? 1.0 : -1.0), 12.0);
                    rebuildVisualRows();
                }
                return true;
            }
            if (m_splitMode && m_splitHScrollBar && m_splitHScrollBar->isVisible()) {
                int dx = we->angleDelta().x();
                if (dx == 0 && (we->modifiers() & Qt::ShiftModifier)) {
                    dx = we->angleDelta().y();
                }
                if (dx != 0) {
                    m_splitHScrollBar->setValue(m_splitHScrollBar->value() - dx / 2);
                    return true;
                }
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}
