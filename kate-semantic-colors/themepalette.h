#pragma once

#include <KSyntaxHighlighting/Theme>
#include <KTextEditor/Attribute>

#include <QColor>
#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>

class ThemePalette
{
public:
    ThemePalette() = default;

    // Builds semantic token attributes adapted harmoniously to `theme` + optional user JSON overrides.
    void rebuild(const KSyntaxHighlighting::Theme &theme, const QString &userConfigPath = QString());

    // Returns the cached KTextEditor::Attribute::Ptr for a given semantic token type & modifiers.
    KTextEditor::Attribute::Ptr attributeFor(const QString &type, const QStringList &modifiers) const;

    QString themeName() const { return m_themeName; }
    bool isDark() const { return m_isDark; }

    static QString defaultUserConfigPath();
    static QString sampleUserConfigJson();

private:
    struct StyleRule {
        QColor color;
        int bold = -1;      // -1 = inherit, 0 = false, 1 = true
        int italic = -1;    // -1 = inherit, 0 = false, 1 = true
        int underline = -1; // -1 = inherit, 0 = false, 1 = true
        int strikeOut = -1; // -1 = inherit, 0 = false, 1 = true
    };

    static QColor blend(const QColor &a, const QColor &b, qreal t);
    static QColor shiftHue(const QColor &c, int deltaHue, qreal satMult = 1.0, qreal lightDelta = 0.0);
    static QColor ensureContrast(const QColor &fg, const QColor &bg, bool isDark);
    static StyleRule parseRuleJson(const QJsonObject &obj);

    void applyOverrides(const QJsonObject &rulesObj);
    KTextEditor::Attribute::Ptr makeAttribute(const StyleRule &rule, const QColor &selFg) const;

    QString m_themeName;
    bool m_isDark = true;
    QColor m_bg;
    QColor m_normalFg;
    QColor m_selectedFg;

    QHash<QString, StyleRule> m_rules;
    mutable QHash<QString, KTextEditor::Attribute::Ptr> m_attrCache;
};
