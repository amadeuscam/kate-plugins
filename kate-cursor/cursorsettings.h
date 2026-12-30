#pragma once

#include <QColor>
#include <QString>

enum class CursorBlinkStyle {
    Blink = 0,  // Classic crisp on/off
    Smooth = 1, // Smooth sine fade in & out (VS Code "smooth")
    Phase = 2,  // Bright plateau with soft dip (VS Code "phase")
    Expand = 3, // Vertical center expand/shrink (VS Code "expand")
    Solid = 4,  // Always visible, no blink (VS Code "solid")
};

enum class CursorShape {
    Line = 0,      // Vertical bar |
    Block = 1,     // Translucent character block
    Underline = 2, // Bottom horizontal bar _
};

struct CursorSettings {
    bool enabled = true;
    QColor color = QColor(QStringLiteral("#f0b429")); // Warm Amber default
    CursorBlinkStyle blinkStyle = CursorBlinkStyle::Smooth;
    CursorShape shape = CursorShape::Line;
    int widthPx = 2;              // 1..6 px (bar width or underline thickness)
    int heightPercent = 100;      // 50..150 % of line height
    int blinkIntervalMs = 1060;   // Full blink cycle in ms (300..2500)
    bool smoothGlide = false;     // Smooth caret slide between cursor positions
    bool glowEnabled = false;     // Soft halo around the cursor
    bool roundedCaps = true;      // Slightly rounded ends on >= 2px bars
    bool hideWhenInactive = true; // Hide custom cursor when editor loses focus

    static CursorSettings defaults();
    static CursorSettings load();
    void save() const;

    static QString blinkStyleToId(CursorBlinkStyle style);
    static CursorBlinkStyle blinkStyleFromId(const QString &id);
    static QString blinkStyleDisplayName(CursorBlinkStyle style);

    static QString shapeToId(CursorShape shape);
    static CursorShape shapeFromId(const QString &id);
    static QString shapeDisplayName(CursorShape shape);

    bool operator==(const CursorSettings &other) const;
    bool operator!=(const CursorSettings &other) const { return !(*this == other); }
};
