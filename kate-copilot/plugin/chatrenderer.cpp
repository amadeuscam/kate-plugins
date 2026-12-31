#include "chatrenderer.h"

#include <KSyntaxHighlighting/AbstractHighlighter>
#include <KSyntaxHighlighting/Definition>
#include <KSyntaxHighlighting/Format>
#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/State>
#include <KTextEditor/Editor>

#include <QFileInfo>
#include <QFontDatabase>
#include <QHash>
#include <QRegularExpression>
#include <QUrl>
#include <QtMath>
#include <algorithm>

namespace KateCopilotUI
{

namespace
{

QColor validOr(const QColor &candidate, const QColor &fallback)
{
    return (candidate.isValid() && candidate.alpha() > 0) ? candidate : fallback;
}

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
    const qreal hi = qMax(l1, l2);
    const qreal lo = qMin(l1, l2);
    return (hi + 0.05) / (lo + 0.05);
}

QColor ensureContrast(const QColor &fg, const QColor &bg, qreal minRatio, bool darkBg)
{
    if (contrastRatio(fg, bg) >= minRatio) {
        return fg;
    }
    QColor target = darkBg ? QColor(Qt::white) : QColor(Qt::black);
    QColor cur = fg;
    for (int step = 1; step <= 8; ++step) {
        cur = blendColors(fg, target, step * 0.12);
        if (contrastRatio(cur, bg) >= minRatio) {
            return cur;
        }
    }
    return cur;
}

QString cssHex(const QColor &c)
{
    return c.name(QColor::HexRgb);
}

QString monoFontFamilyCss(const QFont &font)
{
    QString fam = font.family().trimmed();
    fam.replace(QLatin1Char('\''), QString());
    fam.replace(QLatin1Char('"'), QString());
    if (fam.isEmpty()) {
        return QStringLiteral("'JetBrains Mono', 'Fira Code', monospace");
    }
    return QStringLiteral("'%1', monospace").arg(fam);
}

QString normalizeLanguageName(const QString &rawHint)
{
    QString token = rawHint.trimmed();
    // Strip info-string extras like: python title="foo.py" or py {1-3}
    static const QRegularExpression wsRe(QStringLiteral("[\\s{]"));
    const int cut = token.indexOf(wsRe);
    if (cut > 0) {
        token = token.left(cut);
    }
    return token.trimmed();
}

KSyntaxHighlighting::Definition resolveDefinition(const KSyntaxHighlighting::Repository &repo,
                                                  const QString &langHint,
                                                  const QString &fallbackMode)
{
    auto tryLookup = [&](const QString &name) -> KSyntaxHighlighting::Definition {
        if (name.isEmpty()) {
            return {};
        }
        static const QHash<QString, QString> aliases = {
            {QStringLiteral("py"), QStringLiteral("Python")},
            {QStringLiteral("python"), QStringLiteral("Python")},
            {QStringLiteral("python3"), QStringLiteral("Python")},
            {QStringLiteral("py3"), QStringLiteral("Python")},
            {QStringLiteral("js"), QStringLiteral("JavaScript")},
            {QStringLiteral("javascript"), QStringLiteral("JavaScript")},
            {QStringLiteral("mjs"), QStringLiteral("JavaScript")},
            {QStringLiteral("cjs"), QStringLiteral("JavaScript")},
            {QStringLiteral("jsx"), QStringLiteral("JavaScript React (JSX)")},
            {QStringLiteral("ts"), QStringLiteral("TypeScript")},
            {QStringLiteral("typescript"), QStringLiteral("TypeScript")},
            {QStringLiteral("tsx"), QStringLiteral("TypeScript React (TSX)")},
            {QStringLiteral("cpp"), QStringLiteral("C++")},
            {QStringLiteral("c++"), QStringLiteral("C++")},
            {QStringLiteral("cxx"), QStringLiteral("C++")},
            {QStringLiteral("cc"), QStringLiteral("C++")},
            {QStringLiteral("hpp"), QStringLiteral("C++")},
            {QStringLiteral("h"), QStringLiteral("C")},
            {QStringLiteral("c"), QStringLiteral("C")},
            {QStringLiteral("rs"), QStringLiteral("Rust")},
            {QStringLiteral("rust"), QStringLiteral("Rust")},
            {QStringLiteral("sh"), QStringLiteral("Bash")},
            {QStringLiteral("bash"), QStringLiteral("Bash")},
            {QStringLiteral("shell"), QStringLiteral("Bash")},
            {QStringLiteral("zsh"), QStringLiteral("Zsh")},
            {QStringLiteral("fish"), QStringLiteral("Fish")},
            {QStringLiteral("yml"), QStringLiteral("YAML")},
            {QStringLiteral("yaml"), QStringLiteral("YAML")},
            {QStringLiteral("json"), QStringLiteral("JSON")},
            {QStringLiteral("jsonc"), QStringLiteral("JSON")},
            {QStringLiteral("toml"), QStringLiteral("TOML")},
            {QStringLiteral("ini"), QStringLiteral("INI Files")},
            {QStringLiteral("md"), QStringLiteral("Markdown")},
            {QStringLiteral("markdown"), QStringLiteral("Markdown")},
            {QStringLiteral("html"), QStringLiteral("HTML")},
            {QStringLiteral("htm"), QStringLiteral("HTML")},
            {QStringLiteral("xml"), QStringLiteral("XML")},
            {QStringLiteral("svg"), QStringLiteral("XML")},
            {QStringLiteral("css"), QStringLiteral("CSS")},
            {QStringLiteral("scss"), QStringLiteral("SCSS")},
            {QStringLiteral("sql"), QStringLiteral("SQL")},
            {QStringLiteral("postgresql"), QStringLiteral("SQL (PostgreSQL)")},
            {QStringLiteral("postgres"), QStringLiteral("SQL (PostgreSQL)")},
            {QStringLiteral("dockerfile"), QStringLiteral("Dockerfile")},
            {QStringLiteral("docker"), QStringLiteral("Dockerfile")},
            {QStringLiteral("go"), QStringLiteral("Go")},
            {QStringLiteral("golang"), QStringLiteral("Go")},
            {QStringLiteral("java"), QStringLiteral("Java")},
            {QStringLiteral("kt"), QStringLiteral("Kotlin")},
            {QStringLiteral("kotlin"), QStringLiteral("Kotlin")},
            {QStringLiteral("cs"), QStringLiteral("C#")},
            {QStringLiteral("csharp"), QStringLiteral("C#")},
            {QStringLiteral("rb"), QStringLiteral("Ruby")},
            {QStringLiteral("ruby"), QStringLiteral("Ruby")},
            {QStringLiteral("php"), QStringLiteral("PHP/PHP")},
            {QStringLiteral("lua"), QStringLiteral("Lua")},
            {QStringLiteral("cmake"), QStringLiteral("CMake")},
            {QStringLiteral("makefile"), QStringLiteral("Makefile")},
            {QStringLiteral("make"), QStringLiteral("Makefile")},
            {QStringLiteral("diff"), QStringLiteral("Diff")},
            {QStringLiteral("patch"), QStringLiteral("Diff")},
            {QStringLiteral("graphql"), QStringLiteral("GraphQL")},
            {QStringLiteral("gql"), QStringLiteral("GraphQL")},
            {QStringLiteral("nix"), QStringLiteral("Nix")},
            {QStringLiteral("zig"), QStringLiteral("Zig")},
            {QStringLiteral("swift"), QStringLiteral("Swift")},
            {QStringLiteral("dart"), QStringLiteral("Dart")},
            {QStringLiteral("r"), QStringLiteral("R Script")},
            {QStringLiteral("tex"), QStringLiteral("LaTeX")},
            {QStringLiteral("latex"), QStringLiteral("LaTeX")},
            {QStringLiteral("ps1"), QStringLiteral("PowerShell")},
            {QStringLiteral("powershell"), QStringLiteral("PowerShell")},
            {QStringLiteral("env"), QStringLiteral("Bash")},
            {QStringLiteral("dotenv"), QStringLiteral("Bash")},
        };

        const QString lower = name.toLower();
        if (lower == QStringLiteral("text") || lower == QStringLiteral("plaintext") || lower == QStringLiteral("txt")) {
            return {};
        }

        if (const auto it = aliases.constFind(lower); it != aliases.constEnd()) {
            auto def = repo.definitionForName(it.value());
            if (def.isValid()) {
                return def;
            }
        }

        auto def = repo.definitionForName(name);
        if (def.isValid()) {
            return def;
        }
        def = repo.definitionForFileName(QStringLiteral("file.") + lower);
        if (def.isValid()) {
            return def;
        }
        return {};
    };

    const QString cleaned = normalizeLanguageName(langHint);
    if (!cleaned.isEmpty()) {
        return tryLookup(cleaned);
    }
    if (!fallbackMode.isEmpty() && fallbackMode != QStringLiteral("Normal") && fallbackMode != QStringLiteral("None")) {
        return tryLookup(fallbackMode);
    }
    return {};
}

class HtmlSyntaxHighlighter final : public KSyntaxHighlighting::AbstractHighlighter
{
public:
    QString highlight(const QString &code,
                      const KSyntaxHighlighting::Definition &def,
                      const KSyntaxHighlighting::Theme &theme)
    {
        setTheme(theme);
        setDefinition(def);
        m_theme = theme;
        m_out.clear();
        m_out.reserve(code.size() * 2);

        const QStringList lines = code.split(QLatin1Char('\n'));
        KSyntaxHighlighting::State state;
        for (int i = 0; i < lines.size(); ++i) {
            m_currentLine = lines.at(i);
            m_lastOffset = 0;
            state = highlightLine(m_currentLine, state);
            if (m_lastOffset < m_currentLine.size()) {
                m_out.append(escapeCodeText(m_currentLine.mid(m_lastOffset)));
            }
            if (i + 1 < lines.size()) {
                m_out.append(QLatin1Char('\n'));
            }
        }
        return m_out;
    }

protected:
    void applyFormat(int offset, int length, const KSyntaxHighlighting::Format &format) override
    {
        if (length <= 0 || offset < 0 || offset >= m_currentLine.size()) {
            return;
        }
        if (offset > m_lastOffset) {
            m_out.append(escapeCodeText(m_currentLine.mid(m_lastOffset, offset - m_lastOffset)));
        }
        const int clampedLen = qMin(length, m_currentLine.size() - offset);
        const QString piece = escapeCodeText(m_currentLine.mid(offset, clampedLen));
        m_lastOffset = offset + clampedLen;

        if (!format.isValid() || format.isDefaultTextStyle(m_theme)) {
            m_out.append(piece);
            return;
        }

        QString style;
        if (format.hasTextColor(m_theme)) {
            const QColor c = format.textColor(m_theme);
            if (c.isValid()) {
                style.append(QStringLiteral("color:%1;").arg(cssHex(c)));
            }
        }
        if (format.hasBackgroundColor(m_theme)) {
            const QColor bg = format.backgroundColor(m_theme);
            if (bg.isValid()) {
                style.append(QStringLiteral("background-color:%1;").arg(cssHex(bg)));
            }
        }
        if (format.isBold(m_theme)) {
            style.append(QStringLiteral("font-weight:bold;"));
        }
        if (format.isItalic(m_theme)) {
            style.append(QStringLiteral("font-style:italic;"));
        }
        if (format.isUnderline(m_theme) && format.isStrikeThrough(m_theme)) {
            style.append(QStringLiteral("text-decoration:underline line-through;"));
        } else if (format.isUnderline(m_theme)) {
            style.append(QStringLiteral("text-decoration:underline;"));
        } else if (format.isStrikeThrough(m_theme)) {
            style.append(QStringLiteral("text-decoration:line-through;"));
        }

        if (style.isEmpty()) {
            m_out.append(piece);
        } else {
            m_out.append(QStringLiteral("<span style=\"%1\">%2</span>").arg(style, piece));
        }
    }

private:
    static QString escapeCodeText(QString s)
    {
        s.replace(QLatin1Char('\t'), QStringLiteral("    "));
        return s.toHtmlEscaped();
    }

