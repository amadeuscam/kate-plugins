#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

struct SemanticToken {
    int line = 0;
    int column = 0;
    int length = 0;
    QString type;
    QStringList modifiers;
};

class SemanticTokensDecoder
{
public:
    // Decodes LSP textDocument/semanticTokens/full relative 5-int array using server legend.
    // Filters out lexical-only types (comment, string, keyword, number, operator) so KSyntaxHighlighting
    // preserves escape sequences, f-strings, regexes, and docstrings cleanly.
    static QVector<SemanticToken> decode(const QJsonObject &legend, const QJsonObject &result);

    // Returns true if a token type should be colored by the semantic overlay.
    static bool isHighlightableType(const QString &type);

    // Converts a token (column, length) expressed in the LSP server's negotiated positionEncoding
    // ("utf-8", "utf-16", or "utf-32") into QString UTF-16 code-unit offsets for `line`.
    // Returns false if the converted range is empty or out of bounds.
    static bool convertColumnRange(const QString &line,
                                   int rawColumn,
                                   int rawLength,
                                   const QString &positionEncoding,
                                   int &outColumn,
                                   int &outLength);

    // Returns false if [column, column + length) splits an identifier in half on `line`
    // (a reliable indicator of stale LSP positions after an edit or encoding mismatch).
    static bool isAlignedWithIdentifierBoundaries(const QString &line, int column, int length);
};
