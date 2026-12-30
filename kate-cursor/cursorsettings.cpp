#include "cursorsettings.h"

#include <QSettings>
#include <QtGlobal>

CursorSettings CursorSettings::defaults()
{
    return CursorSettings{};
}

QString CursorSettings::blinkStyleToId(CursorBlinkStyle style)
{
    switch (style) {
    case CursorBlinkStyle::Blink:
        return QStringLiteral("blink");
    case CursorBlinkStyle::Smooth:
        return QStringLiteral("smooth");
    case CursorBlinkStyle::Phase:
        return QStringLiteral("phase");
    case CursorBlinkStyle::Expand:
        return QStringLiteral("expand");
    case CursorBlinkStyle::Solid:
        return QStringLiteral("solid");
    }
    return QStringLiteral("smooth");
}

CursorBlinkStyle CursorSettings::blinkStyleFromId(const QString &id)
{
    const QString k = id.trimmed().toLower();
    if (k == QLatin1String("blink")) {
        return CursorBlinkStyle::Blink;
    }
    if (k == QLatin1String("phase")) {
        return CursorBlinkStyle::Phase;
    }
    if (k == QLatin1String("expand")) {
        return CursorBlinkStyle::Expand;
    }
    if (k == QLatin1String("solid")) {
        return CursorBlinkStyle::Solid;
    }
    return CursorBlinkStyle::Smooth;
}

QString CursorSettings::blinkStyleDisplayName(CursorBlinkStyle style)
{
    switch (style) {
    case CursorBlinkStyle::Blink:
        return QStringLiteral("Blink (classic on/off)");
    case CursorBlinkStyle::Smooth:
        return QStringLiteral("Smooth (sine fade)");
    case CursorBlinkStyle::Phase:
        return QStringLiteral("Phase (soft dip)");
    case CursorBlinkStyle::Expand:
        return QStringLiteral("Expand (vertical pulse)");
    case CursorBlinkStyle::Solid:
        return QStringLiteral("Solid (no blink)");
    }
    return QStringLiteral("Smooth (sine fade)");
}

QString CursorSettings::shapeToId(CursorShape shape)
{
    switch (shape) {
    case CursorShape::Line:
        return QStringLiteral("line");
    case CursorShape::Block:
        return QStringLiteral("block");
    case CursorShape::Underline:
        return QStringLiteral("underline");
    }
    return QStringLiteral("line");
}

CursorShape CursorSettings::shapeFromId(const QString &id)
{
    const QString k = id.trimmed().toLower();
    if (k == QLatin1String("block")) {
        return CursorShape::Block;
    }
    if (k == QLatin1String("underline")) {
        return CursorShape::Underline;
    }
    return CursorShape::Line;
}

QString CursorSettings::shapeDisplayName(CursorShape shape)
{
    switch (shape) {
    case CursorShape::Line:
        return QStringLiteral("Line (vertical bar)");
    case CursorShape::Block:
        return QStringLiteral("Block");
    case CursorShape::Underline:
        return QStringLiteral("Underline");
    }
    return QStringLiteral("Line (vertical bar)");
}

CursorSettings CursorSettings::load()
{
    CursorSettings s = defaults();
    QSettings cfg(QStringLiteral("kate-plugins"), QStringLiteral("kate-cursor"));
    s.enabled = cfg.value(QStringLiteral("cursor/enabled"), s.enabled).toBool();
    const QColor parsed(cfg.value(QStringLiteral("cursor/color"), s.color.name()).toString());
    if (parsed.isValid()) {
        s.color = parsed;
    }
    s.blinkStyle = blinkStyleFromId(cfg.value(QStringLiteral("cursor/blinkStyle"), blinkStyleToId(s.blinkStyle)).toString());
    s.shape = shapeFromId(cfg.value(QStringLiteral("cursor/shape"), shapeToId(s.shape)).toString());
    s.widthPx = qBound(1, cfg.value(QStringLiteral("cursor/widthPx"), s.widthPx).toInt(), 6);
    s.heightPercent = qBound(50, cfg.value(QStringLiteral("cursor/heightPercent"), s.heightPercent).toInt(), 150);
    s.blinkIntervalMs = qBound(300, cfg.value(QStringLiteral("cursor/blinkIntervalMs"), s.blinkIntervalMs).toInt(), 2500);
    s.smoothGlide = cfg.value(QStringLiteral("cursor/smoothGlide"), s.smoothGlide).toBool();
    s.glowEnabled = cfg.value(QStringLiteral("cursor/glowEnabled"), s.glowEnabled).toBool();
    s.roundedCaps = cfg.value(QStringLiteral("cursor/roundedCaps"), s.roundedCaps).toBool();
    s.hideWhenInactive = cfg.value(QStringLiteral("cursor/hideWhenInactive"), s.hideWhenInactive).toBool();
    return s;
}

void CursorSettings::save() const
{
    QSettings cfg(QStringLiteral("kate-plugins"), QStringLiteral("kate-cursor"));
    cfg.setValue(QStringLiteral("cursor/enabled"), enabled);
    cfg.setValue(QStringLiteral("cursor/color"), color.name());
    cfg.setValue(QStringLiteral("cursor/blinkStyle"), blinkStyleToId(blinkStyle));
    cfg.setValue(QStringLiteral("cursor/shape"), shapeToId(shape));
    cfg.setValue(QStringLiteral("cursor/widthPx"), qBound(1, widthPx, 6));
    cfg.setValue(QStringLiteral("cursor/heightPercent"), qBound(50, heightPercent, 150));
    cfg.setValue(QStringLiteral("cursor/blinkIntervalMs"), qBound(300, blinkIntervalMs, 2500));
    cfg.setValue(QStringLiteral("cursor/smoothGlide"), smoothGlide);
    cfg.setValue(QStringLiteral("cursor/glowEnabled"), glowEnabled);
    cfg.setValue(QStringLiteral("cursor/roundedCaps"), roundedCaps);
    cfg.setValue(QStringLiteral("cursor/hideWhenInactive"), hideWhenInactive);
}

bool CursorSettings::operator==(const CursorSettings &other) const
{
    return enabled == other.enabled
        && color == other.color
        && blinkStyle == other.blinkStyle
        && shape == other.shape
        && widthPx == other.widthPx
        && heightPercent == other.heightPercent
        && blinkIntervalMs == other.blinkIntervalMs
        && smoothGlide == other.smoothGlide
        && glowEnabled == other.glowEnabled
        && roundedCaps == other.roundedCaps
        && hideWhenInactive == other.hideWhenInactive;
}
