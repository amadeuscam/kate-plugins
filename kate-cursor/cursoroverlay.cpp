#include "cursoroverlay.h"

#include <KTextEditor/Document>
#include <KTextEditor/Editor>
#include <KSyntaxHighlighting/Theme>
#include <QApplication>
#include <QEvent>
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QtGlobal>
#include <cmath>

namespace {
constexpr int kGlowMargin = 8;

QColor resolveViewColor(KTextEditor::View *view,
                        const QString &configKey,
                        KSyntaxHighlighting::Theme::EditorColorRole role)
{
    if (view) {
        const QVariant v = view->configValue(configKey);
        if (v.isValid()) {
            const QColor c = v.value<QColor>();
            if (c.isValid()) {
                return c;
            }
        }
        const QColor tc(view->theme().editorColor(role));
        if (tc.isValid()) {
            return tc;
        }
    }
    return QColor();
}
} // namespace

CursorOverlay::CursorOverlay(KTextEditor::View *view)
    : QWidget(view ? (view->focusProxy() ? view->focusProxy() : view) : nullptr)
    , m_view(view)
    , m_viewport(view ? (view->focusProxy() ? view->focusProxy() : view) : nullptr)
{
    setObjectName(QStringLiteral("KateCustomCursorOverlay"));
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setFocusPolicy(Qt::NoFocus);

    m_blinkClock.start();
    m_frameClock.start();

    connect(&m_timer, &QTimer::timeout, this, &CursorOverlay::onAnimationTick);

    if (m_viewport) {
        m_viewport->installEventFilter(this);
        m_hasFocus = m_viewport->hasFocus() || (m_view && m_view->hasFocus());
    }

    if (m_view) {
        connect(m_view, &KTextEditor::View::cursorPositionChanged, this, &CursorOverlay::onCursorActivity);
        connect(m_view, &KTextEditor::View::selectionChanged, this, &CursorOverlay::onScrollOrLayoutChanged);
        connect(m_view, &KTextEditor::View::verticalScrollPositionChanged, this, &CursorOverlay::onScrollOrLayoutChanged);
        connect(m_view, &KTextEditor::View::horizontalScrollPositionChanged, this, &CursorOverlay::onScrollOrLayoutChanged);
        connect(m_view, &KTextEditor::View::viewModeChanged, this, &CursorOverlay::onCursorActivity);
        connect(m_view, &KTextEditor::View::configChanged, this, &CursorOverlay::onScrollOrLayoutChanged);
        connect(m_view, &KTextEditor::View::focusIn, this, [this]() {
            m_hasFocus = true;
            onFocusChanged();
        });
        connect(m_view, &KTextEditor::View::focusOut, this, [this]() {
            m_hasFocus = false;
            onFocusChanged();
        });
        if (auto *doc = m_view->document()) {
            connect(doc, &KTextEditor::Document::textChanged, this, &CursorOverlay::onCursorActivity);
        }
    }

    if (auto *ed = KTextEditor::Editor::instance()) {
        connect(ed, &KTextEditor::Editor::configChanged, this, &CursorOverlay::onScrollOrLayoutChanged);
    }

    syncGeometry();
    raise();
    show();
    updateTimerState();
}

CursorOverlay::~CursorOverlay()
{
    m_timer.stop();
    if (m_viewport) {
        m_viewport->removeEventFilter(this);
    }
}

void CursorOverlay::applySettings(const CursorSettings &settings)
{
    m_settings = settings;
    m_blinkClock.restart();
    m_hasGlidePos = false;
    setVisible(m_settings.enabled);
    updateTimerState();
    update();
}

bool CursorOverlay::isEffectivelyActive() const
{
    if (!m_settings.enabled || !m_view || !m_viewport || !isVisible()) {
        return false;
    }
    if (!m_settings.hideWhenInactive) {
        return true;
    }
    const bool focused = m_hasFocus || m_viewport->hasFocus() || m_view->hasFocus();
    if (!focused) {
        return false;
    }
    if (const QWidget *win = m_viewport->window()) {
        // In offscreen tests or non-window widgets, isActiveWindow() can be false even when focused,
        // so only hide for inactive top-level windows when another app window exists.
        if (win->isWindow() && QApplication::activeWindow() != nullptr && !win->isActiveWindow()) {
            return false;
        }
    }
    return true;
}

