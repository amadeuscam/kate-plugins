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
};
