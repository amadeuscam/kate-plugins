#include "fallbacktokenizer.h"

#include <QSet>

namespace
{

bool isIdentStart(QChar c)
{
    return c.isLetter() || c == QLatin1Char('_');
}

bool isIdentChar(QChar c)
{
    return c.isLetterOrNumber() || c == QLatin1Char('_');
}

bool isAllUpperConst(const QString &s)
{
    if (s.size() < 2) {
        return false;
    }
    bool hasAlpha = false;
    for (QChar c : s) {
        if (c.isLower()) {
            return false;
        }
        if (c.isUpper()) {
            hasAlpha = true;
        }
    }
    return hasAlpha;
}

bool isPascalCaseType(const QString &s)
{
    if (s.size() < 2 || !s[0].isUpper()) {
        return false;
    }
    bool hasLower = false;
    for (int i = 1; i < s.size(); ++i) {
        if (s[i].isLower()) {
            hasLower = true;
            break;
        }
    }
    return hasLower;
}

const QSet<QString> &keywordsFor(FallbackTokenizer::Language lang)
{
    using L = FallbackTokenizer::Language;
    static const QSet<QString> pyKw = {
        QStringLiteral("False"),   QStringLiteral("None"),     QStringLiteral("True"),     QStringLiteral("and"),
        QStringLiteral("as"),      QStringLiteral("assert"),   QStringLiteral("async"),    QStringLiteral("await"),
        QStringLiteral("break"),   QStringLiteral("case"),     QStringLiteral("class"),    QStringLiteral("continue"),
        QStringLiteral("def"),     QStringLiteral("del"),      QStringLiteral("elif"),     QStringLiteral("else"),
        QStringLiteral("except"),  QStringLiteral("finally"),  QStringLiteral("for"),      QStringLiteral("from"),
        QStringLiteral("global"),  QStringLiteral("if"),       QStringLiteral("import"),   QStringLiteral("in"),
        QStringLiteral("is"),      QStringLiteral("lambda"),   QStringLiteral("match"),    QStringLiteral("nonlocal"),
        QStringLiteral("not"),     QStringLiteral("or"),       QStringLiteral("pass"),     QStringLiteral("raise"),
        QStringLiteral("return"),  QStringLiteral("try"),      QStringLiteral("while"),    QStringLiteral("with"),
        QStringLiteral("yield"),   QStringLiteral("int"),      QStringLiteral("str"),      QStringLiteral("float"),
        QStringLiteral("bool"),    QStringLiteral("bytes"),    QStringLiteral("list"),     QStringLiteral("dict"),
        QStringLiteral("set"),     QStringLiteral("tuple"),    QStringLiteral("object"),   QStringLiteral("type"),
    };
    static const QSet<QString> jsKw = {
        QStringLiteral("as"),         QStringLiteral("async"),      QStringLiteral("await"),      QStringLiteral("break"),
        QStringLiteral("case"),       QStringLiteral("catch"),      QStringLiteral("class"),      QStringLiteral("const"),
        QStringLiteral("continue"),   QStringLiteral("debugger"),   QStringLiteral("default"),    QStringLiteral("delete"),
        QStringLiteral("do"),         QStringLiteral("else"),       QStringLiteral("enum"),       QStringLiteral("export"),
        QStringLiteral("extends"),    QStringLiteral("false"),      QStringLiteral("finally"),    QStringLiteral("for"),
        QStringLiteral("from"),       QStringLiteral("function"),   QStringLiteral("get"),        QStringLiteral("if"),
        QStringLiteral("implements"), QStringLiteral("import"),     QStringLiteral("in"),         QStringLiteral("instanceof"),
        QStringLiteral("interface"),  QStringLiteral("let"),        QStringLiteral("new"),        QStringLiteral("null"),
        QStringLiteral("of"),         QStringLiteral("package"),    QStringLiteral("private"),    QStringLiteral("protected"),
        QStringLiteral("public"),     QStringLiteral("readonly"),   QStringLiteral("return"),     QStringLiteral("set"),
        QStringLiteral("static"),     QStringLiteral("switch"),     QStringLiteral("throw"),      QStringLiteral("true"),
        QStringLiteral("try"),        QStringLiteral("type"),       QStringLiteral("typeof"),     QStringLiteral("undefined"),
        QStringLiteral("var"),        QStringLiteral("void"),       QStringLiteral("while"),      QStringLiteral("with"),
        QStringLiteral("yield"),      QStringLiteral("number"),     QStringLiteral("string"),     QStringLiteral("boolean"),
        QStringLiteral("any"),        QStringLiteral("unknown"),    QStringLiteral("never"),
    };
    static const QSet<QString> rustKw = {
        QStringLiteral("as"),     QStringLiteral("async"), QStringLiteral("await"),  QStringLiteral("break"),
        QStringLiteral("const"),  QStringLiteral("continue"), QStringLiteral("crate"), QStringLiteral("dyn"),
        QStringLiteral("else"),   QStringLiteral("enum"),  QStringLiteral("extern"), QStringLiteral("false"),
        QStringLiteral("fn"),     QStringLiteral("for"),   QStringLiteral("if"),     QStringLiteral("impl"),
        QStringLiteral("in"),     QStringLiteral("let"),   QStringLiteral("loop"),   QStringLiteral("match"),
        QStringLiteral("mod"),    QStringLiteral("move"),  QStringLiteral("mut"),    QStringLiteral("pub"),
        QStringLiteral("ref"),    QStringLiteral("return"), QStringLiteral("static"), QStringLiteral("struct"),
        QStringLiteral("super"),  QStringLiteral("trait"), QStringLiteral("true"),   QStringLiteral("type"),
        QStringLiteral("unsafe"), QStringLiteral("use"),   QStringLiteral("where"),  QStringLiteral("while"),
        QStringLiteral("bool"),   QStringLiteral("char"),  QStringLiteral("str"),    QStringLiteral("i8"),
        QStringLiteral("i16"),    QStringLiteral("i32"),   QStringLiteral("i64"),    QStringLiteral("i128"),
        QStringLiteral("isize"),  QStringLiteral("u8"),    QStringLiteral("u16"),    QStringLiteral("u32"),
        QStringLiteral("u64"),    QStringLiteral("u128"),  QStringLiteral("usize"),  QStringLiteral("f32"),
        QStringLiteral("f64"),
    };
    static const QSet<QString> cppKw = {
        QStringLiteral("alignas"),   QStringLiteral("alignof"),  QStringLiteral("auto"),      QStringLiteral("bool"),
        QStringLiteral("break"),     QStringLiteral("case"),     QStringLiteral("catch"),     QStringLiteral("char"),
        QStringLiteral("class"),     QStringLiteral("const"),    QStringLiteral("constexpr"), QStringLiteral("continue"),
        QStringLiteral("default"),   QStringLiteral("delete"),   QStringLiteral("do"),        QStringLiteral("double"),
        QStringLiteral("else"),      QStringLiteral("enum"),     QStringLiteral("explicit"),  QStringLiteral("extern"),
        QStringLiteral("false"),     QStringLiteral("float"),    QStringLiteral("for"),       QStringLiteral("friend"),
        QStringLiteral("goto"),      QStringLiteral("if"),       QStringLiteral("inline"),    QStringLiteral("int"),
        QStringLiteral("long"),      QStringLiteral("mutable"),  QStringLiteral("namespace"), QStringLiteral("new"),
        QStringLiteral("noexcept"),  QStringLiteral("nullptr"),  QStringLiteral("operator"),  QStringLiteral("override"),
        QStringLiteral("private"),   QStringLiteral("protected"), QStringLiteral("public"),   QStringLiteral("return"),
        QStringLiteral("short"),     QStringLiteral("signed"),   QStringLiteral("sizeof"),    QStringLiteral("static"),
        QStringLiteral("struct"),    QStringLiteral("switch"),   QStringLiteral("template"),  QStringLiteral("throw"),
        QStringLiteral("true"),      QStringLiteral("try"),      QStringLiteral("typedef"),   QStringLiteral("typename"),
        QStringLiteral("union"),     QStringLiteral("unsigned"), QStringLiteral("using"),     QStringLiteral("virtual"),
        QStringLiteral("void"),      QStringLiteral("volatile"), QStringLiteral("while"),     QStringLiteral("final"),
        QStringLiteral("Q_OBJECT"),  QStringLiteral("Q_SLOTS"),  QStringLiteral("Q_SIGNALS"),
    };
    static const QSet<QString> goKw = {
        QStringLiteral("break"),   QStringLiteral("case"),      QStringLiteral("chan"),    QStringLiteral("const"),
        QStringLiteral("continue"), QStringLiteral("default"),  QStringLiteral("defer"),   QStringLiteral("else"),
        QStringLiteral("fallthrough"), QStringLiteral("for"),   QStringLiteral("func"),    QStringLiteral("go"),
        QStringLiteral("goto"),    QStringLiteral("if"),        QStringLiteral("import"),  QStringLiteral("interface"),
        QStringLiteral("map"),     QStringLiteral("package"),   QStringLiteral("range"),   QStringLiteral("return"),
        QStringLiteral("select"),  QStringLiteral("struct"),    QStringLiteral("switch"),  QStringLiteral("type"),
        QStringLiteral("var"),     QStringLiteral("true"),      QStringLiteral("false"),   QStringLiteral("nil"),
        QStringLiteral("int"),     QStringLiteral("int64"),     QStringLiteral("string"),  QStringLiteral("bool"),
        QStringLiteral("byte"),    QStringLiteral("rune"),      QStringLiteral("error"),   QStringLiteral("any"),
    };
    static const QSet<QString> empty;
    switch (lang) {
    case L::Python:
        return pyKw;
    case L::JsTs:
        return jsKw;
    case L::Rust:
        return rustKw;
    case L::Cpp:
        return cppKw;
    case L::Go:
        return goKw;
    default:
        return empty;
    }
}

struct LineToken {
    int col = 0;
    int len = 0;
    QString text;
    bool isIdent = false;
    QChar punct = QChar();
};

// Strips comments and strings while tracking multi-line comment/triple-quote state,
// returning significant identifier and punctuation tokens on this line.
QVector<LineToken> scanCodeLine(
    const QString &line,
    FallbackTokenizer::Language lang,
    bool &inBlockComment,
    QChar &pyTripleQuote)
{
    QVector<LineToken> tokens;
    const int n = line.size();
    const bool hashComments = (lang == FallbackTokenizer::Language::Python);
    const bool slashComments = !hashComments;

    int i = 0;
    while (i < n) {
        const QChar c = line[i];

        if (pyTripleQuote != QChar()) {
            if (i + 2 < n && line[i] == pyTripleQuote && line[i + 1] == pyTripleQuote && line[i + 2] == pyTripleQuote) {
                pyTripleQuote = QChar();
                i += 3;
            } else {
                ++i;
            }
            continue;
        }

        if (inBlockComment) {
            if (i + 1 < n && line[i] == QLatin1Char('*') && line[i + 1] == QLatin1Char('/')) {
                inBlockComment = false;
                i += 2;
            } else {
                ++i;
            }
            continue;
        }

        if (c.isSpace()) {
            ++i;
            continue;
        }

        if (hashComments && c == QLatin1Char('#')) {
            break;
        }
        if (slashComments && i + 1 < n && c == QLatin1Char('/') && line[i + 1] == QLatin1Char('/')) {
            break;
        }
        if (slashComments && i + 1 < n && c == QLatin1Char('/') && line[i + 1] == QLatin1Char('*')) {
            inBlockComment = true;
            i += 2;
            continue;
        }

        // Python triple-quoted strings
        if (hashComments && (c == QLatin1Char('"') || c == QLatin1Char('\'')) && i + 2 < n
            && line[i + 1] == c && line[i + 2] == c) {
            pyTripleQuote = c;
            i += 3;
            continue;
        }

        // Regular strings (skip Rust lifetimes like 'a / 'static)
        if (c == QLatin1Char('"') || c == QLatin1Char('`')
            || (c == QLatin1Char('\'') && lang != FallbackTokenizer::Language::Rust)) {
            const QChar q = c;
            ++i;
            while (i < n) {
                if (line[i] == QLatin1Char('\\') && i + 1 < n) {
                    i += 2;
                    continue;
                }
                if (line[i] == q) {
                    ++i;
                    break;
                }
                ++i;
            }
            continue;
        }

        // Rust char literal vs lifetime
        if (lang == FallbackTokenizer::Language::Rust && c == QLatin1Char('\'')) {
            if (i + 2 < n && line[i + 2] == QLatin1Char('\'')) {
                i += 3;
                continue;
            }
            if (i + 3 < n && line[i + 1] == QLatin1Char('\\') && line[i + 3] == QLatin1Char('\'')) {
                i += 4;
                continue;
            }
            // Lifetime token: 'a, 'static
            if (i + 1 < n && isIdentStart(line[i + 1])) {
                int j = i + 2;
                while (j < n && isIdentChar(line[j])) {
                    ++j;
                }
                tokens.append({i, j - i, line.mid(i, j - i), false, QLatin1Char('\'')});
                i = j;
                continue;
            }
            ++i;
            continue;
        }

        if (isIdentStart(c)) {
            int j = i + 1;
            while (j < n && isIdentChar(line[j])) {
                ++j;
            }
            tokens.append({i, j - i, line.mid(i, j - i), true, QChar()});
            i = j;
            continue;
        }

        // Track meaningful punctuation for structural context
        if (c == QLatin1Char('(') || c == QLatin1Char(')') || c == QLatin1Char('.')
            || c == QLatin1Char(':') || c == QLatin1Char(',') || c == QLatin1Char('@')
            || c == QLatin1Char('!') || c == QLatin1Char('=') || c == QLatin1Char('>')) {
            tokens.append({i, 1, QString(c), false, c});
        }
        ++i;
    }

    return tokens;
}

} // namespace