BlinkFrame CursorOverlay::currentBlinkFrame() const
{
    return CursorAnimator::evaluate(m_settings.blinkStyle, m_blinkClock.elapsed(), m_settings.blinkIntervalMs);
}

QFont CursorOverlay::viewFont() const
{
    if (m_view) {
        const QVariant v = m_view->configValue(QStringLiteral("font"));
        if (v.isValid() && v.canConvert<QFont>()) {
            return v.value<QFont>();
        }
    }
    return m_viewport ? m_viewport->font() : font();
}

int CursorOverlay::estimatedLineHeight() const
{
    const QFontMetricsF fm(viewFont());
    const qreal fallback = std::max<qreal>(10.0, std::ceil(fm.height()));

    if (!m_view || !m_view->document()) {
        return qRound(fallback);
    }

    auto *doc = m_view->document();
    const int lines = doc->lines();
    if (lines >= 2) {
        const int curLine = qBound(0, m_view->cursorPosition().line(), lines - 1);
        const int otherLine = (curLine + 1 < lines) ? (curLine + 1) : (curLine - 1);
        const QPoint p0 = m_view->cursorToCoordinate(KTextEditor::Cursor(curLine, 0));
        const QPoint p1 = m_view->cursorToCoordinate(KTextEditor::Cursor(otherLine, 0));
        if (p0.x() >= 0 && p0.y() >= 0 && p1.x() >= 0 && p1.y() >= 0) {
            const int dy = std::abs(p1.y() - p0.y());
            // Accept only plausible unwrapped single-line spacing (handles Kate's Line Height Multiplier)
            if (dy >= qRound(fallback * 0.8) && dy <= qRound(fallback * 2.2)) {
                return dy;
            }
        }
    }
    return qRound(fallback);
}

qreal CursorOverlay::charWidthAt(const KTextEditor::Cursor &cursor, const QFontMetricsF &fm) const
{
    qreal w = fm.horizontalAdvance(QLatin1Char('M'));
    if (m_view && m_view->document() && cursor.isValid()) {
        const QChar ch = m_view->document()->characterAt(cursor);
        if (!ch.isNull() && ch != QLatin1Char('\t') && ch != QLatin1Char('\n') && ch != QLatin1Char('\r')) {
            const qreal cw = fm.horizontalAdvance(ch);
            if (cw >= 3.0) {
                w = cw;
            }
        }
    }
    return qBound(5.0, w, 32.0);
}

QList<CursorOverlay::CaretTarget> CursorOverlay::collectCarets() const
{
    QList<CaretTarget> out;
    if (!m_view || !m_viewport) {
        return out;
    }

    QList<KTextEditor::Cursor> cursors = m_view->cursorPositions();
    const KTextEditor::Cursor primary = m_view->cursorPosition();
    if (cursors.isEmpty() && primary.isValid()) {
        cursors.append(primary);
    }

    out.reserve(cursors.size());
    for (int i = 0; i < cursors.size(); ++i) {
        const KTextEditor::Cursor &c = cursors.at(i);
        if (!c.isValid()) {
            continue;
        }
        const QPoint viewPt = m_view->cursorToCoordinate(c);
        if (viewPt.x() < 0 || viewPt.y() < 0) {
            continue; // Off-screen
        }
        const QPoint vpPt = (m_viewport == m_view) ? viewPt : m_viewport->mapFrom(m_view, viewPt);
        if (vpPt.x() < -8 || vpPt.x() > width() + 8 || vpPt.y() < -40 || vpPt.y() > height() + 8) {
            continue;
        }
        CaretTarget t;
        t.cursor = c;
        t.pos = vpPt;
        t.isPrimary = (i == 0 || c == primary);
        out.append(t);
    }
    return out;
}