    KSyntaxHighlighting::Theme m_theme;
    QString m_currentLine;
    QString m_out;
    int m_lastOffset = 0;
};

QString formatInlineMarkdown(const QString &text, const EditorPalette &pal)
{
    if (text.isEmpty()) {
        return QString();
    }

    // 1. Protect inline code spans (`...` or ``...``) before escaping / styling
    QStringList codePlaceholders;
    QString working;
    working.reserve(text.size() + 32);

    const QString monoCss = monoFontFamilyCss(pal.monoFont);
    const QString inlineCodeStyle = QStringLiteral(
                                        "background-color:%1; color:%2; font-family:%3; font-size:12px;")
                                        .arg(cssHex(pal.inlineCodeBg), cssHex(pal.inlineCodeFg), monoCss);

    int pos = 0;
    const int len = text.size();
    while (pos < len) {
        if (text.at(pos) == QLatin1Char('`')) {
            int ticks = 0;
            while (pos + ticks < len && text.at(pos + ticks) == QLatin1Char('`')) {
                ++ticks;
            }
            const QString delim(ticks, QLatin1Char('`'));
            const int end = text.indexOf(delim, pos + ticks);
            if (end != -1) {
                QString codeSpan = text.mid(pos + ticks, end - (pos + ticks));
                if (ticks > 1 && codeSpan.startsWith(QLatin1Char(' ')) && codeSpan.endsWith(QLatin1Char(' '))
                    && codeSpan.size() >= 2) {
                    codeSpan = codeSpan.mid(1, codeSpan.size() - 2);
                }
                const int idx = codePlaceholders.size();
                codePlaceholders.append(
                    QStringLiteral("<code style=\"%1\">&nbsp;%2&nbsp;</code>")
                        .arg(inlineCodeStyle, codeSpan.toHtmlEscaped()));
                working.append(QStringLiteral("\x01CODE%1\x02").arg(idx));
                pos = end + ticks;
                continue;
            }
        }
        working.append(text.at(pos));
        ++pos;
    }

    // 2. HTML-escape non-code text
    QString out = working.toHtmlEscaped();

    // 3. Markdown links [label](https://...)
    static const QRegularExpression linkRe(QStringLiteral("\\[([^\\]\\n]+)\\]\\((https?://[^\\s\\)]+)\\)"));
    {
        QString rebuilt;
        rebuilt.reserve(out.size() + 32);
        int last = 0;
        auto it = linkRe.globalMatch(out);
        while (it.hasNext()) {
            const auto m = it.next();
            rebuilt.append(out.mid(last, m.capturedStart() - last));
            rebuilt.append(QStringLiteral("<a href=\"%1\" style=\"color:%2; text-decoration:underline;\">%3</a>")
                               .arg(m.captured(2), cssHex(pal.accentText), m.captured(1)));
            last = m.capturedEnd();
        }
        rebuilt.append(out.mid(last));
        out = rebuilt;
    }

    // 4. Bold + italic, bold, strikethrough, italic
    static const QRegularExpression boldItalicRe(QStringLiteral("\\*\\*\\*([^\\*\\n]+?)\\*\\*\\*"));
    static const QRegularExpression boldRe(QStringLiteral("\\*\\*([^\\*\\n]+?)\\*\\*"));
    static const QRegularExpression strikeRe(QStringLiteral("~~([^~\\n]+?)~~"));
    static const QRegularExpression italicRe(QStringLiteral("(?<!\\*)\\*(?!\\s)([^\\*\\n]+?)(?<!\\s)\\*(?!\\*)"));

    out.replace(boldItalicRe, QStringLiteral("<b><i>\\1</i></b>"));
    out.replace(boldRe, QStringLiteral("<b>\\1</b>"));
    out.replace(strikeRe, QStringLiteral("<s>\\1</s>"));
    out.replace(italicRe, QStringLiteral("<i>\\1</i>"));

    // 5. Restore protected inline code chips
    for (int i = 0; i < codePlaceholders.size(); ++i) {
        out.replace(QStringLiteral("\x01CODE%1\x02").arg(i), codePlaceholders.at(i));
    }
    return out;
}

bool isTableSeparatorLine(const QString &line)
{
    QString trimmed = line.trimmed();
    if (!trimmed.contains(QLatin1Char('-')) || !trimmed.contains(QLatin1Char('|'))) {
        return false;
    }
    if (trimmed.startsWith(QLatin1Char('|'))) {
        trimmed = trimmed.mid(1);
    }
    if (trimmed.endsWith(QLatin1Char('|'))) {
        trimmed.chop(1);
    }
    const QStringList cells = trimmed.split(QLatin1Char('|'));
    if (cells.isEmpty()) {
        return false;
    }
    static const QRegularExpression sepCellRe(QStringLiteral("^\\s*:?-{2,}:?\\s*$"));
    for (const QString &c : cells) {
        if (!sepCellRe.match(c).hasMatch()) {
            return false;
        }
    }
    return true;
}

QStringList splitTableRow(const QString &line)
{
    QString trimmed = line.trimmed();
    if (trimmed.startsWith(QLatin1Char('|'))) {
        trimmed = trimmed.mid(1);
    }
    if (trimmed.endsWith(QLatin1Char('|'))) {
        trimmed.chop(1);
    }
    QStringList parts = trimmed.split(QLatin1Char('|'));
    for (QString &p : parts) {
        p = p.trimmed();
    }
    return parts;
}

QString renderCodeBlockCard(const QString &code,
                            const QString &langHint,
                            int blockIndex,
                            bool isStreamingUnclosed,
                            bool isCopied,
                            const EditorPalette &pal,
                            const QString &fallbackCodeLanguage)
{
    const QString cleanedLang = normalizeLanguageName(langHint);
    const QString displayLang = cleanedLang.isEmpty() ? QStringLiteral("code") : cleanedLang.toLower();
    const int lineCount = code.isEmpty() ? 0 : (code.count(QLatin1Char('\n')) + 1);
    const QString lineBadge = (lineCount == 1)
        ? QStringLiteral("1 line")
        : QStringLiteral("%1 lines").arg(lineCount);

    QString highlighted = highlightCodeToHtml(code, cleanedLang, pal, fallbackCodeLanguage);
    if (isStreamingUnclosed) {
        highlighted.append(QStringLiteral("<span style=\"color:%1;\">▍</span>").arg(cssHex(pal.accent)));
    }
    const QString monoCss = monoFontFamilyCss(pal.monoFont);
    const int codePt = qBound(9, pal.monoFont.pointSize() > 0 ? pal.monoFont.pointSize() - 1 : 10, 13);

    QString actionsHtml;
    if (isStreamingUnclosed) {
        actionsHtml = QStringLiteral("<span style=\"color:%1;\">●</span>&nbsp;<span style=\"color:%2; font-style:italic;\">streaming…</span>")
                          .arg(cssHex(pal.accent), cssHex(pal.mutedFg));
    } else {
        const QString copyText = isCopied ? QStringLiteral("✓ Copied") : QStringLiteral("Copy");
        const QString copyColor = isCopied ? cssHex(pal.successFg) : cssHex(pal.mutedFg);
        actionsHtml = QStringLiteral(
                          "<a href=\"copilot://apply/%1\" style=\"color:%2; text-decoration:none; font-weight:600;\">✓ Apply</a>"
                          "&nbsp;&nbsp;<span style=\"color:%5;\">·</span>&nbsp;&nbsp;"
                          "<a href=\"copilot://replace/%1\" style=\"color:%3; text-decoration:none;\">Replace</a>"
                          "&nbsp;&nbsp;<span style=\"color:%5;\">·</span>&nbsp;&nbsp;"
                          "<a href=\"copilot://insert/%1\" style=\"color:%3; text-decoration:none;\">Insert</a>"
                          "&nbsp;&nbsp;<span style=\"color:%5;\">·</span>&nbsp;&nbsp;"
                          "<a href=\"copilot://copy/%1\" style=\"color:%4; text-decoration:none; font-weight:%6;\">%7</a>")
                          .arg(blockIndex)
                          .arg(cssHex(pal.accentText),
                               cssHex(pal.mutedFg),
                               copyColor,
                               cssHex(pal.strongBorder),
                               isCopied ? QStringLiteral("600") : QStringLiteral("400"),
                               copyText);
    }

    return QStringLiteral(
               "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
               "style=\"margin-top:7px; margin-bottom:8px; border:1px solid %1; background-color:%2;\">"
               "<tr>"
               "<td style=\"background-color:%3; border-bottom:1px solid %1; padding:5px 9px; font-size:11px;\">"
               "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\"><tr>"
               "<td align=\"left\" style=\"color:%4;\">"
               "<span style=\"color:%5;\">●</span>&nbsp;"
               "<b style=\"color:%6; text-transform:uppercase; font-size:10px;\">%7</b>"
               "&nbsp;&nbsp;<span style=\"color:%4; font-size:10px;\">%8</span>"
               "</td>"
               "<td align=\"right\" style=\"font-size:11px;\">%9</td>"
               "</tr></table>"
               "</td>"
               "</tr>"
               "<tr>"
               "<td style=\"background-color:%2; padding:8px 10px;\">"
               "<pre style=\"margin:0; font-family:%10; font-size:%11pt; color:%6; white-space:pre-wrap;\">%12</pre>"
               "</td>"
               "</tr>"
               "</table>")
        .arg(cssHex(pal.border),
             cssHex(pal.codeBg),
             cssHex(pal.codeHeaderBg),
             cssHex(pal.mutedFg),
             cssHex(pal.accent),
             cssHex(pal.editorFg),
             displayLang.toHtmlEscaped(),
             lineBadge,
             actionsHtml,
             monoCss)
        .arg(codePt)
        .arg(highlighted);
}

} // namespace

