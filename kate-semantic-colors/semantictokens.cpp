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

bool SemanticTokensDecoder::convertColumnRange(const QString &line,
                                               int rawColumn,
                                               int rawLength,
                                               const QString &positionEncoding,
                                               int &outColumn,
                                               int &outLength)
{
    const int n = line.size();
    if (rawColumn < 0 || rawLength <= 0 || n <= 0) {
        return false;
    }

    const QString enc = positionEncoding.trimmed().toLower();
    if (enc.isEmpty() || enc == QStringLiteral("utf-16")) {
        if (rawColumn >= n) {
            return false;
        }
        outColumn = rawColumn;
        outLength = qMin(rawLength, n - rawColumn);
        return outLength > 0;
    }

    if (enc == QStringLiteral("utf-8")) {
        const int targetStart = rawColumn;
        const int targetEnd = rawColumn + rawLength;
        int byteOff = 0;
        int startIdx = -1;
        int endIdx = -1;

        int i = 0;
        while (i < n) {
            if (startIdx < 0 && byteOff >= targetStart) {
                startIdx = i;
            }
            if (startIdx >= 0 && byteOff >= targetEnd) {
                endIdx = i;
                break;
            }
            const ushort u = line.at(i).unicode();
            if (u <= 0x7Fu) {
                byteOff += 1;
                i += 1;
            } else if (u <= 0x7FFu) {
                byteOff += 2;
                i += 1;
            } else if (QChar::isHighSurrogate(u) && i + 1 < n && QChar::isLowSurrogate(line.at(i + 1).unicode())) {
                byteOff += 4;
                i += 2;
            } else {
                byteOff += 3;
                i += 1;
            }
        }
        if (startIdx < 0) {
            return false;
        }
        if (endIdx < 0) {
            endIdx = (byteOff >= targetEnd) ? n : n;
        }
        outColumn = startIdx;
        outLength = endIdx - startIdx;
        return outLength > 0;
    }

    if (enc == QStringLiteral("utf-32")) {
        const int targetStart = rawColumn;
        const int targetEnd = rawColumn + rawLength;
        int cpOff = 0;
        int startIdx = -1;
        int endIdx = -1;

        int i = 0;
        while (i < n) {
            if (startIdx < 0 && cpOff >= targetStart) {
                startIdx = i;
            }
            if (startIdx >= 0 && cpOff >= targetEnd) {
                endIdx = i;
                break;
            }
            if (QChar::isHighSurrogate(line.at(i).unicode()) && i + 1 < n
                && QChar::isLowSurrogate(line.at(i + 1).unicode())) {
                i += 2;
            } else {
                i += 1;
            }
            cpOff += 1;
        }
        if (startIdx < 0) {
            return false;
        }
        if (endIdx < 0) {
            endIdx = n;
        }
        outColumn = startIdx;
        outLength = endIdx - startIdx;
        return outLength > 0;
    }

    if (rawColumn >= n) {
        return false;
    }
    outColumn = rawColumn;
    outLength = qMin(rawLength, n - rawColumn);
    return outLength > 0;
}

bool SemanticTokensDecoder::isAlignedWithIdentifierBoundaries(const QString &line, int column, int length)
{
    if (column < 0 || length <= 0 || column + length > line.size()) {
        return false;
    }
    auto isWord = [](QChar ch) {
        return ch.isLetterOrNumber() || ch == QLatin1Char('_');
    };
    const QChar first = line.at(column);
    const QChar last = line.at(column + length - 1);
    if (column > 0 && isWord(first) && isWord(line.at(column - 1))) {
        return false;
    }
    if (column + length < line.size() && isWord(last) && isWord(line.at(column + length))) {
        return false;
    }
    return true;
}