QColor CursorOverlay::backgroundForCursor(const KTextEditor::Cursor &cursor, int primaryLine) const
{
    if (m_view && m_view->selection()) {
        const KTextEditor::Range sel = m_view->selectionRange();
        if (sel.isValid() && cursor >= sel.start() && cursor < sel.end()) {
            const QColor sc = resolveViewColor(m_view, QStringLiteral("selection-color"), KSyntaxHighlighting::Theme::TextSelection);
            if (sc.isValid()) {
                return sc;
            }
        }
    }

    if (cursor.line() == primaryLine) {
        const QColor cl = resolveViewColor(m_view, QStringLiteral("current-line-color"), KSyntaxHighlighting::Theme::CurrentLine);
        if (cl.isValid()) {
            return cl;
        }
    }

    const QColor bg = resolveViewColor(m_view, QStringLiteral("background-color"), KSyntaxHighlighting::Theme::BackgroundColor);
    if (bg.isValid()) {
        return bg;
    }
    return palette().color(QPalette::Base);
}

QRect CursorOverlay::caretBoundingRect(const QPointF &pos, int lineHeight, qreal charWidth) const
{
    const int x = qRound(pos.x());
    const int y = qRound(pos.y());
    const int w = std::max(m_settings.widthPx + 4, qCeil(charWidth) + 4);
    const qreal heightFactor = static_cast<qreal>(qBound(50, m_settings.heightPercent, 150)) / 100.0;
    const int effH = std::max(lineHeight, qCeil(static_cast<qreal>(lineHeight) * heightFactor));
    const int extraY = (effH - lineHeight + 1) / 2;
    const int margin = m_settings.glowEnabled ? kGlowMargin : 4;
    return QRect(x - margin, y - extraY - margin, w + margin * 2, effH + margin * 2);
}

QRect CursorOverlay::primaryCursorRect() const
{
    const auto carets = collectCarets();
    if (carets.isEmpty()) {
        return {};
    }
    const int lh = estimatedLineHeight();
    const CaretTarget &t = carets.first();
    const QPointF pt = (m_settings.smoothGlide && m_hasGlidePos) ? m_glidePos : QPointF(t.pos);
    const qreal heightFactor = static_cast<qreal>(qBound(50, m_settings.heightPercent, 150)) / 100.0;
    const int h = std::max(2, qRound(static_cast<qreal>(lh) * heightFactor));
    const int top = qRound(pt.y()) + (lh - h) / 2;
    return QRect(qRound(pt.x()), top, std::max(1, m_settings.widthPx), h);
}