QColor blendColors(const QColor &base, const QColor &overlay, qreal ratio)
{
    const qreal t = qBound<qreal>(0.0, ratio, 1.0);
    return QColor::fromRgbF(base.redF() * (1.0 - t) + overlay.redF() * t,
                            base.greenF() * (1.0 - t) + overlay.greenF() * t,
                            base.blueF() * (1.0 - t) + overlay.blueF() * t);
}

EditorPalette EditorPalette::fromEditor(const QPalette &fallbackPalette)
{
    EditorPalette p;
    KTextEditor::Editor *editor = KTextEditor::Editor::instance();
    if (editor) {
        p.theme = editor->theme();
        p.monoFont = editor->font();
    }
    if (p.monoFont.family().isEmpty()) {
        p.monoFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    }

    const bool hasTheme = p.theme.isValid();
    p.themeName = hasTheme ? p.theme.name() : QStringLiteral("System");

    const QColor fbBg = fallbackPalette.color(QPalette::Base);
    const QColor fbFg = fallbackPalette.color(QPalette::Text);
    const QColor fbAccent = fallbackPalette.color(QPalette::Highlight);

    p.editorBg = hasTheme ? validOr(QColor(p.theme.editorColor(KSyntaxHighlighting::Theme::BackgroundColor)), fbBg) : fbBg;
    p.editorFg = hasTheme ? validOr(QColor(p.theme.textColor(KSyntaxHighlighting::Theme::Normal)), fbFg) : fbFg;
    p.isDark = p.editorBg.lightness() < 128;

    const QColor iconBorder = hasTheme
        ? validOr(QColor(p.theme.editorColor(KSyntaxHighlighting::Theme::IconBorder)), p.editorBg)
        : p.editorBg;
    const QColor currentLine = hasTheme
        ? validOr(QColor(p.theme.editorColor(KSyntaxHighlighting::Theme::CurrentLine)),
                  p.isDark ? p.editorBg.lighter(118) : p.editorBg.darker(104))
        : (p.isDark ? p.editorBg.lighter(118) : p.editorBg.darker(104));

    // Ensure noticeable but tasteful surface layering even if theme uses identical bg/iconBorder
    const QColor contrastLift = p.isDark ? QColor(Qt::white) : QColor(Qt::black);
    p.panelBg = (iconBorder != p.editorBg)
        ? blendColors(p.editorBg, iconBorder, 0.55)
        : blendColors(p.editorBg, contrastLift, p.isDark ? 0.03 : 0.025);

    p.cardBg = (currentLine != p.editorBg)
        ? blendColors(p.editorBg, currentLine, 0.65)
        : blendColors(p.editorBg, contrastLift, p.isDark ? 0.045 : 0.03);

    p.inputBg = p.isDark
        ? blendColors(p.editorBg, QColor(Qt::black), 0.16)
        : blendColors(p.editorBg, QColor(Qt::white), 0.50);

    p.codeBg = p.editorBg;
    p.codeHeaderBg = (currentLine != p.editorBg)
        ? blendColors(p.editorBg, currentLine, 0.92)
        : blendColors(p.editorBg, contrastLift, p.isDark ? 0.075 : 0.055);
    if (contrastRatio(p.codeHeaderBg, p.codeBg) < 1.07) {
        p.codeHeaderBg = blendColors(p.codeBg, contrastLift, p.isDark ? 0.07 : 0.05);
    }

    p.border = blendColors(p.editorBg, p.editorFg, p.isDark ? 0.14 : 0.16);
    p.strongBorder = blendColors(p.editorBg, p.editorFg, p.isDark ? 0.25 : 0.26);

    QColor rawAccent = fbAccent;
    if (hasTheme) {
        const QColor fnCol = QColor(p.theme.textColor(KSyntaxHighlighting::Theme::Function));
        const QColor infoCol = QColor(p.theme.textColor(KSyntaxHighlighting::Theme::Information));
        const QColor kwCol = QColor(p.theme.textColor(KSyntaxHighlighting::Theme::Keyword));
        if (fnCol.isValid() && fnCol.saturation() >= 45) {
            rawAccent = fnCol;
        } else if (infoCol.isValid() && infoCol.saturation() >= 45) {
            rawAccent = infoCol;
        } else if (kwCol.isValid() && kwCol.saturation() >= 45) {
            rawAccent = kwCol;
        }
    }
    p.accent = rawAccent;
    p.accentHover = p.isDark ? p.accent.lighter(114) : p.accent.darker(112);
    p.accentSoftBg = blendColors(p.editorBg, p.accent, p.isDark ? 0.14 : 0.11);
    p.accentBorder = blendColors(p.editorBg, p.accent, p.isDark ? 0.45 : 0.42);
    p.accentText = ensureContrast(p.accent, p.cardBg, 4.2, p.isDark);
    p.buttonFg = (relativeLuminance(p.accent) > 0.42) ? QColor(QStringLiteral("#0b0f17")) : QColor(Qt::white);

    p.userBg = blendColors(p.editorBg, p.accent, p.isDark ? 0.12 : 0.09);
    p.userBorder = blendColors(p.editorBg, p.accent, p.isDark ? 0.34 : 0.30);

    const QColor rawH1 = hasTheme ? validOr(QColor(p.theme.textColor(KSyntaxHighlighting::Theme::Function)), p.accent) : p.accent;
    const QColor rawH2 = hasTheme ? validOr(QColor(p.theme.textColor(KSyntaxHighlighting::Theme::Keyword)), p.accent) : p.accent;
    const QColor rawH3 = hasTheme ? validOr(QColor(p.theme.textColor(KSyntaxHighlighting::Theme::BuiltIn)), p.editorFg) : p.editorFg;
    p.heading1 = ensureContrast(rawH1, p.cardBg, 4.2, p.isDark);
    p.heading2 = ensureContrast(rawH2, p.cardBg, 4.2, p.isDark);
    p.heading3 = ensureContrast(rawH3, p.cardBg, 4.2, p.isDark);

    p.inlineCodeBg = blendColors(p.cardBg, p.codeHeaderBg, 0.85);
    if (contrastRatio(p.inlineCodeBg, p.cardBg) < 1.06) {
        p.inlineCodeBg = blendColors(p.cardBg, contrastLift, p.isDark ? 0.09 : 0.06);
    }
    const QColor rawInlineFg = hasTheme
        ? validOr(QColor(p.theme.textColor(KSyntaxHighlighting::Theme::Function)), p.accentText)
        : p.accentText;
    p.inlineCodeFg = ensureContrast(rawInlineFg, p.inlineCodeBg, 4.2, p.isDark);

    const QColor rawComment = hasTheme
        ? validOr(QColor(p.theme.textColor(KSyntaxHighlighting::Theme::Comment)),
                  blendColors(p.editorFg, p.editorBg, 0.42))
        : blendColors(p.editorFg, p.editorBg, 0.42);
    p.mutedFg = ensureContrast(rawComment, p.cardBg, 3.0, p.isDark);

    p.blockquoteBg = blendColors(p.cardBg, p.accent, p.isDark ? 0.07 : 0.05);
    p.tableHeaderBg = p.codeHeaderBg;
    p.tableStripeBg = blendColors(p.cardBg, p.codeHeaderBg, 0.35);

    const QColor rawOk = hasTheme
        ? validOr(QColor(p.theme.textColor(KSyntaxHighlighting::Theme::String)),
                  QColor(p.isDark ? QStringLiteral("#4ade80") : QStringLiteral("#15803d")))
        : QColor(p.isDark ? QStringLiteral("#4ade80") : QStringLiteral("#15803d"));
    p.successFg = ensureContrast(rawOk, p.editorBg, 4.2, p.isDark);
    p.successBg = blendColors(p.editorBg, p.successFg, p.isDark ? 0.16 : 0.13);

    const QColor rawErr = hasTheme
        ? validOr(QColor(p.theme.textColor(KSyntaxHighlighting::Theme::Error)),
                  QColor(p.isDark ? QStringLiteral("#fb7185") : QStringLiteral("#be123c")))
        : QColor(p.isDark ? QStringLiteral("#fb7185") : QStringLiteral("#be123c"));
    p.errorFg = ensureContrast(rawErr, p.editorBg, 4.2, p.isDark);
    p.errorBg = blendColors(p.editorBg, p.errorFg, p.isDark ? 0.15 : 0.11);
    p.errorBorder = blendColors(p.editorBg, p.errorFg, p.isDark ? 0.44 : 0.38);

    p.scrollbarHandle = blendColors(p.editorBg, p.editorFg, p.isDark ? 0.22 : 0.24);
    p.scrollbarHover = blendColors(p.editorBg, p.accent, p.isDark ? 0.55 : 0.50);

    return p;
}

