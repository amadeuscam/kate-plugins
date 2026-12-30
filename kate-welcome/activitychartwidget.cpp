#include "activitychartwidget.h"

#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include <algorithm>

ActivityChartWidget::ActivityChartWidget(QWidget *parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMinimumHeight(148);
}

QSize ActivityChartWidget::sizeHint() const
{
    return QSize(300, m_languages.isEmpty() ? 106 : 158);
}

void ActivityChartWidget::setData(const QList<DailyActivity> &days, const QList<LanguageActivity> &languages)
{
    m_days = days;
    m_languages = languages;
    setMinimumHeight(m_languages.isEmpty() ? 102 : 154);
    updateGeometry();
    update();
}

void ActivityChartWidget::setPaletteColors(const QColor &fg, const QColor &bg, const QColor &border, const QColor &accent, bool isDark)
{
    m_fg = fg;
    m_bg = bg;
    m_border = border;
    m_accent = accent;
    m_isDark = isDark;
    update();
}

QColor ActivityChartWidget::colorForLanguage(const QString &language, int fallbackIndex)
{
    const QString l = language.toLower();
    if (l == QLatin1String("python") || l == QLatin1String("jupyter")) {
        return QColor(QStringLiteral("#3b82f6"));
    }
    if (l == QLatin1String("c++") || l == QLatin1String("c/c++") || l == QLatin1String("c")) {
        return QColor(QStringLiteral("#a855f7"));
    }
    if (l == QLatin1String("rust")) {
        return QColor(QStringLiteral("#f97316"));
    }
    if (l == QLatin1String("typescript")) {
        return QColor(QStringLiteral("#06b6d4"));
    }
    if (l == QLatin1String("javascript")) {
        return QColor(QStringLiteral("#eab308"));
    }
    if (l == QLatin1String("markdown")) {
        return QColor(QStringLiteral("#10b981"));
    }
    if (l == QLatin1String("json") || l == QLatin1String("yaml") || l == QLatin1String("toml")) {
        return QColor(QStringLiteral("#ec4899"));
    }
    if (l == QLatin1String("shell") || l == QLatin1String("cmake")) {
        return QColor(QStringLiteral("#22c55e"));
    }
    static const QList<QColor> kPalette = {
        QColor(QStringLiteral("#38bdf8")),
        QColor(QStringLiteral("#818cf8")),
        QColor(QStringLiteral("#34d399")),
        QColor(QStringLiteral("#fbbf24")),
        QColor(QStringLiteral("#f472b6")),
        QColor(QStringLiteral("#fb7185")),
    };
    return kPalette.at(std::abs(fallbackIndex) % kPalette.size());
}

