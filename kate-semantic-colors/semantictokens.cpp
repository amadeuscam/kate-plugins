#include "semantictokens.h"

#include <QJsonArray>
#include <QSet>

bool SemanticTokensDecoder::isHighlightableType(const QString &type)
{
    static const QSet<QString> kSkipTypes = {
        QStringLiteral("comment"),
        QStringLiteral("string"),
        QStringLiteral("keyword"),
        QStringLiteral("modifier"),
        QStringLiteral("number"),
        QStringLiteral("operator"),
        QStringLiteral("regexp"),
        QStringLiteral("punctuation"),
        QStringLiteral("formatSpecifier"),
        QStringLiteral("escapeSequence"),
    };
    return !type.isEmpty() && !kSkipTypes.contains(type);
}

QVector<SemanticToken> SemanticTokensDecoder::decode(const QJsonObject &legend, const QJsonObject &result)
{
    QVector<SemanticToken> out;
    const QJsonArray data = result.value(QStringLiteral("data")).toArray();
    if (data.size() < 5) {
        return out;
    }

    const QJsonArray typesArr = legend.value(QStringLiteral("tokenTypes")).toArray();
    const QJsonArray modsArr = legend.value(QStringLiteral("tokenModifiers")).toArray();

    QStringList tokenTypes;
    tokenTypes.reserve(typesArr.size());
    for (const QJsonValue &v : typesArr) {
        tokenTypes.append(v.toString());
    }

    QStringList tokenModifiers;
    tokenModifiers.reserve(modsArr.size());
    for (const QJsonValue &v : modsArr) {
        tokenModifiers.append(v.toString());
    }

    out.reserve(data.size() / 5);
    int curLine = 0;
    int curCol = 0;

    for (int i = 0; i + 4 < data.size(); i += 5) {
        const int deltaLine = data[i].toInt(-1);
        const int deltaStart = data[i + 1].toInt(-1);
        const int length = data[i + 2].toInt(0);
        const int typeIdx = data[i + 3].toInt(-1);
        const quint32 modMask = static_cast<quint32>(data[i + 4].toInteger(0));

        if (deltaLine < 0 || deltaStart < 0 || length <= 0) {
            continue;
        }
        if (deltaLine > 0) {
            curLine += deltaLine;
            curCol = deltaStart;
        } else {
            curCol += deltaStart;
        }

        if (typeIdx < 0 || typeIdx >= tokenTypes.size()) {
            continue;
        }
        const QString &typeName = tokenTypes[typeIdx];
        if (!isHighlightableType(typeName)) {
            continue;
        }

        SemanticToken tok;
        tok.line = curLine;
        tok.column = curCol;
        tok.length = length;
        tok.type = typeName;

        if (modMask != 0) {
            for (int bit = 0; bit < tokenModifiers.size() && bit < 32; ++bit) {
                if ((modMask & (1u << bit)) != 0u) {
                    tok.modifiers.append(tokenModifiers[bit]);
                }
            }
        }
        out.append(std::move(tok));
    }

    return out;
}
