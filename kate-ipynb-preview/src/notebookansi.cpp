/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "notebookansi.h"

#include <QRegularExpression>
#include <QTextCharFormat>
#include <QTextCursor>

namespace KateNotebook
{

namespace
{

QColor ansi256Color(int idx, const RenderPalette &pal)
{
    if (idx < 0) {
        return {};
    }
    if (idx < 8) {
        return ansiStandardColor(idx, false, pal);
    }
    if (idx < 16) {
        return ansiStandardColor(idx - 8, true, pal);
    }
    if (idx < 232) {
        const int c = idx - 16;
        const int r = (c / 36) * 51;
        const int g = ((c / 6) % 6) * 51;
        const int b = (c % 6) * 51;
        return QColor(r, g, b);
    }
    const int gray = qBound(0, 8 + (idx - 232) * 10, 255);
    return QColor(gray, gray, gray);
}

struct AnsiStyleState {
    QColor fg;
    bool bold = false;
    bool italic = false;
    bool underline = false;
};

void applySgrCodes(const QString &paramsStr,
                   AnsiStyleState &state,
                   const QColor &defaultFg,
                   const RenderPalette &pal)
{
    if (paramsStr.isEmpty()) {
        state = {defaultFg, false, false, false};
        return;
    }

    const QStringList parts = paramsStr.split(QLatin1Char(';'));
    for (int i = 0; i < parts.size(); ++i) {
        bool ok = false;
        const int code = parts.at(i).toInt(&ok);
        if (!ok) {
            continue;
        }
        if (code == 0) {
            state = {defaultFg, false, false, false};
        } else if (code == 1) {
            state.bold = true;
        } else if (code == 3) {
            state.italic = true;
        } else if (code == 4) {
            state.underline = true;
        } else if (code == 22) {
            state.bold = false;
        } else if (code == 23) {
            state.italic = false;
        } else if (code == 24) {
            state.underline = false;
        } else if (code == 39) {
            state.fg = defaultFg;
        } else if (code >= 30 && code <= 37) {
            state.fg = ansiStandardColor(code - 30, false, pal);
        } else if (code >= 90 && code <= 97) {
            state.fg = ansiStandardColor(code - 90, true, pal);
        } else if (code == 38 && i + 2 < parts.size() && parts.at(i + 1) == QStringLiteral("5")) {
            const QColor c = ansi256Color(parts.at(i + 2).toInt(), pal);
            if (c.isValid()) {
                state.fg = c;
            }
            i += 2;
        } else if (code == 38 && i + 4 < parts.size() && parts.at(i + 1) == QStringLiteral("2")) {
            const int r = qBound(0, parts.at(i + 2).toInt(), 255);
            const int g = qBound(0, parts.at(i + 3).toInt(), 255);
            const int b = qBound(0, parts.at(i + 4).toInt(), 255);
            state.fg = QColor(r, g, b);
            i += 4;
        }
    }
}

} // namespace

QString joinJsonText(const QJsonValue &val, const QString &lineSeparator)
{
    if (val.isString()) {
        return val.toString();
    }
    if (!val.isArray()) {
        return {};
    }
    const QJsonArray arr = val.toArray();
    QString out;
    out.reserve(arr.size() * 48);
    for (int i = 0; i < arr.size(); ++i) {
        if (i > 0 && !lineSeparator.isEmpty()) {
            out.append(lineSeparator);
        }
        out.append(arr.at(i).toString());
    }
    return out;
}

QJsonArray splitToJsonLines(const QString &source)
{
    QJsonArray arr;
    if (source.isEmpty()) {
        return arr;
    }
    const QStringList lines = source.split(QLatin1Char('\n'));
    for (int i = 0; i < lines.size(); ++i) {
        if (i < lines.size() - 1) {
            arr.append(QString(lines.at(i) + QLatin1Char('\n')));
        } else if (!lines.at(i).isEmpty()) {
            arr.append(lines.at(i));
        }
    }
    return arr;
}

QString normalizeCarriageReturns(const QString &input)
{
    QString s = input;
    s.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    if (!s.contains(QLatin1Char('\r'))) {
        return s;
    }
    const QStringList lines = s.split(QLatin1Char('\n'));
    QStringList out;
    out.reserve(lines.size());
    for (const QString &line : lines) {
        const int lastCr = line.lastIndexOf(QLatin1Char('\r'));
        out.append(lastCr >= 0 ? line.mid(lastCr + 1) : line);
    }
    return out.join(QLatin1Char('\n'));
}

QColor ansiStandardColor(int code, bool bright, const RenderPalette &pal)
{
    if (code >= 0 && code < 8) {
        const QColor c = bright ? pal.ansiBrightColors[code] : pal.ansiColors[code];
        if (c.isValid()) {
            return c;
        }
    }
    switch (code) {
    case 0:
        return bright ? QColor(pal.isDark ? QStringLiteral("#7F8C98") : QStringLiteral("#555555"))
                      : QColor(pal.isDark ? QStringLiteral("#4C566A") : QStringLiteral("#222222"));
    case 1:
        return QColor(pal.isDark ? QStringLiteral("#FF6188") : QStringLiteral("#C92A2A"));
    case 2:
        return QColor(pal.isDark ? QStringLiteral("#A9DC76") : QStringLiteral("#2B8A3E"));
    case 3:
        return QColor(pal.isDark ? QStringLiteral("#FFD866") : QStringLiteral("#B86E00"));
    case 4:
        return QColor(pal.isDark ? QStringLiteral("#78DCE8") : QStringLiteral("#1864AB"));
    case 5:
        return QColor(pal.isDark ? QStringLiteral("#AB9DF2") : QStringLiteral("#862E9C"));
    case 6:
        return QColor(pal.isDark ? QStringLiteral("#78DCE8") : QStringLiteral("#0B7285"));
    case 7:
        return QColor(pal.isDark ? QStringLiteral("#FCFCFA") : QStringLiteral("#333333"));
    default:
        return {};
    }
}

void insertAnsiText(QTextCursor &cursor,
                    const QString &rawText,
                    const QTextCharFormat &baseFmt,
                    const RenderPalette &pal)
{
    const QString text = normalizeCarriageReturns(rawText);
    static const QRegularExpression escRe(QStringLiteral("\x1b\\[([0-9;]*)([A-Za-z])"));

    const QColor defaultFg = baseFmt.foreground().color().isValid() ? baseFmt.foreground().color() : pal.foreground;
    AnsiStyleState state{defaultFg, false, false, false};

    auto formatForState = [&baseFmt, &state]() {
        QTextCharFormat fmt = baseFmt;
        if (state.fg.isValid()) {
            fmt.setForeground(state.fg);
        }
        fmt.setFontWeight(state.bold ? QFont::Bold : QFont::Normal);
        fmt.setFontItalic(state.italic);
        fmt.setFontUnderline(state.underline);
        return fmt;
    };

    int pos = 0;
    auto it = escRe.globalMatch(text);
    while (it.hasNext()) {
        const auto match = it.next();
        if (match.capturedStart() > pos) {
            cursor.insertText(text.mid(pos, match.capturedStart() - pos), formatForState());
        }
        pos = match.capturedEnd();
        if (match.captured(2) == QStringLiteral("m")) {
            applySgrCodes(match.captured(1), state, defaultFg, pal);
        }
    }

    if (pos < text.size()) {
        cursor.insertText(text.mid(pos), formatForState());
    }
}

QString ansiToHtml(const QString &raw, const QColor &defaultFg, const RenderPalette &pal)
{
    const QString s = normalizeCarriageReturns(raw);
    static const QRegularExpression escRe(QStringLiteral("\x1b\\[([0-9;]*)([A-Za-z])"));

    QString html;
    html.reserve(s.size() * 2);

    AnsiStyleState state{defaultFg, false, false, false};

    auto appendSpan = [&html, &state](const QString &chunk) {
        if (chunk.isEmpty()) {
            return;
        }
        QString escaped = chunk.toHtmlEscaped();
        escaped.replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
        escaped.replace(QStringLiteral("  "), QStringLiteral(" &nbsp;"));
        if (escaped.startsWith(QLatin1Char(' '))) {
            escaped.replace(0, 1, QStringLiteral("&nbsp;"));
        }
        escaped.replace(QStringLiteral("<br/> "), QStringLiteral("<br/>&nbsp;"));

        QString style = QStringLiteral("color:%1;").arg(state.fg.name(QColor::HexRgb));
        if (state.bold) {
            style.append(QStringLiteral("font-weight:bold;"));
        }
        if (state.italic) {
            style.append(QStringLiteral("font-style:italic;"));
        }
        if (state.underline) {
            style.append(QStringLiteral("text-decoration:underline;"));
        }
        html.append(QStringLiteral("<span style=\"%1\">%2</span>").arg(style, escaped));
    };

    int pos = 0;
    auto it = escRe.globalMatch(s);
    while (it.hasNext()) {
        const auto m = it.next();
        if (m.capturedStart() > pos) {
            appendSpan(s.mid(pos, m.capturedStart() - pos));
        }
        pos = m.capturedEnd();
        if (m.captured(2) == QStringLiteral("m")) {
            applySgrCodes(m.captured(1), state, defaultFg, pal);
        }
    }
    if (pos < s.size()) {
        appendSpan(s.mid(pos));
    }
    return html;
}

QImage decodeMimeImage(const QString &mime, const QJsonValue &val)
{
    const QString text = joinJsonText(val).trimmed();
    if (text.isEmpty()) {
        return {};
    }
    if (mime == QStringLiteral("image/svg+xml")) {
        QByteArray svgBytes = text.toUtf8();
        if (!svgBytes.trimmed().startsWith('<')) {
            svgBytes = QByteArray::fromBase64(svgBytes);
        }
        return QImage::fromData(svgBytes, "SVG");
    }
    return QImage::fromData(QByteArray::fromBase64(text.toLatin1()));
}

QString sanitizeOutputHtml(QString html, const RenderPalette &pal)
{
    static const QRegularExpression scriptRe(
        QStringLiteral("<script\\b[^>]*>.*?</script>"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression styleRe(
        QStringLiteral("<style\\b[^>]*>.*?</style>"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression eventAttrRe(
        QStringLiteral("\\s+on[a-z]+\\s*=\\s*(\"[^\"]*\"|'[^']*'|[^\\s>]+)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression tableBorderRe(
        QStringLiteral("(<table\\b[^>]*?)\\s+border\\s*=\\s*(\"[^\"]*\"|'[^']*'|[^\\s>]+)"),
        QRegularExpression::CaseInsensitiveOption);

    html.remove(scriptRe);
    html.remove(styleRe);
    html.remove(eventAttrRe);
    html.replace(tableBorderRe, QStringLiteral("\\1"));
    return QStringLiteral("<div style=\"color:%1;\">%2</div>")
        .arg(pal.foreground.name(QColor::HexRgb), html);
}

} // namespace KateNotebook
