#pragma once

#include "semantictokens.h"

#include <QString>
#include <QStringList>
#include <QVector>

class FallbackTokenizer
{
public:
    enum class Language {
        None,
        Python,
        JsTs,
        Rust,
        Cpp,
        Go,
    };

    static Language detectLanguage(const QString &highlightingMode, const QString &fileName);

    // Produces VS Code-style structural semantic tokens for lines [startLine, endLine] (inclusive)
    // while accurately skipping comments and strings.
    static QVector<SemanticToken> tokenize(
        const QStringList &lines,
        Language lang,
        int startLine = 0,
        int endLine = -1);
};