bool CursorOverlay::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_viewport) {
        switch (event->type()) {
        case QEvent::Resize:
            syncGeometry();
            scheduleDirtyRepaint();
            break;
        case QEvent::Show:
            syncGeometry();
            raise();
            updateTimerState();
            update();
            break;
        case QEvent::Hide:
            m_timer.stop();
            break;
        case QEvent::FocusIn:
            m_hasFocus = true;
            onFocusChanged();
            break;
        case QEvent::FocusOut:
            m_hasFocus = false;
            onFocusChanged();
            break;
        case QEvent::ChildAdded:
            QTimer::singleShot(0, this, [this]() {
                if (this->parentWidget()) {
                    this->raise();
                }
            });
            break;
        default:
            break;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void CursorOverlay::syncGeometry()
{
    if (!m_viewport) {
        return;
    }
    const QRect r = m_viewport->rect();
    if (geometry() != r) {
        setGeometry(r);
    }
}

void CursorOverlay::onCursorActivity()
{
    m_blinkClock.restart();
    if (!m_settings.smoothGlide) {
        m_hasGlidePos = false;
    } else if (!m_hasGlidePos) {
        const auto carets = collectCarets();
        if (!carets.isEmpty()) {
            m_glidePos = QPointF(carets.first().pos);
            m_hasGlidePos = true;
        }
    }
    updateTimerState();
    scheduleDirtyRepaint();
}

void CursorOverlay::onScrollOrLayoutChanged()
{
    // On scroll, snap glide immediately so the cursor never lags behind scrolling text.
    m_hasGlidePos = false;
    m_lastDirtyRect = QRect();
    if (m_settings.enabled) {
        update();
    }
}

void CursorOverlay::onFocusChanged()
{
    m_blinkClock.restart();
    m_hasGlidePos = false;
    updateTimerState();
    scheduleDirtyRepaint();
}

void CursorOverlay::updateTimerState()
{
    if (!isEffectivelyActive()) {
        m_timer.stop();
        return;
    }

    bool gliding = false;
    if (m_settings.smoothGlide && m_hasGlidePos) {
        const auto carets = collectCarets();
        if (!carets.isEmpty()) {
            const QPointF d = QPointF(carets.first().pos) - m_glidePos;
            gliding = (d.x() * d.x() + d.y() * d.y() >= 0.25);
        }
    }

    const int tick = CursorAnimator::recommendedTickMs(m_settings.blinkStyle, m_settings.blinkIntervalMs, gliding);
    if (tick <= 0) {
        m_timer.stop();
    } else if (!m_timer.isActive() || m_timer.interval() != tick) {
        m_frameClock.restart();
        m_timer.start(tick);
    }
}

void CursorOverlay::onAnimationTick()
{
    if (!isEffectivelyActive()) {
        m_timer.stop();
        scheduleDirtyRepaint();
        return;
    }

    const qreal dtMs = std::clamp<qreal>(static_cast<qreal>(m_frameClock.restart()), 1.0, 100.0);

    bool stillGliding = false;
    if (m_settings.smoothGlide) {
        const auto carets = collectCarets();
        if (!carets.isEmpty()) {
            const QPointF target(carets.first().pos);
            if (!m_hasGlidePos) {
                m_glidePos = target;
                m_hasGlidePos = true;
            } else {
                stillGliding = CursorAnimator::stepGlide(m_glidePos, target, dtMs);
            }
        }
    }

    const int desiredTick = CursorAnimator::recommendedTickMs(m_settings.blinkStyle, m_settings.blinkIntervalMs, stillGliding);
    if (desiredTick <= 0) {
        m_timer.stop();
    } else if (m_timer.interval() != desiredTick) {
        m_timer.setInterval(desiredTick);
    }

    scheduleDirtyRepaint();
}

void CursorOverlay::scheduleDirtyRepaint()
{
    const auto carets = collectCarets();
    const int lh = estimatedLineHeight();
    const QFontMetricsF fm(viewFont());

    QRect nextDirty;
    for (const CaretTarget &t : carets) {
        const qreal cw = charWidthAt(t.cursor, fm);
        const QPointF drawPos = (t.isPrimary && m_settings.smoothGlide && m_hasGlidePos) ? m_glidePos : QPointF(t.pos);
        nextDirty = nextDirty.united(caretBoundingRect(drawPos, lh, cw));
        nextDirty = nextDirty.united(caretBoundingRect(QPointF(t.pos), lh, cw));
    }

    const QRect combined = m_lastDirtyRect.isValid() ? m_lastDirtyRect.united(nextDirty) : nextDirty;
    m_lastDirtyRect = nextDirty;

    if (combined.isValid()) {
        update(combined.intersected(rect()));
    } else {
        update();
    }
}

void CursorOverlay::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);

    if (!isEffectivelyActive()) {
        return;
    }

    const auto carets = collectCarets();
    if (carets.isEmpty()) {
        return;
    }

    const int lineHeight = estimatedLineHeight();
    const QFontMetricsF fm(viewFont());
    const int primaryLine = m_view ? m_view->cursorPosition().line() : -1;
    const BlinkFrame frame = currentBlinkFrame();
    const bool overwriteMode = m_view && (m_view->viewMode() == KTextEditor::View::NormalModeOverwrite);
    const CursorShape effectiveShape = overwriteMode ? CursorShape::Block : m_settings.shape;

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    for (const CaretTarget &t : carets) {
        // 1. Mask Kate's native 2px vertical caret cleanly so it never peeks through
        //    during fade-out / blink-off phases or smooth-glide transitions.
        //    Empirically in KTextEditor, the native caret occupies [pt.x()+1 .. pt.x()+2] (and [0..1] at col 0).
        if (!overwriteMode) {
            const QColor maskColor = backgroundForCursor(t.cursor, primaryLine);
            if (maskColor.isValid()) {
                p.save();
                p.setRenderHint(QPainter::Antialiasing, false);
                p.fillRect(QRect(t.pos.x(), t.pos.y(), 3, lineHeight + 2), maskColor);
                p.restore();
            }
        }

        if (frame.opacity <= 0.01) {
            continue;
        }

        const QPointF drawPos = (t.isPrimary && m_settings.smoothGlide && m_hasGlidePos) ? m_glidePos : QPointF(t.pos);
        const qreal charW = charWidthAt(t.cursor, fm);

        QColor baseColor = m_settings.color.isValid() ? m_settings.color : QColor(QStringLiteral("#f0b429"));
        const qreal heightFactor = static_cast<qreal>(qBound(50, m_settings.heightPercent, 150)) / 100.0;
        QRectF caretRect;
        qreal radius = 0.0;

        switch (effectiveShape) {
        case CursorShape::Line: {
            const qreal w = static_cast<qreal>(qBound(1, m_settings.widthPx, 6));
            const qreal h = std::max<qreal>(2.0, static_cast<qreal>(lineHeight) * heightFactor * frame.heightScale);
            const qreal top = drawPos.y() + (static_cast<qreal>(lineHeight) - h) * 0.5;
            // Align directly over Kate's native caret center (drawPos.x() + 1.5..2.0)
            const qreal left = (w <= 2.0)
                ? (drawPos.x() + 1.0)
                : std::max<qreal>(0.0, drawPos.x() + 2.0 - w * 0.5);
            caretRect = QRectF(left, top, w, h);
            radius = (m_settings.roundedCaps && w >= 2.0) ? std::min<qreal>(w * 0.45, 2.0) : 0.0;
            break;
        }
        case CursorShape::Underline: {
            const qreal h = static_cast<qreal>(qBound(1, m_settings.widthPx, 6));
            const qreal w = std::max<qreal>(4.0, charW * frame.heightScale);
            const qreal left = drawPos.x() + (charW - w) * 0.5;
            const qreal top = drawPos.y() + (static_cast<qreal>(lineHeight) * (1.0 + heightFactor)) * 0.5 - h;
            caretRect = QRectF(left, top, w, h);
            radius = (m_settings.roundedCaps && h >= 2.0) ? std::min<qreal>(h * 0.45, 1.5) : 0.0;
            break;
        }
        case CursorShape::Block: {
            const qreal h = std::max<qreal>(2.0, static_cast<qreal>(lineHeight) * heightFactor * frame.heightScale);
            const qreal top = drawPos.y() + (static_cast<qreal>(lineHeight) - h) * 0.5;
            caretRect = QRectF(drawPos.x(), top, charW, h);
            radius = m_settings.roundedCaps ? 2.0 : 0.0;
            break;
        }
        }

        // 2. Optional soft glow halo
        if (m_settings.glowEnabled) {
            for (int layer = 3; layer >= 1; --layer) {
                const qreal expand = layer * 1.6;
                QColor glow = baseColor;
                glow.setAlphaF(qBound(0.0, frame.opacity * (0.14 / layer), 1.0));
                p.setPen(Qt::NoPen);
                p.setBrush(glow);
                p.drawRoundedRect(caretRect.adjusted(-expand, -expand * 0.6, expand, expand * 0.6),
                                  radius + expand * 0.5,
                                  radius + expand * 0.5);
            }
        }

        // 3. Crisp custom cursor
        if (effectiveShape == CursorShape::Block) {
            QColor fill = baseColor;
            fill.setAlphaF(qBound(0.0, frame.opacity * 0.36, 1.0));
            QColor border = baseColor;
            border.setAlphaF(qBound(0.0, frame.opacity * 0.95, 1.0));
            p.setBrush(fill);
            p.setPen(QPen(border, 1.25));
            p.drawRoundedRect(caretRect.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
        } else {
            QColor fill = baseColor;
            fill.setAlphaF(qBound(0.0, frame.opacity, 1.0));
            p.setPen(Qt::NoPen);
            p.setBrush(fill);
            if (radius > 0.0) {
                p.drawRoundedRect(caretRect, radius, radius);
            } else {
                p.fillRect(caretRect, fill);
            }
        }
    }
}