QString highlightCodeToHtml(const QString &code,
                            const QString &languageHint,
                            const EditorPalette &pal,
                            const QString &fallbackMode)
{
    if (code.isEmpty()) {
        return QString();
    }
    KTextEditor::Editor *editor = KTextEditor::Editor::instance();
    if (editor && pal.theme.isValid()) {
        const auto &repo = editor->repository();
        const auto def = resolveDefinition(repo, languageHint, fallbackMode);
        if (def.isValid()) {
            HtmlSyntaxHighlighter hl;
            return hl.highlight(code, def, pal.theme);
        }
    }
    QString plain = code;
    plain.replace(QLatin1Char('\t'), QStringLiteral("    "));
    return plain.toHtmlEscaped();
}

int findCommittedMarkdownEnd(const QString &markdown, int startOffset)
{
    const int len = markdown.size();
    if (startOffset < 0) {
        startOffset = 0;
    }
    if (startOffset >= len) {
        return len;
    }

    static const QRegularExpression fenceOpenRe(QStringLiteral("^\\s{0,3}(`{3,}|~{3,})\\s*([^`]*)$"));
    static const QRegularExpression headingRe(QStringLiteral("^\\s{0,3}(#{1,6})\\s+(.+?)\\s*#*$"));
    static const QRegularExpression hrRe(QStringLiteral("^\\s{0,3}([-*_])(?:\\s*\\1){2,}\\s*$"));
    static const QRegularExpression ulRe(QStringLiteral("^(\\s*)[-*+•]\\s+(.*)$"));
    static const QRegularExpression olRe(QStringLiteral("^(\\s*)\\d+[.)]\\s+(.*)$"));
    static const QRegularExpression quoteRe(QStringLiteral("^\\s{0,3}>\\s?(.*)$"));

    struct LineSpan {
        int start = 0;
        int nextStart = 0;
        bool hasNewline = false;
        QString text;
    };

    QVector<LineSpan> lines;
    int p = startOffset;
    while (p < len) {
        const int nl = markdown.indexOf(QLatin1Char('\n'), p);
        LineSpan sp;
        sp.start = p;
        if (nl < 0) {
            sp.nextStart = len;
            sp.hasNewline = false;
            sp.text = markdown.mid(p);
            if (sp.text.endsWith(QLatin1Char('\r'))) {
                sp.text.chop(1);
            }
            lines.append(sp);
            break;
        }
        int contentEnd = nl;
        if (contentEnd > p && markdown.at(contentEnd - 1) == QLatin1Char('\r')) {
            --contentEnd;
        }
        sp.nextStart = nl + 1;
        sp.hasNewline = true;
        sp.text = markdown.mid(p, contentEnd - p);
        lines.append(sp);
        p = nl + 1;
    }

    // Only lines terminated by '\n' can be safely committed (except a closed </think> block)
    int completeCount = lines.size();
    while (completeCount > 0 && !lines.at(completeCount - 1).hasNewline) {
        --completeCount;
    }

    int committed = startOffset;
    int i = 0;
    while (i < lines.size()) {
        const LineSpan &cur = lines.at(i);
        const QString trimmed = cur.text.trimmed();

        // 0. Blank lines
        if (trimmed.isEmpty()) {
            if (!cur.hasNewline) {
                break;
            }
            committed = cur.nextStart;
            ++i;
            continue;
        }

        // 1. <think> ... </think> block (commit as soon as </think> arrives!)
        if (trimmed.startsWith(QStringLiteral("<think>"))) {
            const int closePos = markdown.indexOf(QStringLiteral("</think>"), cur.start);
            if (closePos < 0) {
                break; // Still streaming reasoning
            }
            int afterClose = closePos + 8;
            while (afterClose < len && (markdown.at(afterClose) == QLatin1Char(' ') || markdown.at(afterClose) == QLatin1Char('\t'))) {
                ++afterClose;
            }
            if (afterClose < len && markdown.at(afterClose) == QLatin1Char('\r')) {
                ++afterClose;
            }
            if (afterClose < len && markdown.at(afterClose) == QLatin1Char('\n')) {
                ++afterClose;
            }
            committed = afterClose;
            // Advance line index past afterClose
            while (i < lines.size() && lines.at(i).nextStart <= afterClose) {
                ++i;
            }
            if (i < lines.size() && lines.at(i).start < afterClose) {
                // Remaining text on the same line after </think> — re-anchor via recursion on remainder
                return findCommittedMarkdownEnd(markdown, afterClose);
            }
            continue;
        }

        if (i >= completeCount) {
            break;
        }

        // 2. Fenced code block
        if (const auto fm = fenceOpenRe.match(cur.text); fm.hasMatch()) {
            const QString fenceChars = fm.captured(1);
            const QChar fenceChar = fenceChars.at(0);
            const int fenceLen = fenceChars.size();
            int j = i + 1;
            bool closed = false;
            while (j < completeCount) {
                const QString jt = lines.at(j).text.trimmed();
                if (jt.size() >= fenceLen
                    && std::all_of(jt.cbegin(), jt.cend(), [fenceChar](QChar ch) { return ch == fenceChar; })) {
                    closed = true;
                    break;
                }
                ++j;
            }
            if (!closed) {
                break;
            }
            committed = lines.at(j).nextStart;
            i = j + 1;
            continue;
        }

        // 3. Heading or Horizontal Rule (single complete line)
        if (headingRe.match(cur.text).hasMatch() || hrRe.match(cur.text).hasMatch()) {
            committed = cur.nextStart;
            ++i;
            continue;
        }

        // 4. Markdown Table (commit only once terminated by a blank or non-table complete line)
        if (cur.text.contains(QLatin1Char('|'))) {
            if (i + 1 >= completeCount) {
                break; // Wait to see if next line is a |---| table separator
            }
            if (isTableSeparatorLine(lines.at(i + 1).text)) {
                int j = i + 2;
                while (j < completeCount
                       && !lines.at(j).text.trimmed().isEmpty()
                       && lines.at(j).text.contains(QLatin1Char('|'))) {
                    ++j;
                }
                if (j >= completeCount) {
                    break; // Table still receiving rows
                }
                committed = lines.at(j - 1).nextStart;
                i = j;
                continue;
            }
        }

        // 5. Blockquote (commit once terminated by a blank or non-quote line)
        if (quoteRe.match(cur.text).hasMatch()) {
            int j = i + 1;
            while (j < completeCount && quoteRe.match(lines.at(j).text).hasMatch()) {
                ++j;
            }
            if (j >= completeCount) {
                break;
            }
            committed = lines.at(j - 1).nextStart;
            i = j;
            continue;
        }

        // 6. Unordered / Ordered List (commit once terminated by blank line or different block)
        if (ulRe.match(cur.text).hasMatch() || olRe.match(cur.text).hasMatch()) {
            const bool isUl = ulRe.match(cur.text).hasMatch();
            int j = i + 1;
            while (j < completeCount) {
                const QString &lt = lines.at(j).text;
                if (lt.trimmed().isEmpty()) {
                    break;
                }
                const bool matchesSameList = isUl ? ulRe.match(lt).hasMatch() : olRe.match(lt).hasMatch();
                const bool isContinuation = lt.startsWith(QStringLiteral("  "))
                    && !fenceOpenRe.match(lt).hasMatch()
                    && !headingRe.match(lt).hasMatch()
                    && !ulRe.match(lt).hasMatch()
                    && !olRe.match(lt).hasMatch();
                if (!matchesSameList && !isContinuation) {
                    break;
                }
                ++j;
            }
            if (j >= completeCount) {
                break;
            }
            committed = lines.at(j - 1).nextStart;
            i = j;
            continue;
        }

        // 7. Normal paragraph (commit once terminated by blank line or start of a new block)
        int j = i + 1;
        while (j < completeCount) {
            const QString &lt = lines.at(j).text;
            if (lt.trimmed().isEmpty()
                || lt.trimmed().startsWith(QStringLiteral("<think>"))
                || fenceOpenRe.match(lt).hasMatch()
                || headingRe.match(lt).hasMatch()
                || hrRe.match(lt).hasMatch()
                || quoteRe.match(lt).hasMatch()
                || ulRe.match(lt).hasMatch()
                || olRe.match(lt).hasMatch()
                || (j + 1 < completeCount && lt.contains(QLatin1Char('|')) && isTableSeparatorLine(lines.at(j + 1).text))) {
                break;
            }
            ++j;
        }
        if (j >= completeCount) {
            break; // Current paragraph still streaming
        }
        committed = lines.at(j - 1).nextStart;
        i = j;
    }

    return committed;
}