FallbackTokenizer::Language FallbackTokenizer::detectLanguage(const QString &highlightingMode, const QString &fileName)
{
    const QString m = highlightingMode.toLower();
    const QString f = fileName.toLower();

    if (m.contains(QStringLiteral("python")) || f.endsWith(QStringLiteral(".py")) || f.endsWith(QStringLiteral(".pyi"))) {
        return Language::Python;
    }
    if (m.contains(QStringLiteral("typescript")) || m.contains(QStringLiteral("javascript"))
        || m.contains(QStringLiteral("tsx")) || m.contains(QStringLiteral("jsx"))
        || f.endsWith(QStringLiteral(".ts")) || f.endsWith(QStringLiteral(".tsx"))
        || f.endsWith(QStringLiteral(".js")) || f.endsWith(QStringLiteral(".jsx"))
        || f.endsWith(QStringLiteral(".mjs")) || f.endsWith(QStringLiteral(".cjs"))) {
        return Language::JsTs;
    }
    if (m == QStringLiteral("rust") || f.endsWith(QStringLiteral(".rs"))) {
        return Language::Rust;
    }
    if (m.contains(QStringLiteral("c++")) || m == QStringLiteral("c") || m.contains(QStringLiteral("iso c"))
        || f.endsWith(QStringLiteral(".cpp")) || f.endsWith(QStringLiteral(".cc"))
        || f.endsWith(QStringLiteral(".cxx")) || f.endsWith(QStringLiteral(".hpp"))
        || f.endsWith(QStringLiteral(".h")) || f.endsWith(QStringLiteral(".c"))) {
        return Language::Cpp;
    }
    if (m == QStringLiteral("go") || f.endsWith(QStringLiteral(".go"))) {
        return Language::Go;
    }
    return Language::None;
}

