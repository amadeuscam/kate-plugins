#include "cursoranimator.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr qreal kPi = 3.14159265358979323846;
}

BlinkFrame CursorAnimator::evaluate(CursorBlinkStyle style, qint64 elapsedMs, int intervalMs)
{
    if (style == CursorBlinkStyle::Solid) {
        return {1.0, 1.0};
    }
    if (elapsedMs < kTypingHoldMs) {
        return {1.0, 1.0};
    }

    const int period = qBound(300, intervalMs, 2500);
    const qint64 activeMs = elapsedMs - kTypingHoldMs;
    const qreal phase = static_cast<qreal>(activeMs % period) / static_cast<qreal>(period); // [0, 1)

    switch (style) {
    case CursorBlinkStyle::Blink: {
        // First half OFF after typing hold? No: start ON immediately after hold?
        // Actually during hold we were ON for 320ms, so starting with the OFF half
        // makes the very first blink feel immediate and responsive.
        const bool visible = (phase >= 0.5);
        return {visible ? 1.0 : 0.0, 1.0};
    }
    case CursorBlinkStyle::Smooth: {
        // Cosine wave: starts at 1.0 (matches end of hold seamlessly), dips smoothly to 0.0 at 0.5, returns to 1.0 at 1.0.
        const qreal opacity = 0.5 * (1.0 + std::cos(2.0 * kPi * phase));
        return {qBound(0.0, opacity, 1.0), 1.0};
    }
    case CursorBlinkStyle::Phase: {
        // VS Code "phase": stays bright (~1.0), dips smoothly through the middle, returns smoothly.
        // Piecewise cosine plateau: [0.0..0.25] stay 1.0, [0.25..0.75] cosine dip to 0.08, [0.75..1.0] stay 1.0.
        if (phase < 0.20 || phase > 0.80) {
            return {1.0, 1.0};
        }
        const qreal local = (phase - 0.20) / 0.60; // [0..1]
        const qreal dip = 0.5 * (1.0 + std::cos(2.0 * kPi * local)); // 1 -> 0 -> 1
        const qreal opacity = 0.08 + 0.92 * dip;
        return {qBound(0.0, opacity, 1.0), 1.0};
    }
    case CursorBlinkStyle::Expand: {
        // Vertical pulse centered on the line: shrinks from 1.0 -> 0.12 -> 1.0 with slight opacity softening.
        const qreal wave = 0.5 * (1.0 + std::cos(2.0 * kPi * phase)); // 1 -> 0 -> 1
        const qreal heightScale = 0.12 + 0.88 * wave;
        const qreal opacity = 0.25 + 0.75 * wave;
        return {qBound(0.0, opacity, 1.0), qBound(0.12, heightScale, 1.0)};
    }
    case CursorBlinkStyle::Solid:
        break;
    }
    return {1.0, 1.0};
}

bool CursorAnimator::stepGlide(QPointF &current, const QPointF &target, qreal dtMs)
{
    const QPointF delta = target - current;
    const qreal distSq = delta.x() * delta.x() + delta.y() * delta.y();
    // Snap immediately on large jumps (e.g. PageUp/PageDown/scroll > 260px) or when close enough
    if (distSq < 0.25 || distSq > 260.0 * 260.0) {
        current = target;
        return false;
    }
    // Exponential smoothing (~55ms time constant for crisp, snappy glide)
    const qreal alpha = 1.0 - std::exp(-std::max<qreal>(1.0, dtMs) / 42.0);
    current += delta * alpha;
    const QPointF rem = target - current;
    if (rem.x() * rem.x() + rem.y() * rem.y() < 0.25) {
        current = target;
        return false;
    }
    return true;
}

int CursorAnimator::recommendedTickMs(CursorBlinkStyle style, int intervalMs, bool gliding)
{
    if (gliding) {
        return 16; // ~60 FPS while gliding
    }
    switch (style) {
    case CursorBlinkStyle::Solid:
        return 0;
    case CursorBlinkStyle::Blink:
        // Tick fast enough to catch the end of kTypingHoldMs and half-period accurately
        return qBound(25, intervalMs / 16, 60);
    case CursorBlinkStyle::Smooth:
    case CursorBlinkStyle::Phase:
    case CursorBlinkStyle::Expand:
        return 16; // ~60 FPS smooth animation
    }
    return 16;
}