QString stabilizeStreamingTail(const QString &tailMarkdown)
{
    if (tailMarkdown.isEmpty()) {
        return QString();
    }

    QString norm = tailMarkdown;
    norm.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    norm.replace(QLatin1Char('\r'), QLatin1Char('\n'));

    const QString trimmedAll = norm.trimmed();
    // Active <think> block already uses a constant-height 3-line rolling card
    if (trimmedAll.startsWith(QStringLiteral("<think>")) && !trimmedAll.contains(QStringLiteral("</think>"))) {
        return norm;
    }

    static const QRegularExpression fenceOpenRe(QStringLiteral("^\\s{0,3}(`{3,}|~{3,})\\s*([^`]*)$"));
    QStringList lines = norm.split(QLatin1Char('\n'));

    // Find first non-empty line
    int firstNonEmpty = 0;
    while (firstNonEmpty < lines.size() && lines.at(firstNonEmpty).trimmed().isEmpty()) {
        ++firstNonEmpty;
    }
    if (firstNonEmpty >= lines.size()) {
        return QString();
    }

    // Active unclosed fenced code block: strip a partial closing fence line like "``" or "~~" at the very bottom
    if (const auto fm = fenceOpenRe.match(lines.at(firstNonEmpty)); fm.hasMatch()) {
        const QChar fc = fm.captured(1).at(0);
        if (lines.size() > firstNonEmpty + 1) {
            const QString lastTrim = lines.last().trimmed();
            if (!lastTrim.isEmpty() && lastTrim.size() < fm.captured(1).size()
                && std::all_of(lastTrim.cbegin(), lastTrim.cend(), [fc](QChar ch) { return ch == fc; })) {
                lines.removeLast();
            }
        }
        return lines.join(QLatin1Char('\n'));
    }

    // Drop half-typed structural prefixes on the very last line so they don't flash raw before resolving
    const QString lastTrim = lines.last().trimmed();
    static const QRegularExpression bareHeadingOrFenceRe(QStringLiteral("^(#{1,6}|`{1,3}|~{1,3}|>|[-*+])$"));
    static const QRegularExpression partialTableSepRe(QStringLiteral("^\\|?[\\s:\\-|]+$"));
    if (bareHeadingOrFenceRe.match(lastTrim).hasMatch()) {
        lines.removeLast();
        if (lines.isEmpty()) {
            return QString();
        }
    } else if (lines.size() >= 2
               && lines.at(lines.size() - 2).contains(QLatin1Char('|'))
               && !isTableSeparatorLine(lines.last())
               && partialTableSepRe.match(lastTrim).hasMatch()
               && (lastTrim.contains(QLatin1Char('-')) || lastTrim == QStringLiteral("|"))) {
        // Hold partial "|---" separator line until complete
        lines.removeLast();
    }

    // Stabilize unclosed inline formatting on the last non-empty line so **bold** and `code` never snap
    int lastIdx = lines.size() - 1;
    while (lastIdx >= 0 && lines.at(lastIdx).trimmed().isEmpty()) {
        --lastIdx;
    }
    if (lastIdx >= 0) {
        QString line = lines.at(lastIdx);
        // Strip bare trailing unclosed openers (e.g. "word **" or "word `" or "word ~~")
        static const QRegularExpression danglingOpenerRe(QStringLiteral("(^|\\s)(\\*\\*\\*|\\*\\*|\\*|~~|`)$"));
        line.remove(danglingOpenerRe);

        // Count backticks to see if we're inside an open inline code span
        int backticks = 0;
        for (QChar ch : std::as_const(line)) {
            if (ch == QLatin1Char('`')) {
                ++backticks;
            }
        }
        if (backticks % 2 == 1) {
            line.append(QLatin1Char('`'));
        } else {
            // Outside backticks, auto-close unclosed **bold** or ~~strike~~
            bool inCode = false;
            int boldCount = 0;
            int strikeCount = 0;
            for (int k = 0; k < line.size(); ++k) {
                if (line.at(k) == QLatin1Char('`')) {
                    inCode = !inCode;
                } else if (!inCode && k + 1 < line.size() && line.at(k) == QLatin1Char('*') && line.at(k + 1) == QLatin1Char('*')) {
                    ++boldCount;
                    ++k;
                } else if (!inCode && k + 1 < line.size() && line.at(k) == QLatin1Char('~') && line.at(k + 1) == QLatin1Char('~')) {
                    ++strikeCount;
                    ++k;
                }
            }
            if (boldCount % 2 == 1) {
                line.append(QStringLiteral("**"));
            }
            if (strikeCount % 2 == 1) {
                line.append(QStringLiteral("~~"));
            }
        }
        lines[lastIdx] = line;
    }

    return lines.join(QLatin1Char('\n'));
}

