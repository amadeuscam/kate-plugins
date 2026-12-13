#include "blameparser.h"

#include <QDateTime>
#include <QRegularExpression>

bool parseBlame(const QByteArray &output, QVector<BlameLine> &result)
{
    static const QRegularExpression header(QStringLiteral("^([0-9a-f]{40}|[0-9a-f]{64}) [0-9]+ [0-9]+(?: [0-9]+)?$"));
    QVector<BlameLine> lines;
    BlameLine current;
    bool inEntry = false;
    bool hasAuthor = false;
    bool hasTime = false;
    for (const QByteArray &raw : output.split('\n')) {
        if (raw.startsWith('\t')) {
            if (!inEntry || !hasAuthor || !hasTime) {
                return false;
            }
            lines.append(current);
            inEntry = false;
        } else if (raw.startsWith("author ")) {
            current.author = QString::fromUtf8(raw.sliced(7));
            hasAuthor = true;
        } else if (raw.startsWith("author-mail ")) {
            current.email = QString::fromUtf8(raw.sliced(12));
            if (current.email.startsWith(QLatin1Char('<')) && current.email.endsWith(QLatin1Char('>'))) {
                current.email = current.email.mid(1, current.email.size() - 2);
            }
        } else if (raw.startsWith("author-time ")) {
            bool ok = false;
            const qint64 seconds = raw.sliced(12).toLongLong(&ok);
            if (!ok) {
                return false;
            }
            const QDateTime time = QDateTime::fromSecsSinceEpoch(seconds);
            current.dateTime = time.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
            hasTime = true;
        } else if (raw.startsWith("summary ")) {
            current.summary = QString::fromUtf8(raw.sliced(8));
        } else {
            const auto match = header.match(QString::fromLatin1(raw));
            if (match.hasMatch()) {
                if (inEntry) {
                    return false;
                }
                current = {};
                current.hash = match.captured(1);
                current.uncommitted = current.hash.count(QLatin1Char('0')) == current.hash.size();
                inEntry = true;
                hasAuthor = false;
                hasTime = false;
            }
        }
    }
    if (inEntry) {
        return false;
    }
    result = std::move(lines);
    return true;
}

QString BlameLine::inlineText() const
{
    if (uncommitted) {
        return QStringLiteral("Sin confirmar");
    }
    return QStringLiteral("%1 · %2 · %3").arg(author, dateTime, summary);
}
