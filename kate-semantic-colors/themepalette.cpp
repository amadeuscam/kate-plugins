#include "themepalette.h"

#include <QBrush>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QtMath>

namespace
{

qreal relativeLuminance(const QColor &c)
{
    auto chan = [](qreal v) {
        return (v <= 0.03928) ? (v / 12.92) : qPow((v + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * chan(c.redF()) + 0.7152 * chan(c.greenF()) + 0.0722 * chan(c.blueF());
}

qreal contrastRatio(const QColor &a, const QColor &b)
{
    const qreal l1 = relativeLuminance(a);
    const qreal l2 = relativeLuminance(b);
    return (qMax(l1, l2) + 0.05) / (qMin(l1, l2) + 0.05);
}

QColor themeColor(
    const KSyntaxHighlighting::Theme &theme,
    KSyntaxHighlighting::Theme::TextStyle style,
    const QColor &fallback)
{
    const QRgb rgb = theme.textColor(style);
    if (rgb == 0) {
        return fallback;
    }
    return QColor::fromRgb(rgb);
}

} // namespace

QString ThemePalette::defaultUserConfigPath()
{
    const QString cfg = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    return cfg + QStringLiteral("/kate/semantic-colors.json");
}

QString ThemePalette::sampleUserConfigJson()
{
    return QStringLiteral(
        "{\n"
        "  \"rules\": {\n"
        "    \"parameter\": { \"italic\": true },\n"
        "    \"selfParameter\": { \"italic\": true },\n"
        "    \"function.definition\": { \"bold\": true },\n"
        "    \"class.definition\": { \"bold\": true }\n"
        "  },\n"
        "  \"themes\": {\n"
        "    \"Aurora Obsidian\": {\n"
        "      \"parameter\": { \"color\": \"#fdba74\", \"italic\": true },\n"
        "      \"selfParameter\": { \"color\": \"#fb7185\", \"italic\": true },\n"
        "      \"property\": { \"color\": \"#7dd3fc\" },\n"
        "      \"variable\": { \"color\": \"#c7d2fe\" },\n"
        "      \"method\": { \"color\": \"#60a5fa\" }\n"
        "    }\n"
        "  }\n"
        "}\n");
}

QColor ThemePalette::blend(const QColor &a, const QColor &b, qreal t)
{
    t = qBound(0.0, t, 1.0);
    return QColor::fromRgbF(
        a.redF() * (1.0 - t) + b.redF() * t,
        a.greenF() * (1.0 - t) + b.greenF() * t,
        a.blueF() * (1.0 - t) + b.blueF() * t);
}

QColor ThemePalette::shiftHue(const QColor &c, int deltaHue, qreal satMult, qreal lightDelta)
{
    int h = 0, s = 0, l = 0;
    c.getHsl(&h, &s, &l);
    if (h < 0) {
        h = 210;
    }
    h = (h + deltaHue + 360) % 360;
    s = qBound(0, static_cast<int>(s * satMult), 255);
    l = qBound(18, static_cast<int>(l + lightDelta * 255.0), 235);
    return QColor::fromHsl(h, s, l);
}

QColor ThemePalette::ensureContrast(const QColor &fg, const QColor &bg, bool isDark)
{
    QColor cur = fg;
    for (int step = 0; step < 8 && contrastRatio(cur, bg) < 4.2; ++step) {
        cur = blend(cur, isDark ? QColor(248, 250, 252) : QColor(15, 23, 42), 0.18);
    }
    return cur;
}

ThemePalette::StyleRule ThemePalette::parseRuleJson(const QJsonObject &obj)
{
    StyleRule r;
    const QString colStr = obj.value(QStringLiteral("color")).toString();
    if (!colStr.isEmpty()) {
        QColor c(colStr);
        if (c.isValid()) {
            r.color = c;
        }
    }
    if (obj.contains(QStringLiteral("bold"))) {
        r.bold = obj.value(QStringLiteral("bold")).toBool() ? 1 : 0;
    }
    if (obj.contains(QStringLiteral("italic"))) {
        r.italic = obj.value(QStringLiteral("italic")).toBool() ? 1 : 0;
    }
    if (obj.contains(QStringLiteral("underline"))) {
        r.underline = obj.value(QStringLiteral("underline")).toBool() ? 1 : 0;
    }
    if (obj.contains(QStringLiteral("strikeOut"))) {
        r.strikeOut = obj.value(QStringLiteral("strikeOut")).toBool() ? 1 : 0;
    }
    return r;
}

void ThemePalette::applyOverrides(const QJsonObject &rulesObj)
{
    for (auto it = rulesObj.begin(); it != rulesObj.end(); ++it) {
        if (!it.value().isObject()) {
            continue;
        }
        const StyleRule ov = parseRuleJson(it.value().toObject());
        StyleRule &dst = m_rules[it.key()];
        if (ov.color.isValid()) {
            dst.color = ov.color;
        }
        if (ov.bold != -1) {
            dst.bold = ov.bold;
        }
        if (ov.italic != -1) {
            dst.italic = ov.italic;
        }
        if (ov.underline != -1) {
            dst.underline = ov.underline;
        }
        if (ov.strikeOut != -1) {
            dst.strikeOut = ov.strikeOut;
        }
    }
}

void ThemePalette::rebuild(const KSyntaxHighlighting::Theme &theme, const QString &userConfigPath)
{
    m_rules.clear();
    m_attrCache.clear();

    m_themeName = theme.name();
    const QRgb bgRgb = theme.editorColor(KSyntaxHighlighting::Theme::BackgroundColor);
    m_bg = (bgRgb != 0) ? QColor::fromRgb(bgRgb) : QColor(QStringLiteral("#0f131a"));
    m_isDark = m_bg.lightnessF() < 0.5;

    const QColor defaultFg = m_isDark ? QColor(QStringLiteral("#e6edf7")) : QColor(QStringLiteral("#1e293b"));
    m_normalFg = themeColor(theme, KSyntaxHighlighting::Theme::Normal, defaultFg);

    const QRgb selRgb = theme.selectedTextColor(KSyntaxHighlighting::Theme::Normal);
    m_selectedFg = (selRgb != 0) ? QColor::fromRgb(selRgb) : (m_isDark ? QColor(Qt::white) : QColor(Qt::black));

    // Read base semantic anchors from the active Kate theme
    const QColor cFunc = themeColor(theme, KSyntaxHighlighting::Theme::Function,
        m_isDark ? QColor(QStringLiteral("#38bdf8")) : QColor(QStringLiteral("#0284c7")));
    const QColor cType = themeColor(theme, KSyntaxHighlighting::Theme::DataType,
        m_isDark ? QColor(QStringLiteral("#fbbf24")) : QColor(QStringLiteral("#b45309")));
    const QColor cBuiltIn = themeColor(theme, KSyntaxHighlighting::Theme::BuiltIn,
        m_isDark ? QColor(QStringLiteral("#2dd4bf")) : QColor(QStringLiteral("#0f766e")));
    const QColor cConst = themeColor(theme, KSyntaxHighlighting::Theme::Constant,
        m_isDark ? QColor(QStringLiteral("#f9a8d4")) : QColor(QStringLiteral("#be185d")));
    const QColor cAttr = themeColor(theme, KSyntaxHighlighting::Theme::Attribute,
        m_isDark ? QColor(QStringLiteral("#a78bfa")) : QColor(QStringLiteral("#7c3aed")));
    const QColor cNum = themeColor(theme, KSyntaxHighlighting::Theme::DecVal,
        m_isDark ? QColor(QStringLiteral("#fb923c")) : QColor(QStringLiteral("#c2410c")));
    const QColor cErr = themeColor(theme, KSyntaxHighlighting::Theme::Error,
        m_isDark ? QColor(QStringLiteral("#fb7185")) : QColor(QStringLiteral("#e11d48")));
    const QColor cOp = themeColor(theme, KSyntaxHighlighting::Theme::Operator,
        m_isDark ? QColor(QStringLiteral("#7dd3fc")) : QColor(QStringLiteral("#0369a1")));
    const QColor cVarRaw = themeColor(theme, KSyntaxHighlighting::Theme::Variable, m_normalFg);

    // Derive rich, clearly separated VS Code-style semantic colors from the active theme
    const QColor cMethod = ensureContrast(shiftHue(cFunc, 16, 0.95, m_isDark ? 0.04 : -0.02), m_bg, m_isDark);
    const QColor cInterface = ensureContrast(shiftHue(cBuiltIn, -18, 0.95, m_isDark ? 0.04 : -0.03), m_bg, m_isDark);
    const QColor cTypeParam = ensureContrast(shiftHue(cType, 16, 0.92, m_isDark ? 0.06 : -0.03), m_bg, m_isDark);
    const QColor cParam = ensureContrast(blend(cNum, m_normalFg, m_isDark ? 0.34 : 0.14), m_bg, m_isDark);
    const QColor cSelf = ensureContrast(blend(cErr, m_normalFg, m_isDark ? 0.08 : 0.04), m_bg, m_isDark);
    const QColor cProperty = ensureContrast(blend(cOp, cFunc, 0.35), m_bg, m_isDark);

    // Ensure `variable` is visibly distinct from plain `Normal` text
    QColor cVariable = cVarRaw;
    if (contrastRatio(cVariable, m_normalFg) < 1.18) {
        cVariable = ensureContrast(
            blend(m_normalFg, cAttr, m_isDark ? 0.32 : 0.28),
            m_bg,
            m_isDark);
    }

    auto set = [this](const QString &key, const QColor &c, int bold = -1, int italic = -1) {
        StyleRule r;
        r.color = c;
        r.bold = bold;
        r.italic = italic;
        m_rules.insert(key, r);
    };

    // Core VS Code semantic token types
    set(QStringLiteral("class"), ensureContrast(cType, m_bg, m_isDark));
    set(QStringLiteral("struct"), ensureContrast(cType, m_bg, m_isDark));
    set(QStringLiteral("enum"), ensureContrast(cType, m_bg, m_isDark));
    set(QStringLiteral("type"), ensureContrast(cType, m_bg, m_isDark));
    set(QStringLiteral("interface"), cInterface, -1, 1);
    set(QStringLiteral("typeParameter"), cTypeParam, -1, 1);
    set(QStringLiteral("namespace"), ensureContrast(cBuiltIn, m_bg, m_isDark));

    set(QStringLiteral("function"), ensureContrast(cFunc, m_bg, m_isDark));
    set(QStringLiteral("method"), cMethod);
    set(QStringLiteral("macro"), ensureContrast(cAttr, m_bg, m_isDark));
    set(QStringLiteral("decorator"), ensureContrast(cAttr, m_bg, m_isDark), -1, 1);

    set(QStringLiteral("parameter"), cParam, -1, 1);
    set(QStringLiteral("selfParameter"), cSelf, -1, 1);
    set(QStringLiteral("clsParameter"), cSelf, -1, 1);
    set(QStringLiteral("property"), cProperty);
    set(QStringLiteral("variable"), cVariable);
    set(QStringLiteral("enumMember"), ensureContrast(cConst, m_bg, m_isDark));
    set(QStringLiteral("builtinConstant"), ensureContrast(cConst, m_bg, m_isDark));
    set(QStringLiteral("event"), ensureContrast(cConst, m_bg, m_isDark));
    set(QStringLiteral("lifetime"), ensureContrast(cErr, m_bg, m_isDark), -1, 1);
    set(QStringLiteral("label"), ensureContrast(cAttr, m_bg, m_isDark));

    // Modifier-specific rules (VS Code semanticTokenColorCustomizations style)
    set(QStringLiteral("variable.readonly"), ensureContrast(cConst, m_bg, m_isDark));
    set(QStringLiteral("property.readonly"), ensureContrast(blend(cProperty, cConst, 0.45), m_bg, m_isDark));
    set(QStringLiteral("function.definition"), ensureContrast(cFunc, m_bg, m_isDark), 1, -1);
    set(QStringLiteral("method.definition"), cMethod, 1, -1);
    set(QStringLiteral("class.definition"), ensureContrast(cType, m_bg, m_isDark), 1, -1);

    // Optional user overrides from ~/.config/kate/semantic-colors.json
    const QString cfgPath = userConfigPath.isEmpty() ? defaultUserConfigPath() : userConfigPath;
    QFile f(cfgPath);
    if (f.exists() && f.open(QIODevice::ReadOnly)) {
        const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
        if (root.value(QStringLiteral("rules")).isObject()) {
            applyOverrides(root.value(QStringLiteral("rules")).toObject());
        }
        const QJsonObject themesObj = root.value(QStringLiteral("themes")).toObject();
        if (!m_themeName.isEmpty() && themesObj.value(m_themeName).isObject()) {
            applyOverrides(themesObj.value(m_themeName).toObject());
        }
    }
}

KTextEditor::Attribute::Ptr ThemePalette::makeAttribute(const StyleRule &rule, const QColor &selFg) const
{
    KTextEditor::Attribute::Ptr attr(new KTextEditor::Attribute());
    if (rule.color.isValid()) {
        attr->setForeground(QBrush(rule.color));
        attr->setSelectedForeground(QBrush(selFg.isValid() ? selFg : rule.color));
    }
    if (rule.bold == 1) {
        attr->setFontBold(true);
    } else if (rule.bold == 0) {
        attr->setFontBold(false);
    }
    if (rule.italic == 1) {
        attr->setFontItalic(true);
    } else if (rule.italic == 0) {
        attr->setFontItalic(false);
    }
    if (rule.underline == 1) {
        attr->setFontUnderline(true);
    }
    if (rule.strikeOut == 1) {
        attr->setFontStrikeOut(true);
    }
    return attr;
}

KTextEditor::Attribute::Ptr ThemePalette::attributeFor(const QString &type, const QStringList &modifiers) const
{
    if (type.isEmpty()) {
        return {};
    }

    QString cacheKey = type;
    if (!modifiers.isEmpty()) {
        cacheKey.append(QLatin1Char(':'));
        cacheKey.append(modifiers.join(QLatin1Char(',')));
    }
    auto cached = m_attrCache.constFind(cacheKey);
    if (cached != m_attrCache.constEnd()) {
        return cached.value();
    }

    auto baseIt = m_rules.constFind(type);
    if (baseIt == m_rules.constEnd()) {
        return {};
    }

    StyleRule merged = baseIt.value();

    // Apply `type.modifier` overrides (e.g., `variable.readonly`, `function.definition`)
    for (const QString &mod : modifiers) {
        const QString comboKey = type + QLatin1Char('.') + mod;
        auto modIt = m_rules.constFind(comboKey);
        if (modIt != m_rules.constEnd()) {
            const StyleRule &ov = modIt.value();
            if (ov.color.isValid()) {
                merged.color = ov.color;
            }
            if (ov.bold != -1) {
                merged.bold = ov.bold;
            }
            if (ov.italic != -1) {
                merged.italic = ov.italic;
            }
            if (ov.underline != -1) {
                merged.underline = ov.underline;
            }
            if (ov.strikeOut != -1) {
                merged.strikeOut = ov.strikeOut;
            }
        }
        // Global semantic modifiers
        if (mod == QStringLiteral("deprecated")) {
            merged.strikeOut = 1;
        } else if (mod == QStringLiteral("async") && (type == QStringLiteral("function") || type == QStringLiteral("method"))) {
            merged.italic = 1;
        } else if (mod == QStringLiteral("static") && merged.italic == -1) {
            merged.italic = 1;
        }
    }

    KTextEditor::Attribute::Ptr attr = makeAttribute(merged, m_selectedFg);
    m_attrCache.insert(cacheKey, attr);
    return attr;
}