QString renderThinkingStatusHtml(const EditorPalette &pal,
                                 int animFrame,
                                 const QString &wordStats,
                                 int turnIndex,
                                 bool expanded,
                                 const QString &expandedBody)
{
    static const QStringList spinnerFrames = {
        QStringLiteral("⠋"),
        QStringLiteral("⠙"),
        QStringLiteral("⠹"),
        QStringLiteral("⠸"),
        QStringLiteral("⠼"),
        QStringLiteral("⠴"),
        QStringLiteral("⠦"),
        QStringLiteral("⠧"),
        QStringLiteral("⠇"),
        QStringLiteral("⠏"),
    };
    const int frame = qAbs(animFrame) % spinnerFrames.size();
    const QString &spin = spinnerFrames.at(frame);

    // Smooth breathing pulse (0.0 -> 1.0 -> 0.0 across 10 frames)
    const int distFromMid = qAbs(frame - 5);
    const qreal pulse = 1.0 - (distFromMid / 5.0);
    const QColor barColor = blendColors(pal.accent, pal.accentBorder, 0.42 * (1.0 - pulse));
    const QColor borderColor = blendColors(pal.border, pal.accentBorder, 0.55 * pulse);

    // Smooth 3-dot traveling wave (fixed character widths -> zero horizontal jitter)
    const int wavePos = (frame / 2) % 3;
    const QColor dotBright = pal.accent;
    const QColor dotMid = blendColors(pal.accent, pal.mutedFg, 0.55);
    const QColor dotDim = pal.border;
    auto dotColor = [&](int idx) -> QString {
        if (idx == wavePos) {
            return cssHex(dotBright);
        }
        if ((idx + 1) % 3 == wavePos) {
            return cssHex(dotMid);
        }
        return cssHex(dotDim);
    };
    const QString dotsHtml = QStringLiteral(
                                 "<span style=\"font-size:9px; color:%1;\">●</span>&nbsp;"
                                 "<span style=\"font-size:9px; color:%2;\">●</span>&nbsp;"
                                 "<span style=\"font-size:9px; color:%3;\">●</span>")
                                 .arg(dotColor(0), dotColor(1), dotColor(2));

    const QString statsHtml = wordStats.isEmpty()
        ? QString()
        : QStringLiteral("&nbsp;&nbsp;<span style=\"font-weight:400; color:%1;\">(%2)</span>")
              .arg(cssHex(pal.mutedFg), wordStats.toHtmlEscaped());

    QString toggleHtml;
    if (turnIndex >= 0 && !wordStats.isEmpty()) {
        toggleHtml = QStringLiteral(
                         "<a href=\"copilot://togglethink/%1\" style=\"color:%2; text-decoration:none; font-weight:600; font-size:11px;\">%3</a>")
                         .arg(turnIndex)
                         .arg(cssHex(pal.accentText), expanded ? QStringLiteral("Hide ▴") : QStringLiteral("Show ▾"));
    }

    QString bodyRowHtml;
    if (expanded) {
        const QString escapedBody = expandedBody.isEmpty()
            ? QStringLiteral("…")
            : expandedBody.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
        bodyRowHtml = QStringLiteral(
                          "<div style=\"margin-top:6px; padding-top:6px; border-top:1px solid %1; "
                          "font-size:11px; color:%2; font-style:italic; line-height:1.4;\">%3</div>")
                          .arg(cssHex(pal.border), cssHex(pal.mutedFg), escapedBody);
    }

    return QStringLiteral(
               "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
               "style=\"margin-top:4px; margin-bottom:8px; border:1px solid %1; background-color:%2;\">"
               "<tr>"
               "<td width=\"3\" style=\"background-color:%3;\"></td>"
               "<td style=\"padding:6px 10px;\">"
               "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\"><tr>"
               "<td align=\"left\" style=\"font-size:11px;\">"
               "<span style=\"color:%4; font-size:12px; font-weight:700;\">%5</span>"
               "&nbsp;&nbsp;<b style=\"color:%6;\">Thinking</b>"
               "&nbsp;&nbsp;%7%8"
               "</td>"
               "<td align=\"right\" style=\"white-space:nowrap;\">%9</td>"
               "</tr></table>"
               "%10"
               "</td></tr></table>")
        .arg(cssHex(borderColor),
             cssHex(pal.blockquoteBg),
             cssHex(barColor),
             cssHex(pal.accent),
             spin,
             cssHex(pal.accentText),
             dotsHtml,
             statsHtml,
             toggleHtml,
             bodyRowHtml);
}