void ActivityChartWidget::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRectF area = rect().adjusted(2, 4, -2, -2);
    const int n = m_days.size();
    m_barRects.clear();

    // ── 1. 7-Day Bar Chart ───────────────────────────────────────────────────
    const qreal chartTop = area.top() + 4.0;
    const qreal chartHeight = 68.0;
    const qreal labelY = chartTop + chartHeight + 4.0;

    int maxSecs = 60; // Minimum scale of 1 min so empty chart looks clean
    for (const DailyActivity &d : m_days) {
        maxSecs = std::max(maxSecs, d.seconds);
    }

    // Subtle baseline
    QColor baseLine = m_border;
    baseLine.setAlpha(140);
    p.setPen(QPen(baseLine, 1.0));
    p.drawLine(QPointF(area.left(), chartTop + chartHeight), QPointF(area.right(), chartTop + chartHeight));

    QFont smallFont = font();
    if (smallFont.pointSizeF() > 2.0) {
        smallFont.setPointSizeF(std::max(7.5, smallFont.pointSizeF() * 0.86));
    }
    p.setFont(smallFont);
    const QFontMetrics fm(smallFont);

    if (n > 0) {
        const qreal slotW = area.width() / static_cast<qreal>(n);
        const qreal barW = std::clamp<qreal>(slotW * 0.48, 12.0, 30.0);

        for (int i = 0; i < n; ++i) {
            const DailyActivity &d = m_days.at(i);
            const qreal cx = area.left() + slotW * (static_cast<qreal>(i) + 0.5);
            const qreal bx = cx - barW * 0.5;
            const bool isToday = (i == n - 1);
            const bool isHovered = (i == m_hoveredBar);

            // Background track
            QColor trackCol = m_fg;
            trackCol.setAlpha(m_isDark ? 16 : 14);
            const QRectF trackRect(bx, chartTop + 4.0, barW, chartHeight - 5.0);
            p.setPen(Qt::NoPen);
            p.setBrush(trackCol);
            p.drawRoundedRect(trackRect, 4.0, 4.0);

            // Value bar
            qreal ratio = (d.seconds > 0) ? (static_cast<qreal>(d.seconds) / static_cast<qreal>(maxSecs)) : 0.0;
            const qreal bh = (d.seconds > 0) ? std::max<qreal>(5.0, (chartHeight - 5.0) * ratio) : 0.0;
            const QRectF barRect(bx, chartTop + chartHeight - bh - 1.0, barW, bh);
            m_barRects.append(QRectF(bx - 4.0, chartTop, barW + 8.0, chartHeight + 18.0));

            if (bh > 0.0) {
                QColor barCol = isToday ? m_accent : m_accent;
                barCol.setAlpha(isToday ? 235 : (isHovered ? 200 : 125));
                p.setBrush(barCol);
                p.drawRoundedRect(barRect, 4.0, 4.0);
            }

            // Day label (Mon, Tue, ...)
            QColor lblCol = m_fg;
            lblCol.setAlpha(isToday || isHovered ? 235 : 145);
            if (isToday) {
                QFont bf = smallFont;
                bf.setBold(true);
                p.setFont(bf);
            } else {
                p.setFont(smallFont);
            }
            p.setPen(lblCol);
            const QString dayStr = d.date.isValid() ? d.date.toString(QStringLiteral("ddd")).left(3) : QStringLiteral("-");
            p.drawText(QRectF(cx - slotW * 0.5, labelY, slotW, fm.height() + 2.0), Qt::AlignCenter, dayStr);
        }
    }

    // ── 2. Language Stacked Bar + Compact Legend ─────────────────────────────
    if (m_languages.isEmpty()) {
        return;
    }

    int totalLangSecs = 0;
    for (const LanguageActivity &la : m_languages) {
        totalLangSecs += la.seconds;
    }
    if (totalLangSecs <= 0) {
        return;
    }

    const qreal langTop = labelY + fm.height() + 10.0;
    const qreal barH = 8.0;
    const QRectF stackRect(area.left(), langTop, area.width(), barH);

    QPainterPath clip;
    clip.addRoundedRect(stackRect, 4.0, 4.0);
    p.save();
    p.setClipPath(clip);
    qreal curX = stackRect.left();
    for (int i = 0; i < m_languages.size(); ++i) {
        const LanguageActivity &la = m_languages.at(i);
        const qreal frac = static_cast<qreal>(la.seconds) / static_cast<qreal>(totalLangSecs);
        const qreal segW = (i == m_languages.size() - 1) ? (stackRect.right() - curX) : std::max<qreal>(3.0, stackRect.width() * frac);
        p.fillRect(QRectF(curX, stackRect.top(), segW + 0.5, barH), colorForLanguage(la.language, i));
        curX += segW;
    }
    p.restore();

    // Legend row (up to 4 items fitting width cleanly)
    const qreal legTop = langTop + barH + 7.0;
    qreal lx = area.left();
    p.setFont(smallFont);
    const int maxShow = std::min<int>(5, static_cast<int>(m_languages.size()));
    for (int i = 0; i < maxShow; ++i) {
        const LanguageActivity &la = m_languages.at(i);
        const int pct = std::max(1, qRound(100.0 * static_cast<double>(la.seconds) / static_cast<double>(totalLangSecs)));
        const QString itemText = QStringLiteral("%1 %2%").arg(la.language).arg(pct);
        const int textW = fm.horizontalAdvance(itemText);
        const qreal itemW = 11.0 + textW + 10.0;
        if (lx + itemW > area.right() && i > 0) {
            break;
        }
        p.setPen(Qt::NoPen);
        p.setBrush(colorForLanguage(la.language, i));
        p.drawEllipse(QPointF(lx + 4.0, legTop + fm.height() * 0.5), 3.5, 3.5);

        QColor txtCol = m_fg;
        txtCol.setAlpha(205);
        p.setPen(txtCol);
        p.drawText(QRectF(lx + 11.0, legTop, textW + 2.0, fm.height() + 2.0), Qt::AlignLeft | Qt::AlignVCenter, itemText);
        lx += itemW;
    }
}

void ActivityChartWidget::mouseMoveEvent(QMouseEvent *event)
{
    int hit = -1;
    for (int i = 0; i < m_barRects.size(); ++i) {
        if (m_barRects.at(i).contains(event->position())) {
            hit = i;
            break;
        }
    }
    if (hit != m_hoveredBar) {
        m_hoveredBar = hit;
        update();
    }
    if (hit >= 0 && hit < m_days.size()) {
        const DailyActivity &d = m_days.at(hit);
        const QString tip = QStringLiteral("%1 — %2 active")
                                .arg(d.date.toString(QStringLiteral("ddd, MMM d")), WelcomeStorage::formatDuration(d.seconds));
        QToolTip::showText(event->globalPosition().toPoint(), tip, this);
    } else {
        QToolTip::hideText();
    }
}

void ActivityChartWidget::leaveEvent(QEvent *event)
{
    Q_UNUSED(event);
    if (m_hoveredBar != -1) {
        m_hoveredBar = -1;
        update();
    }
}
