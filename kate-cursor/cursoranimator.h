#pragma once

#include "cursorsettings.h"

#include <QPointF>
#include <QtGlobal>

struct BlinkFrame {
    qreal opacity = 1.0;     // 0.0 .. 1.0
    qreal heightScale = 1.0; // 0.0 .. 1.0 (used by Expand)
};

class CursorAnimator {
public:
    static constexpr qint64 kTypingHoldMs = 320;

    // Evaluate opacity and height scale at elapsedMs since last cursor activity.
    static BlinkFrame evaluate(CursorBlinkStyle style, qint64 elapsedMs, int intervalMs);

    // Compute smooth exponential glide step towards target position.
    // Returns true if still moving, false once snapped within epsilon.
    static bool stepGlide(QPointF &current, const QPointF &target, qreal dtMs);

    // Recommended timer interval (ms) for the active style and glide state.
    // Returns 0 when no periodic timer is needed.
    static int recommendedTickMs(CursorBlinkStyle style, int intervalMs, bool gliding);
};
