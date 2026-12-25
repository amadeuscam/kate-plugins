#include "signatureparser.h"

#include <QJsonArray>
#include <QJsonValue>
#include <QRegularExpression>
#include <QStringList>

namespace SignatureParser
{

namespace
{
QString extractDocValue(const QJsonValue &val)
{
    if (val.isString()) {
        return val.toString().trimmed();
    }
    if (val.isObject()) {
        return val.toObject().value(QStringLiteral("value")).toString().trimmed();
    }
    return QString();
}
} // namespace

QString extractParamName(const QString &paramLabel)
{
    QString s = paramLabel.trimmed();
    while (s.startsWith(QLatin1Char('*'))) {
        s.remove(0, 1);
    }
    s = s.trimmed();
    static const QRegularExpression nameRe(QStringLiteral(R"(^([A-Za-z_][A-Za-z0-9_]*))"));
    const auto m = nameRe.match(s);
    return m.hasMatch() ? m.captured(1) : QString();
}

void parsePythonDocstring(const QString &rawDoc, QString *summaryOut, QMap<QString, QString> *paramDocsOut)
{
    QMap<QString, QString> paramDocs;
    QStringList summaryLines;

    if (rawDoc.trimmed().isEmpty()) {
        if (summaryOut) {
            *summaryOut = QString();
        }
        if (paramDocsOut) {
            *paramDocsOut = paramDocs;
        }
        return;
    }

    const QStringList lines = rawDoc.split(QLatin1Char('\n'));
    bool inArgsSection = false;
    bool stopSummary = false;
    QString currentParam;
    QStringList currentParamDesc;

    auto flushParam = [&]() {
        if (!currentParam.isEmpty()) {
            const QString desc = currentParamDesc.join(QLatin1Char(' ')).simplified();
            if (!desc.isEmpty()) {
                paramDocs.insert(currentParam, desc);
            }
            currentParam.clear();
            currentParamDesc.clear();
        }
    };

    static const QRegularExpression sectionHeaderRe(
        QStringLiteral(R"(^(Args|Arguments|Parameters|Params|Returns|Return|Raises|Yields|Examples?|Notes?|Attributes)\s*:?\s*$)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression sphinxParamRe(QStringLiteral(R"(^:param(?:\s+[^:]+)?\s+([A-Za-z_][A-Za-z0-9_]*)\s*:\s*(.*)$)"));
    // JSDoc (@param {Type} name - desc) and Doxygen (\param name desc / @param name desc)
    static const QRegularExpression jsdocParamRe(
        QStringLiteral(R"(^(?:@|\\)param\s+(?:\{[^}]*\}\s+)?\[?([A-Za-z_$][A-Za-z0-9_$]*)(?:=[^\]]+)?\]?\s*[:\-]?\s*(.*)$)"));
    static const QRegularExpression googleParamRe(QStringLiteral(R"(^\s{2,}(?:\*{0,2})([A-Za-z_][A-Za-z0-9_]*)(?:\s*\([^)]*\))?\s*:\s*(.*)$)"));

    for (int i = 0; i < lines.size(); ++i) {
        const QString raw = lines.at(i);
        const QString trimmed = raw.trimmed();

        // JSDoc / Doxygen @param or \param
        const auto jsm = jsdocParamRe.match(trimmed);
        if (jsm.hasMatch()) {
            flushParam();
            inArgsSection = false;
            stopSummary = true;
            currentParam = jsm.captured(1);
            if (!jsm.captured(2).trimmed().isEmpty()) {
                currentParamDesc.append(jsm.captured(2).trimmed());
            }
            continue;
        }
        if (trimmed.startsWith(QLatin1String("@return")) || trimmed.startsWith(QLatin1String("\\return"))
            || trimmed.startsWith(QLatin1String("@throws")) || trimmed.startsWith(QLatin1String("@example"))) {
            flushParam();
            stopSummary = true;
            continue;
        }

        // Sphinx-style :param name: desc
        const auto spm = sphinxParamRe.match(trimmed);
        if (spm.hasMatch()) {
            flushParam();
            inArgsSection = false;
            stopSummary = true;
            currentParam = spm.captured(1);
            if (!spm.captured(2).trimmed().isEmpty()) {
                currentParamDesc.append(spm.captured(2).trimmed());
            }
            continue;
        }
        if (trimmed.startsWith(QLatin1String(":return")) || trimmed.startsWith(QLatin1String(":rtype"))
            || trimmed.startsWith(QLatin1String(":raises"))) {
            flushParam();
            stopSummary = true;
            continue;
        }

        // Section headers (Google / NumPy style)
        const auto sec = sectionHeaderRe.match(trimmed);
        if (sec.hasMatch() && !raw.startsWith(QLatin1Char(' ')) && !raw.startsWith(QLatin1Char('\t'))) {
            flushParam();
            stopSummary = true;
            const QString secName = sec.captured(1).toLower();
            inArgsSection = (secName == QLatin1String("args") || secName == QLatin1String("arguments")
                             || secName == QLatin1String("parameters") || secName == QLatin1String("params"));
            // Skip NumPy underline (----------)
            if (i + 1 < lines.size() && lines.at(i + 1).trimmed().startsWith(QLatin1String("---"))) {
                ++i;
            }
            continue;
        }

        if (inArgsSection) {
            if (trimmed.isEmpty()) {
                flushParam();
                continue;
            }
            const auto gm = googleParamRe.match(raw);
            if (gm.hasMatch()) {
                flushParam();
                currentParam = gm.captured(1);
                if (!gm.captured(2).trimmed().isEmpty()) {
                    currentParamDesc.append(gm.captured(2).trimmed());
                }
                continue;
            }
            if (!currentParam.isEmpty() && (raw.startsWith(QLatin1Char(' ')) || raw.startsWith(QLatin1Char('\t')))) {
                currentParamDesc.append(trimmed);
                continue;
            }
            flushParam();
            inArgsSection = false;
        }

        if (!stopSummary) {
            summaryLines.append(raw);
        }
    }
    flushParam();

    // Trim trailing blank lines and keep summary concise (first 2 paragraphs / ~500 chars)
    while (!summaryLines.isEmpty() && summaryLines.last().trimmed().isEmpty()) {
        summaryLines.removeLast();
    }
    QString summary = summaryLines.join(QLatin1Char('\n')).trimmed();
    if (summary.size() > 520) {
        const int cut = summary.lastIndexOf(QLatin1Char('\n'), 520);
        summary = summary.left(cut > 200 ? cut : 520).trimmed() + QStringLiteral("…");
    }

    if (summaryOut) {
        *summaryOut = summary;
    }
    if (paramDocsOut) {
        *paramDocsOut = paramDocs;
    }
}

SignatureHelpData parseJson(const QJsonObject &result)
{
    SignatureHelpData data;
    if (result.isEmpty()) {
        return data;
    }
    data.activeSignature = result.value(QStringLiteral("activeSignature")).toInt(0);
    data.activeParameter = result.value(QStringLiteral("activeParameter")).toInt(0);

    const QJsonArray sigs = result.value(QStringLiteral("signatures")).toArray();
    for (const QJsonValue &sv : sigs) {
        if (!sv.isObject()) {
            continue;
        }
        const QJsonObject so = sv.toObject();
        SignatureInfo sig;
        sig.label = so.value(QStringLiteral("label")).toString();
        if (sig.label.isEmpty()) {
            continue;
        }
        sig.doc = extractDocValue(so.value(QStringLiteral("documentation")));
        parsePythonDocstring(sig.doc, &sig.summaryDoc, &sig.parsedParamDocs);
        if (so.contains(QStringLiteral("activeParameter")) && so.value(QStringLiteral("activeParameter")).isDouble()) {
            sig.activeParam = so.value(QStringLiteral("activeParameter")).toInt(-1);
        }

        const QJsonArray params = so.value(QStringLiteral("parameters")).toArray();
        for (const QJsonValue &pv : params) {
            if (!pv.isObject()) {
                continue;
            }
            const QJsonObject po = pv.toObject();
            ParamInfo p;
            const QJsonValue lv = po.value(QStringLiteral("label"));
            if (lv.isArray()) {
                const QJsonArray arr = lv.toArray();
                if (arr.size() >= 2) {
                    p.labelStart = arr.at(0).toInt(-1);
                    p.labelEnd = arr.at(1).toInt(-1);
                    if (p.labelStart >= 0 && p.labelEnd > p.labelStart && p.labelEnd <= sig.label.size()) {
                        p.labelText = sig.label.mid(p.labelStart, p.labelEnd - p.labelStart);
                    }
                }
            } else if (lv.isString()) {
                p.labelText = lv.toString();
                const int idx = sig.label.indexOf(p.labelText);
                if (idx >= 0) {
                    p.labelStart = idx;
                    p.labelEnd = idx + p.labelText.size();
                }
            }
            p.name = extractParamName(p.labelText);
            p.doc = extractDocValue(po.value(QStringLiteral("documentation")));
            if (p.doc.isEmpty() && !p.name.isEmpty()) {
                p.doc = sig.parsedParamDocs.value(p.name);
            }
            sig.params.append(p);
        }
        data.signatures.append(sig);
    }

    if (!data.signatures.isEmpty()) {
        data.activeSignature = qBound(0, data.activeSignature, static_cast<int>(data.signatures.size()) - 1);
    }
    return data;
}

QString renderSignatureHtml(const SignatureInfo &sig, int activeParamIndex, bool isDarkTheme)
{
    const QString accent = isDarkTheme ? QStringLiteral("#4fc1ff") : QStringLiteral("#0550ae");
    const QString text = sig.label;

    int hlStart = -1;
    int hlEnd = -1;
    if (activeParamIndex >= 0 && activeParamIndex < sig.params.size()) {
        const ParamInfo &p = sig.params.at(activeParamIndex);
        if (p.labelStart >= 0 && p.labelEnd > p.labelStart && p.labelEnd <= text.size()) {
            hlStart = p.labelStart;
            hlEnd = p.labelEnd;
        }
    }

    if (hlStart < 0) {
        return text.toHtmlEscaped();
    }

    const QString before = text.left(hlStart).toHtmlEscaped();
    const QString active = text.mid(hlStart, hlEnd - hlStart).toHtmlEscaped();
    const QString after = text.mid(hlEnd).toHtmlEscaped();

    return QStringLiteral("%1<span style=\"color:%2; font-weight:700; text-decoration:underline;\">%3</span>%4")
        .arg(before, accent, active, after);
}

QString formatDocHtml(const QString &text)
{
    if (text.isEmpty()) {
        return QString();
    }
    QString html = text.toHtmlEscaped();
    // Convert RST double-backticks ``foo`` and Markdown single-backticks `foo` into monospace code spans
    static const QRegularExpression dblTickRe(QStringLiteral(R"(``([^`]+)``)"));
    html.replace(dblTickRe, QStringLiteral("<code>\\1</code>"));
    static const QRegularExpression sglTickRe(QStringLiteral(R"(`([^`]+)`)"));
    html.replace(sglTickRe, QStringLiteral("<code>\\1</code>"));
    html.replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
    return html;
}

bool isInsideFunctionCall(const QString &prefixBeforeCursor)
{
    if (prefixBeforeCursor.isEmpty()) {
        return false;
    }

    // Forward scan of prefix tracking quotes, comments, and parenthesis stack
    struct OpenParen {
        int pos = -1;
        bool isCall = false;
    };
    QList<OpenParen> stack;

    const int n = prefixBeforeCursor.size();
    int i = 0;
    while (i < n) {
        const QChar c = prefixBeforeCursor.at(i);

        // Skip single-line '#' or '//' comments
        if (c == QLatin1Char('#')) {
            while (i < n && prefixBeforeCursor.at(i) != QLatin1Char('\n')) {
                ++i;
            }
            continue;
        }
        if (c == QLatin1Char('/') && i + 1 < n && prefixBeforeCursor.at(i + 1) == QLatin1Char('/')) {
            while (i < n && prefixBeforeCursor.at(i) != QLatin1Char('\n')) {
                ++i;
            }
            continue;
        }

        // Skip string literals (including Python triple quotes)
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            const bool triple = (i + 2 < n && prefixBeforeCursor.at(i + 1) == c && prefixBeforeCursor.at(i + 2) == c);
            if (triple) {
                i += 3;
                while (i + 2 < n) {
                    if (prefixBeforeCursor.at(i) == QLatin1Char('\\')) {
                        i += 2;
                        continue;
                    }
                    if (prefixBeforeCursor.at(i) == c && prefixBeforeCursor.at(i + 1) == c && prefixBeforeCursor.at(i + 2) == c) {
                        i += 3;
                        break;
                    }
                    ++i;
                }
                if (i + 2 >= n) {
                    // Cursor is inside an unclosed triple-quoted string (e.g. multi-line arg inside call!)
                    break;
                }
                continue;
            }
            ++i;
            while (i < n) {
                if (prefixBeforeCursor.at(i) == QLatin1Char('\\')) {
                    i += 2;
                    continue;
                }
                if (prefixBeforeCursor.at(i) == c || prefixBeforeCursor.at(i) == QLatin1Char('\n')) {
                    ++i;
                    break;
                }
                ++i;
            }
            continue;
        }

        if (c == QLatin1Char('(')) {
            // Look back for an identifier right before '(' (skip spaces)
            int j = i - 1;
            while (j >= 0 && (prefixBeforeCursor.at(j) == QLatin1Char(' ') || prefixBeforeCursor.at(j) == QLatin1Char('\t'))) {
                --j;
            }
            bool looksLikeCall = false;
            if (j >= 0 && (prefixBeforeCursor.at(j).isLetterOrNumber() || prefixBeforeCursor.at(j) == QLatin1Char('_')
                           || prefixBeforeCursor.at(j) == QLatin1Char(')') || prefixBeforeCursor.at(j) == QLatin1Char(']'))) {
                // Extract preceding word to exclude keywords like def/class/if/for/while/import/return
                int k = j;
                while (k >= 0 && (prefixBeforeCursor.at(k).isLetterOrNumber() || prefixBeforeCursor.at(k) == QLatin1Char('_'))) {
                    --k;
                }
                const QString word = prefixBeforeCursor.mid(k + 1, j - k);
                static const QSet<QString> nonCalls = {
                    QStringLiteral("def"), QStringLiteral("class"), QStringLiteral("if"),     QStringLiteral("elif"),
                    QStringLiteral("for"), QStringLiteral("while"), QStringLiteral("return"), QStringLiteral("import"),
                    QStringLiteral("not"), QStringLiteral("and"),   QStringLiteral("or"),     QStringLiteral("in"),
                    QStringLiteral("is"),  QStringLiteral("with"),  QStringLiteral("assert"), QStringLiteral("yield"),
                    QStringLiteral("del"), QStringLiteral("lambda"),
                };
                if (!nonCalls.contains(word)) {
                    // Also check if 'def ' or 'class ' appears right before the identifier on the same line
                    const int lineStart = prefixBeforeCursor.lastIndexOf(QLatin1Char('\n'), i) + 1;
                    const QString lineBefore = prefixBeforeCursor.mid(lineStart, k + 1 - lineStart).trimmed();
                    if (!lineBefore.endsWith(QLatin1String("def")) && !lineBefore.endsWith(QLatin1String("class"))
                        && !lineBefore.endsWith(QLatin1String("async def"))) {
                        looksLikeCall = true;
                    }
                }
            }
            stack.append({i, looksLikeCall});
        } else if (c == QLatin1Char(')')) {
            if (!stack.isEmpty()) {
                stack.removeLast();
            }
        }
        ++i;
    }

    for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
        if (it->isCall) {
            return true;
        }
    }
    return false;
}

bool shouldTriggerPythonMultiImport(const QString &linePrefixBeforeCursor,
                                    const QString &recentLinesBeforeCursor,
                                    const QString &insertedText)
{
    if (insertedText.isEmpty()) {
        return false;
    }

    // Trigger when typing ',' or space after ',' (or newline/indent inside parenthesized import)
    const bool typedComma = insertedText.endsWith(QLatin1Char(','));
    const bool typedSpace = (insertedText == QLatin1String(" "));
    const bool typedNewline = insertedText.contains(QLatin1Char('\n'));

    if (!typedComma && !typedSpace && !typedNewline) {
        return false;
    }

    // Case 1: Single-line "from pkg.mod import Foo," or "from pkg.mod import Foo, "
    static const QRegularExpression singleLineFromRe(
        QStringLiteral(R"(^\s*from\s+[A-Za-z0-9_.]+\s+import\s+.+,\s*$)"));
    if ((typedComma || typedSpace) && singleLineFromRe.match(linePrefixBeforeCursor).hasMatch()) {
        return true;
    }

    // Case 2: Also right after "from pkg.mod import " (space right after import keyword!)
    static const QRegularExpression afterImportSpaceRe(
        QStringLiteral(R"(^\s*from\s+[A-Za-z0-9_.]+\s+import\s+$)"));
    if (typedSpace && afterImportSpaceRe.match(linePrefixBeforeCursor).hasMatch()) {
        return true;
    }

    // Case 3: Inside multi-line parenthesized "from pkg.mod import (\n    Foo,\n    "
    static const QRegularExpression openMultiImportRe(
        QStringLiteral(R"((?:^|\n)\s*from\s+[A-Za-z0-9_.]+\s+import\s*\([^)]*$)"));
    if (openMultiImportRe.match(recentLinesBeforeCursor).hasMatch()) {
        const QString trimmedLine = linePrefixBeforeCursor.trimmed();
        if (typedComma || (typedSpace && (trimmedLine.isEmpty() || trimmedLine.endsWith(QLatin1Char(','))))
            || (typedNewline && trimmedLine.isEmpty())) {
            return true;
        }
    }

    return false;
}

bool shouldTriggerMultiImport(const QString &languageMode,
                              const QString &fileName,
                              const QString &linePrefixBeforeCursor,
                              const QString &recentLinesBeforeCursor,
                              const QString &insertedText)
{
    if (insertedText.isEmpty()) {
        return false;
    }
    const QString mode = languageMode.toLower();
    const QString name = fileName.toLower();

    // Python
    if (mode.contains(QStringLiteral("python")) || name.endsWith(QLatin1String(".py")) || name.endsWith(QLatin1String(".pyi"))) {
        return shouldTriggerPythonMultiImport(linePrefixBeforeCursor, recentLinesBeforeCursor, insertedText);
    }

    const bool typedComma = insertedText.endsWith(QLatin1Char(','));
    const bool typedSpace = (insertedText == QLatin1String(" "));
    const bool typedNewline = insertedText.contains(QLatin1Char('\n'));
    if (!typedComma && !typedSpace && !typedNewline) {
        return false;
    }

    // TypeScript / JavaScript: import { Foo, | } from '...'
    const bool isJsTs = mode.contains(QStringLiteral("typescript")) || mode.contains(QStringLiteral("javascript"))
        || name.endsWith(QLatin1String(".ts")) || name.endsWith(QLatin1String(".tsx"))
        || name.endsWith(QLatin1String(".js")) || name.endsWith(QLatin1String(".jsx"))
        || name.endsWith(QLatin1String(".mjs")) || name.endsWith(QLatin1String(".mts"));
    if (isJsTs) {
        static const QRegularExpression openJsImportRe(QStringLiteral(R"((?:^|\n)\s*import\s+(?:type\s+)?\{[^}]*$)"));
        if (openJsImportRe.match(recentLinesBeforeCursor).hasMatch()) {
            const QString trimmed = linePrefixBeforeCursor.trimmed();
            if (typedComma || (typedSpace && (trimmed.endsWith(QLatin1Char(',')) || trimmed.endsWith(QLatin1Char('{'))))
                || (typedNewline && trimmed.isEmpty())) {
                return true;
            }
        }
        return false;
    }

    // Rust: use std::collections::{HashMap, |}
    const bool isRust = mode.contains(QStringLiteral("rust")) || name.endsWith(QLatin1String(".rs"));
    if (isRust) {
        static const QRegularExpression openRustUseRe(QStringLiteral(R"((?:^|\n)\s*(?:pub(?:\([^)]*\))?\s+)?use\s+[^;]*\{[^}]*$)"));
        if (openRustUseRe.match(recentLinesBeforeCursor).hasMatch()) {
            const QString trimmed = linePrefixBeforeCursor.trimmed();
            if (typedComma || (typedSpace && (trimmed.endsWith(QLatin1Char(',')) || trimmed.endsWith(QLatin1Char('{'))))
                || (typedNewline && trimmed.isEmpty())) {
                return true;
            }
        }
        return false;
    }

    return false;
}

} // namespace SignatureParser