QVector<SemanticToken> FallbackTokenizer::tokenize(
    const QStringList &lines,
    Language lang,
    int startLine,
    int endLine)
{
    QVector<SemanticToken> out;
    if (lang == Language::None || lines.isEmpty()) {
        return out;
    }

    const int lastLine = (endLine < 0 || endLine >= lines.size()) ? (lines.size() - 1) : endLine;
    const int firstLine = qMax(0, startLine);
    const QSet<QString> &kws = keywordsFor(lang);

    bool inBlockComment = false;
    QChar pyTripleQuote = QChar();

    // Advance multiline comment / string state cleanly up to firstLine
    for (int l = 0; l < firstLine && l < lines.size(); ++l) {
        scanCodeLine(lines[l], lang, inBlockComment, pyTripleQuote);
    }

    QSet<QString> knownParams;
    int paramScopeLinesLeft = 0;

    for (int l = firstLine; l <= lastLine; ++l) {
        const QString &line = lines[l];
        const QVector<LineToken> toks = scanCodeLine(line, lang, inBlockComment, pyTripleQuote);
        if (toks.isEmpty()) {
            continue;
        }

        if (paramScopeLinesLeft > 0) {
            --paramScopeLinesLeft;
            if (paramScopeLinesLeft == 0) {
                knownParams.clear();
            }
        }

        // Check if this line starts a function signature to collect parameter names
        const int tc = toks.size();
        bool inParamList = false;
        int parenDepth = 0;
        bool expectParamName = false;
        bool isImportLine = (toks[0].isIdent
            && (toks[0].text == QStringLiteral("import") || toks[0].text == QStringLiteral("from")
                || toks[0].text == QStringLiteral("use")));
        bool seenImportKeyword = (toks[0].isIdent && toks[0].text == QStringLiteral("import"));

        for (int i = 0; i < tc; ++i) {
            const LineToken &tk = toks[i];

            // Rust lifetimes
            if (lang == Language::Rust && tk.punct == QLatin1Char('\'')) {
                out.append({l, tk.col, tk.len, QStringLiteral("lifetime"), {}});
                continue;
            }

            // Track parameter list parentheses after def / fn / function
            if (inParamList) {
                if (tk.punct == QLatin1Char('(')) {
                    ++parenDepth;
                    if (parenDepth == 1) {
                        expectParamName = true;
                    }
                    continue;
                }
                if (tk.punct == QLatin1Char(')')) {
                    --parenDepth;
                    if (parenDepth <= 0) {
                        inParamList = false;
                        expectParamName = false;
                    }
                    continue;
                }
                if (parenDepth == 1 && tk.punct == QLatin1Char(',')) {
                    expectParamName = true;
                    continue;
                }
                if (parenDepth == 1 && (tk.punct == QLatin1Char(':') || tk.punct == QLatin1Char('='))) {
                    expectParamName = false;
                    continue;
                }
            }

            if (!tk.isIdent) {
                continue;
            }

            const QString &word = tk.text;
            const LineToken *prev = (i > 0) ? &toks[i - 1] : nullptr;
            const LineToken *prev2 = (i > 1) ? &toks[i - 2] : nullptr;
            const LineToken *next = (i + 1 < tc) ? &toks[i + 1] : nullptr;

            // Language self/this/cls
            if ((lang == Language::Python && (word == QStringLiteral("self") || word == QStringLiteral("cls")))
                || (lang == Language::JsTs && (word == QStringLiteral("this") || word == QStringLiteral("super")))
                || (lang == Language::Rust && word == QStringLiteral("self"))
                || (lang == Language::Cpp && word == QStringLiteral("this"))) {
                out.append({l, tk.col, tk.len, QStringLiteral("selfParameter"), {}});
                if (inParamList && parenDepth == 1) {
                    expectParamName = false;
                }
                continue;
            }

            if (lang == Language::Rust && word == QStringLiteral("Self")) {
                out.append({l, tk.col, tk.len, QStringLiteral("class"), {}});
                continue;
            }

            // Python builtin constants
            if (lang == Language::Python
                && (word == QStringLiteral("True") || word == QStringLiteral("False") || word == QStringLiteral("None"))) {
                out.append({l, tk.col, tk.len, QStringLiteral("builtinConstant"), {QStringLiteral("readonly")}});
                continue;
            }

            // Track "from X import Y"
            if (isImportLine && word == QStringLiteral("import")) {
                seenImportKeyword = true;
                continue;
            }

            if (kws.contains(word)) {
                continue;
            }

            // Decorator (@decorator)
            if (prev && prev->punct == QLatin1Char('@')) {
                out.append({l, tk.col, tk.len, QStringLiteral("decorator"), {}});
                continue;
            }

            // Rust macro invocation: println!(...)
            if (lang == Language::Rust && next && next->punct == QLatin1Char('!')) {
                out.append({l, tk.col, tk.len, QStringLiteral("macro"), {}});
                continue;
            }

            // Class / struct / interface / enum / trait / type declaration
            if (prev && prev->isIdent
                && (prev->text == QStringLiteral("class") || prev->text == QStringLiteral("struct")
                    || prev->text == QStringLiteral("interface") || prev->text == QStringLiteral("enum")
                    || prev->text == QStringLiteral("trait") || prev->text == QStringLiteral("type"))) {
                out.append({l, tk.col, tk.len, QStringLiteral("class"), {QStringLiteral("definition")}});
                continue;
            }

            // Function / method definition: def foo(...), fn foo(...), function foo(...), func foo(...)
            if (prev && prev->isIdent
                && (prev->text == QStringLiteral("def") || prev->text == QStringLiteral("fn")
                    || prev->text == QStringLiteral("function") || prev->text == QStringLiteral("func"))) {
                out.append({l, tk.col, tk.len, QStringLiteral("function"), {QStringLiteral("definition")}});
                knownParams.clear();
                paramScopeLinesLeft = 28;
                inParamList = true;
                parenDepth = 0;
                continue;
            }

            // Parameter inside function signature
            if (inParamList && parenDepth == 1 && expectParamName) {
                // Skip C++/Go type name right before parameter name (e.g. `const QString &name`)
                const bool followedByIdent = (next && next->isIdent && !kws.contains(next->text));
                if (!followedByIdent && !isPascalCaseType(word)) {
                    out.append({l, tk.col, tk.len, QStringLiteral("parameter"), {QStringLiteral("definition")}});
                    knownParams.insert(word);
                    expectParamName = false;
                    continue;
                }
            }

            // Imports / namespaces (import os, from pathlib import Path, use std::io)
            if (isImportLine) {
                if (isPascalCaseType(word)) {
                    out.append({l, tk.col, tk.len, QStringLiteral("class"), {}});
                } else if (isAllUpperConst(word)) {
                    out.append({l, tk.col, tk.len, QStringLiteral("variable"), {QStringLiteral("readonly")}});
                } else if (!seenImportKeyword || (prev && prev->isIdent && prev->text == QStringLiteral("import"))) {
                    out.append({l, tk.col, tk.len, QStringLiteral("namespace"), {}});
                } else {
                    out.append({l, tk.col, tk.len, QStringLiteral("namespace"), {}});
                }
                continue;
            }

            // Namespace prefix: std::vector, fmt::format
            if ((lang == Language::Cpp || lang == Language::Rust) && next && next->punct == QLatin1Char(':')
                && i + 2 < tc && toks[i + 2].punct == QLatin1Char(':')) {
                if (isPascalCaseType(word)) {
                    out.append({l, tk.col, tk.len, QStringLiteral("class"), {}});
                } else {
                    out.append({l, tk.col, tk.len, QStringLiteral("namespace"), {}});
                }
                continue;
            }

            // Member access: obj.method(...) vs obj.property, ptr->field
            const bool afterDot = (prev && prev->punct == QLatin1Char('.'));
            const bool afterArrow = (prev && prev->punct == QLatin1Char('>') && prev2 && line.mid(prev2->col, 2) == QStringLiteral("->"));
            if (afterDot || afterArrow) {
                if (next && next->punct == QLatin1Char('(')) {
                    out.append({l, tk.col, tk.len, QStringLiteral("method"), {}});
                } else if (isAllUpperConst(word)) {
                    out.append({l, tk.col, tk.len, QStringLiteral("enumMember"), {QStringLiteral("readonly")}});
                } else {
                    out.append({l, tk.col, tk.len, QStringLiteral("property"), {}});
                }
                continue;
            }

            // Function / constructor call: foo(...) or MyClass(...)
            if (next && next->punct == QLatin1Char('(')) {
                if (isPascalCaseType(word)) {
                    out.append({l, tk.col, tk.len, QStringLiteral("class"), {}});
                } else {
                    out.append({l, tk.col, tk.len, QStringLiteral("function"), {}});
                }
                continue;
            }

            // C++ member variables m_foo
            if (lang == Language::Cpp && word.startsWith(QStringLiteral("m_")) && word.size() > 2) {
                out.append({l, tk.col, tk.len, QStringLiteral("property"), {}});
                continue;
            }

            // UPPER_SNAKE_CASE constants
            if (isAllUpperConst(word)) {
                out.append({l, tk.col, tk.len, QStringLiteral("variable"), {QStringLiteral("readonly")}});
                continue;
            }

            // PascalCase types / classes
            if (isPascalCaseType(word)) {
                out.append({l, tk.col, tk.len, QStringLiteral("class"), {}});
                continue;
            }

            // Known function parameter used in body
            if (knownParams.contains(word)) {
                out.append({l, tk.col, tk.len, QStringLiteral("parameter"), {}});
                continue;
            }

            // Remaining identifier -> subtle variable highlight
            out.append({l, tk.col, tk.len, QStringLiteral("variable"), {}});
        }
    }

    return out;
}