QString renderMarkdownToHtml(const QString &markdown,
                             const EditorPalette &pal,
                             QStringList &extractedCodeBlocks,
                             int copiedBlockIndex,
                             const QString &fallbackCodeLanguage,
                             int turnIndex,
                             bool expandThinking,
                             bool isStreaming,
                             int animFrame)
{
    QString normalized = markdown;
    normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    normalized.replace(QLatin1Char('\r'), QLatin1Char('\n'));

    const QStringList lines = normalized.split(QLatin1Char('\n'));
    const int n = lines.size();

    static const QRegularExpression fenceOpenRe(QStringLiteral("^\\s{0,3}(`{3,}|~{3,})\\s*([^`]*)$"));
    static const QRegularExpression headingRe(QStringLiteral("^\\s{0,3}(#{1,6})\\s+(.+?)\\s*#*$"));
    static const QRegularExpression hrRe(QStringLiteral("^\\s{0,3}([-*_])(?:\\s*\\1){2,}\\s*$"));
    static const QRegularExpression ulRe(QStringLiteral("^(\\s*)[-*+•]\\s+(.*)$"));
    static const QRegularExpression olRe(QStringLiteral("^(\\s*)\\d+[.)]\\s+(.*)$"));
    static const QRegularExpression quoteRe(QStringLiteral("^\\s{0,3}>\\s?(.*)$"));

    QString out;
    out.reserve(markdown.size() * 2 + 256);

    int i = 0;
    while (i < n) {
        const QString &line = lines.at(i);

        // Skip empty lines
        if (line.trimmed().isEmpty()) {
            ++i;
            continue;
        }

        // 0. Reasoning / thinking block (<think> ... </think>, closed or streaming)
        if (line.trimmed().startsWith(QStringLiteral("<think>"))) {
            QStringList thinkLines;
            QString firstRemainder = line.trimmed().mid(7);
            bool closed = false;
            const int sameLineClose = firstRemainder.indexOf(QStringLiteral("</think>"));
            if (sameLineClose >= 0) {
                thinkLines.append(firstRemainder.left(sameLineClose));
                closed = true;
                ++i;
            } else {
                if (!firstRemainder.isEmpty()) {
                    thinkLines.append(firstRemainder);
                }
                ++i;
                while (i < n) {
                    const QString &tl = lines.at(i);
                    const int closePos = tl.indexOf(QStringLiteral("</think>"));
                    if (closePos >= 0) {
                        const QString before = tl.left(closePos);
                        if (!before.isEmpty()) {
                            thinkLines.append(before);
                        }
                        closed = true;
                        ++i;
                        break;
                    }
                    thinkLines.append(tl);
                    ++i;
                }
            }

            const QString rawThink = thinkLines.join(QLatin1Char('\n')).trimmed();
            static const QRegularExpression wordSepRe(QStringLiteral("\\s+"));
            const int wordCount = rawThink.isEmpty() ? 0 : rawThink.split(wordSepRe, Qt::SkipEmptyParts).size();
            const QString wordStats = (wordCount == 1)
                ? QStringLiteral("1 word")
                : QStringLiteral("%1 words").arg(wordCount);

            if (!closed && isStreaming) {
                // Hidden by default with a sleek animated Thinking bar; user can click Show ▾ anytime to watch live
                out.append(renderThinkingStatusHtml(pal, animFrame, wordStats, turnIndex, expandThinking, rawThink));
            } else if (!expandThinking) {
                // Collapsed 1-line summary bar once reasoning finishes
                const QString toggleLink = (turnIndex >= 0)
                    ? QStringLiteral("<a href=\"copilot://togglethink/%1\" style=\"color:%2; text-decoration:none; font-weight:600; font-size:11px;\">Show ▾</a>")
                          .arg(turnIndex)
                          .arg(cssHex(pal.accentText))
                    : QString();
                out.append(QStringLiteral(
                               "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
                               "style=\"margin-top:4px; margin-bottom:8px; border:1px solid %1; background-color:%2;\">"
                               "<tr>"
                               "<td width=\"3\" style=\"background-color:%3;\"></td>"
                               "<td style=\"padding:6px 10px;\">"
                               "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\"><tr>"
                               "<td align=\"left\" style=\"font-size:11px; color:%3;\">"
                               "<span style=\"color:%4;\">✦</span>&nbsp;&nbsp;<b>Thought</b>"
                               "&nbsp;&nbsp;<span style=\"color:%3;\">(%5)</span>"
                               "</td>"
                               "<td align=\"right\" style=\"white-space:nowrap;\">%6</td>"
                               "</tr></table>"
                               "</td></tr></table>")
                               .arg(cssHex(pal.border),
                                    cssHex(pal.blockquoteBg),
                                    cssHex(pal.mutedFg),
                                    cssHex(pal.accentText),
                                    wordStats,
                                    toggleLink));
            } else {
                const QString toggleLink = (turnIndex >= 0)
                    ? QStringLiteral("<a href=\"copilot://togglethink/%1\" style=\"color:%2; text-decoration:none; font-weight:600; font-size:11px;\">Hide ▴</a>")
                          .arg(turnIndex)
                          .arg(cssHex(pal.accentText))
                    : QString();
                const QString thinkBody = rawThink.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
                out.append(QStringLiteral(
                               "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
                               "style=\"margin-top:4px; margin-bottom:8px; border:1px solid %1; background-color:%2;\">"
                               "<tr>"
                               "<td width=\"3\" style=\"background-color:%3;\"></td>"
                               "<td style=\"padding:6px 10px;\">"
                               "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\"><tr>"
                               "<td align=\"left\" style=\"font-size:11px; color:%3;\">"
                               "<span style=\"color:%4;\">✦</span>&nbsp;&nbsp;<b>Thought</b>"
                               "&nbsp;&nbsp;<span style=\"color:%3;\">(%5)</span>"
                               "</td>"
                               "<td align=\"right\" style=\"white-space:nowrap;\">%6</td>"
                               "</tr></table>"
                               "<div style=\"margin-top:6px; padding-top:6px; border-top:1px solid %1; "
                               "font-size:11px; color:%3; font-style:italic; line-height:1.4;\">%7</div>"
                               "</td></tr></table>")
                               .arg(cssHex(pal.border),
                                    cssHex(pal.blockquoteBg),
                                    cssHex(pal.mutedFg),
                                    cssHex(pal.accentText),
                                    wordStats,
                                    toggleLink,
                                    thinkBody.isEmpty() ? QStringLiteral("…") : thinkBody));
            }
            continue;
        }

        // 1. Fenced code block (closed or still streaming!)
        if (const auto fm = fenceOpenRe.match(line); fm.hasMatch()) {
            const QString fenceChars = fm.captured(1);
            const QChar fenceChar = fenceChars.at(0);
            const int fenceLen = fenceChars.size();
            const QString langHint = fm.captured(2).trimmed();

            QStringList codeLines;
            bool closed = false;
            ++i;
            while (i < n) {
                const QString trimmed = lines.at(i).trimmed();
                if (trimmed.size() >= fenceLen
                    && std::all_of(trimmed.cbegin(), trimmed.cend(), [fenceChar](QChar ch) { return ch == fenceChar; })) {
                    closed = true;
                    ++i;
                    break;
                }
                codeLines.append(lines.at(i));
                ++i;
            }

            const QString code = codeLines.join(QLatin1Char('\n'));
            int blockIdx = -1;
            if (closed) {
                blockIdx = extractedCodeBlocks.size();
                extractedCodeBlocks.append(code);
            }
            out.append(renderCodeBlockCard(code,
                                           langHint,
                                           blockIdx,
                                           !closed,
                                           closed && blockIdx == copiedBlockIndex,
                                           pal,
                                           fallbackCodeLanguage));
            continue;
        }

        // 2. Headings (# .. ######)
        if (const auto hm = headingRe.match(line); hm.hasMatch()) {
            const int level = hm.captured(1).size();
            const QString text = formatInlineMarkdown(hm.captured(2), pal);
            QString col = cssHex(pal.editorFg);
            QString size = QStringLiteral("13px");
            QString extra;
            if (level == 1) {
                col = cssHex(pal.heading1);
                size = QStringLiteral("16px");
                extra = QStringLiteral("border-bottom:1px solid %1; padding-bottom:3px;").arg(cssHex(pal.border));
            } else if (level == 2) {
                col = cssHex(pal.heading2);
                size = QStringLiteral("14.5px");
                extra = QStringLiteral("border-bottom:1px solid %1; padding-bottom:2px;").arg(cssHex(pal.border));
            } else if (level == 3) {
                col = cssHex(pal.heading3);
                size = QStringLiteral("13.5px");
            }
            const bool isLastBlock = isStreaming && [&]() {
                for (int k = i + 1; k < n; ++k) {
                    if (!lines.at(k).trimmed().isEmpty()) {
                        return false;
                    }
                }
                return true;
            }();
            const QString caret = isLastBlock
                ? QStringLiteral("&nbsp;<span style=\"color:%1;\">▍</span>").arg(cssHex(pal.accent))
                : QString();
            out.append(QStringLiteral(
                           "<p style=\"margin-top:9px; margin-bottom:4px; font-size:%1; font-weight:700; color:%2; %3\">%4%5</p>")
                           .arg(size, col, extra, text, caret));
            ++i;
            continue;
        }

        // 3. Horizontal rule
        if (hrRe.match(line).hasMatch()) {
            out.append(QStringLiteral(
                           "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" style=\"margin:8px 0;\">"
                           "<tr><td style=\"border-top:1px solid %1; font-size:1px;\">&nbsp;</td></tr></table>")
                           .arg(cssHex(pal.border)));
            ++i;
            continue;
        }

        // 4. Markdown Table (header row + separator row)
        if (i + 1 < n && line.contains(QLatin1Char('|')) && isTableSeparatorLine(lines.at(i + 1))) {
            const QStringList headers = splitTableRow(line);
            const QStringList sepCells = splitTableRow(lines.at(i + 1));
            QStringList aligns;
            for (const QString &sc : sepCells) {
                const bool left = sc.startsWith(QLatin1Char(':'));
                const bool right = sc.endsWith(QLatin1Char(':'));
                if (left && right) {
                    aligns.append(QStringLiteral("center"));
                } else if (right) {
                    aligns.append(QStringLiteral("right"));
                } else {
                    aligns.append(QStringLiteral("left"));
                }
            }
            i += 2;

            out.append(QStringLiteral(
                           "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"5\" "
                           "style=\"margin:7px 0; border-collapse:collapse; border:1px solid %1; font-size:12px;\">"
                           "<tr style=\"background-color:%2;\">")
                           .arg(cssHex(pal.border), cssHex(pal.tableHeaderBg)));

            const int colPct = isStreaming ? qMax(10, 100 / qMax(1, headers.size())) : 0;
            const QString widthAttr = isStreaming ? QStringLiteral(" width=\"%1%\"").arg(colPct) : QString();

            for (int c = 0; c < headers.size(); ++c) {
                const QString align = (c < aligns.size()) ? aligns.at(c) : QStringLiteral("left");
                out.append(QStringLiteral(
                               "<th align=\"%1\"%2 style=\"border:1px solid %3; color:%4; font-weight:700; padding:5px 7px;\">%5</th>")
                               .arg(align, widthAttr, cssHex(pal.border), cssHex(pal.editorFg), formatInlineMarkdown(headers.at(c), pal)));
            }
            out.append(QStringLiteral("</tr>"));

            int rowIdx = 0;
            while (i < n && lines.at(i).contains(QLatin1Char('|')) && !lines.at(i).trimmed().isEmpty()) {
                const QStringList cells = splitTableRow(lines.at(i));
                const QString rowBg = (rowIdx % 2 == 1) ? cssHex(pal.tableStripeBg) : cssHex(pal.cardBg);
                out.append(QStringLiteral("<tr style=\"background-color:%1;\">").arg(rowBg));
                const int colCount = qMax(headers.size(), cells.size());
                for (int c = 0; c < colCount; ++c) {
                    const QString align = (c < aligns.size()) ? aligns.at(c) : QStringLiteral("left");
                    const QString val = (c < cells.size()) ? formatInlineMarkdown(cells.at(c), pal) : QString();
                    out.append(QStringLiteral(
                                   "<td align=\"%1\"%2 style=\"border:1px solid %3; color:%4; padding:4px 7px;\">%5</td>")
                                   .arg(align, widthAttr, cssHex(pal.border), cssHex(pal.editorFg), val));
                }
                out.append(QStringLiteral("</tr>"));
                ++rowIdx;
                ++i;
            }
            out.append(QStringLiteral("</table>"));
            continue;
        }

        // 5. Blockquote (> ...) — with rich clickable cards for Agent Edited / Written file citations
        if (quoteRe.match(line).hasMatch()) {
            static const QRegularExpression editCiteRe(
                QStringLiteral("^\\s*\\*\\*(Edited|Written):\\*\\*\\s*`([^`]+)`(?:\\s*\\((L\\d+(?:[–-]L?\\d+)?)\\s*·\\s*\\+(\\d+)\\s*-(\\d+)\\))?\\s*$"));
            const auto firstQm = quoteRe.match(line);
            const auto em = editCiteRe.match(firstQm.captured(1));
            if (em.hasMatch()) {
                const QString verb = em.captured(1);
                const QString relPath = em.captured(2).trimmed();
                const QString lineSpan = em.captured(3);
                const QString addedStr = em.captured(4);
                const QString removedStr = em.captured(5);

                int jumpLine = 1;
                if (!lineSpan.isEmpty()) {
                    static const QRegularExpression firstNumRe(QStringLiteral("(\\d+)"));
                    const auto nm = firstNumRe.match(lineSpan);
                    if (nm.hasMatch()) {
                        jumpLine = qMax(1, nm.captured(1).toInt());
                    }
                }

                const QString fileName = QFileInfo(relPath).fileName();
                const QString dirPart = QFileInfo(relPath).path();
                const bool hasSubdir = !dirPart.isEmpty() && dirPart != QStringLiteral(".");

                // URL-safe Base64 avoids '%' sequences (e.g. %2F) being corrupted by chained QString::arg()
                const QString b64Path = QString::fromLatin1(
                    relPath.toUtf8().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
                const QString openUrl = QStringLiteral("copilot://openfile/%1/%2").arg(jumpLine).arg(b64Path);
                const QString diffUrl = QStringLiteral("copilot://opendiff/%1/%2").arg(turnIndex).arg(b64Path);

                QString spanPill;
                if (!lineSpan.isEmpty()) {
                    spanPill = QStringLiteral(
                                   "&nbsp;&nbsp;<span style=\"background-color:%1; color:%2; font-size:10px; font-weight:600;\">&nbsp;%3&nbsp;</span>")
                                   .arg(cssHex(pal.inlineCodeBg), cssHex(pal.inlineCodeFg), lineSpan.toHtmlEscaped());
                }

                QString statsHtml;
                if (!addedStr.isEmpty() && !removedStr.isEmpty()) {
                    statsHtml = QStringLiteral(
                                    "&nbsp;&nbsp;<span style=\"color:%1; font-size:11px; font-weight:700;\">+%2</span>"
                                    "&nbsp;<span style=\"color:%3; font-size:11px; font-weight:700;\">-%4</span>")
                                    .arg(cssHex(pal.successFg), addedStr, cssHex(pal.errorFg), removedStr);
                }

                QString subPathHtml;
                if (hasSubdir) {
                    subPathHtml = QStringLiteral(
                                      "<div style=\"margin-top:2px; font-size:10px; color:%1;\">%2</div>")
                                      .arg(cssHex(pal.mutedFg), relPath.toHtmlEscaped());
                }

                const QString verbTag = (verb == QStringLiteral("Written"))
                    ? QStringLiteral("Created")
                    : QStringLiteral("Edited");

                out.append(QStringLiteral(
                               "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
                               "style=\"margin:6px 0; border:1px solid %1; background-color:%2;\">"
                               "<tr>"
                               "<td width=\"3\" style=\"background-color:%3;\"></td>"
                               "<td style=\"padding:6px 10px;\">"
                               "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\"><tr>"
                               "<td align=\"left\" style=\"font-size:12px;\">"
                               "<img src=\"copilot-icon://file\" width=\"12\" height=\"12\" style=\"vertical-align:middle;\"/>&nbsp;"
                               "<span style=\"color:%4; font-size:10px; font-weight:600;\">%5</span>&nbsp;&nbsp;"
                               "<a href=\"%6\" style=\"color:%7; font-weight:700; text-decoration:none;\">%8</a>"
                               "%9%10"
                               "</td>"
                               "<td align=\"right\" style=\"font-size:11px; white-space:nowrap;\">"
                               "<a href=\"%6\" style=\"color:%4; text-decoration:none;\">Open</a>"
                               "&nbsp;&nbsp;<span style=\"color:%11;\">·</span>&nbsp;&nbsp;"
                               "<a href=\"%12\" style=\"color:%7; text-decoration:none; font-weight:700;\">Diff</a>"
                               "</td>"
                               "</tr></table>"
                               "%13"
                               "</td></tr></table>")
                               .arg(cssHex(pal.border),
                                    cssHex(pal.blockquoteBg),
                                    cssHex(pal.successFg),
                                    cssHex(pal.mutedFg),
                                    verbTag,
                                    openUrl,
                                    cssHex(pal.accentText),
                                    fileName.isEmpty() ? relPath.toHtmlEscaped() : fileName.toHtmlEscaped(),
                                    spanPill,
                                    statsHtml,
                                    cssHex(pal.strongBorder),
                                    diffUrl,
                                    subPathHtml));
                ++i;
                continue;
            }

            QStringList qLines;
            while (i < n) {
                const auto qm = quoteRe.match(lines.at(i));
                if (!qm.hasMatch()) {
                    break;
                }
                if (editCiteRe.match(qm.captured(1)).hasMatch()) {
                    break;
                }
                qLines.append(formatInlineMarkdown(qm.captured(1), pal));
                ++i;
            }
            out.append(QStringLiteral(
                           "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" style=\"margin:6px 0;\">"
                           "<tr>"
                           "<td width=\"3\" style=\"background-color:%1;\"></td>"
                           "<td style=\"background-color:%2; padding:5px 9px; color:%3; font-style:italic;\">%4</td>"
                           "</tr></table>")
                           .arg(cssHex(pal.accent),
                                cssHex(pal.blockquoteBg),
                                cssHex(pal.mutedFg),
                                qLines.join(QStringLiteral("<br/>"))));
            continue;
        }

        // 6. Unordered list
        if (ulRe.match(line).hasMatch()) {
            out.append(QStringLiteral("<ul style=\"margin-top:4px; margin-bottom:6px; margin-left:-16px;\">"));
            while (i < n) {
                const auto um = ulRe.match(lines.at(i));
                if (!um.hasMatch()) {
                    break;
                }
                const int indentSpaces = um.captured(1).size();
                QString itemText = formatInlineMarkdown(um.captured(2), pal);
                ++i;
                // Continuation lines indented under the list item
                while (i < n && !lines.at(i).trimmed().isEmpty()
                       && !ulRe.match(lines.at(i)).hasMatch()
                       && !olRe.match(lines.at(i)).hasMatch()
                       && !fenceOpenRe.match(lines.at(i)).hasMatch()
                       && !headingRe.match(lines.at(i)).hasMatch()
                       && lines.at(i).startsWith(QStringLiteral("  "))) {
                    itemText.append(QStringLiteral("<br/>") + formatInlineMarkdown(lines.at(i).trimmed(), pal));
                    ++i;
                }
                const int extraPad = qMin(indentSpaces / 2, 3) * 14;
                const bool isTailItem = isStreaming && [&]() {
                    for (int k = i; k < n; ++k) {
                        if (!lines.at(k).trimmed().isEmpty()) {
                            return false;
                        }
                    }
                    return true;
                }();
                if (isTailItem) {
                    itemText.append(QStringLiteral("&nbsp;<span style=\"color:%1;\">▍</span>").arg(cssHex(pal.accent)));
                }
                out.append(QStringLiteral("<li style=\"margin-top:2px; margin-bottom:2px; margin-left:%1px;\">%2</li>")
                               .arg(extraPad)
                               .arg(itemText));
            }
            out.append(QStringLiteral("</ul>"));
            continue;
        }

        // 7. Ordered list
        if (olRe.match(line).hasMatch()) {
            out.append(QStringLiteral("<ol style=\"margin-top:4px; margin-bottom:6px; margin-left:-14px;\">"));
            while (i < n) {
                const auto om = olRe.match(lines.at(i));
                if (!om.hasMatch()) {
                    break;
                }
                QString itemText = formatInlineMarkdown(om.captured(2), pal);
                ++i;
                while (i < n && !lines.at(i).trimmed().isEmpty()
                       && !ulRe.match(lines.at(i)).hasMatch()
                       && !olRe.match(lines.at(i)).hasMatch()
                       && !fenceOpenRe.match(lines.at(i)).hasMatch()
                       && !headingRe.match(lines.at(i)).hasMatch()
                       && lines.at(i).startsWith(QStringLiteral("  "))) {
                    itemText.append(QStringLiteral("<br/>") + formatInlineMarkdown(lines.at(i).trimmed(), pal));
                    ++i;
                }
                const bool isTailItem = isStreaming && [&]() {
                    for (int k = i; k < n; ++k) {
                        if (!lines.at(k).trimmed().isEmpty()) {
                            return false;
                        }
                    }
                    return true;
                }();
                if (isTailItem) {
                    itemText.append(QStringLiteral("&nbsp;<span style=\"color:%1;\">▍</span>").arg(cssHex(pal.accent)));
                }
                out.append(QStringLiteral("<li style=\"margin-top:2px; margin-bottom:2px;\">%1</li>").arg(itemText));
            }
            out.append(QStringLiteral("</ol>"));
            continue;
        }

        // 8. Normal paragraph
        QStringList pLines;
        while (i < n) {
            const QString &cur = lines.at(i);
            if (cur.trimmed().isEmpty()
                || fenceOpenRe.match(cur).hasMatch()
                || headingRe.match(cur).hasMatch()
                || hrRe.match(cur).hasMatch()
                || quoteRe.match(cur).hasMatch()
                || ulRe.match(cur).hasMatch()
                || olRe.match(cur).hasMatch()
                || (i + 1 < n && cur.contains(QLatin1Char('|')) && isTableSeparatorLine(lines.at(i + 1)))) {
                break;
            }
            pLines.append(formatInlineMarkdown(cur, pal));
            ++i;
        }
        if (!pLines.isEmpty()) {
            const bool isTailPara = isStreaming && [&]() {
                for (int k = i; k < n; ++k) {
                    if (!lines.at(k).trimmed().isEmpty()) {
                        return false;
                    }
                }
                return true;
            }();
            const QString caret = isTailPara
                ? QStringLiteral("&nbsp;<span style=\"color:%1;\">▍</span>").arg(cssHex(pal.accent))
                : QString();
            out.append(QStringLiteral("<p style=\"margin-top:4px; margin-bottom:6px; line-height:1.45;\">%1%2</p>")
                           .arg(pLines.join(QStringLiteral("<br/>")), caret));
        }
    }

    return out;
}

} // namespace KateCopilotUI
