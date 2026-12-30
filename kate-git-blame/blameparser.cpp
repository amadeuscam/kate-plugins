#include "blameparser.h"

#include <QDateTime>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>

QString formatGitRelativeAge(qint64 timestamp, qint64 nowEpoch)
{
    if (timestamp <= 0) {
        return {};
    }
    const qint64 now = (nowEpoch > 0) ? nowEpoch : QDateTime::currentSecsSinceEpoch();
    const qint64 d = std::max<qint64>(0, now - timestamp);
    if (d < 60) {
        return QStringLiteral("just now");
    }
    if (d < 3600) {
        return QStringLiteral("%1m ago").arg(d / 60);
    }
    if (d < 86400) {
        return QStringLiteral("%1h ago").arg(d / 3600);
    }
    if (d < 86400 * 30) {
        return QStringLiteral("%1d ago").arg(d / 86400);
    }
    if (d < 86400 * 365) {
        return QStringLiteral("%1mo ago").arg(std::max<qint64>(1, d / (86400 * 30)));
    }
    return QStringLiteral("%1y ago").arg(std::max<qint64>(1, d / (86400 * 365)));
}

QColor gitHeatmapColorForAge(qint64 timestamp, qint64 nowEpoch)
{
    // GitLens-style age heatmap: hot amber/orange for very recent edits -> cool blue/slate for older commits.
    if (timestamp <= 0) {
        return QColor(QStringLiteral("#3b82f6"));
    }
    const qint64 now = (nowEpoch > 0) ? nowEpoch : QDateTime::currentSecsSinceEpoch();
    const double days = std::max(0.0, static_cast<double>(now - timestamp) / 86400.0);

    // Log-compressed recency score t in [0..1] (1 = today, 0 = >= 365 days)
    const double t = 1.0 - std::clamp(std::log1p(days) / std::log1p(365.0), 0.0, 1.0);

    if (t >= 0.5) {
        // Cool cyan (#38bdf8) -> warm amber (#f59e0b) -> hot orange (#f97316)
        const double u = (t - 0.5) * 2.0;
        const int r = qRound(245 + (249 - 245) * u);
        const int g = qRound(158 + (115 - 158) * u);
        const int b = qRound(11 + (22 - 11) * u);
        return QColor(r, g, b);
    }
    // Deep cool slate-blue (#3b4f6e) -> vibrant sky blue (#38bdf8)
    const double u = t * 2.0;
    const int r = qRound(59 + (56 - 59) * u);
    const int g = qRound(79 + (189 - 79) * u);
    const int b = qRound(110 + (248 - 110) * u);
    return QColor(r, g, b);
}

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
            current.timestamp = seconds;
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
        return QStringLiteral("Uncommitted");
    }
    return QStringLiteral("%1 · %2 · %3").arg(author, dateTime, summary);
}

QString BlameLine::relativeAge(qint64 nowEpoch) const
{
    if (uncommitted) {
        return QStringLiteral("uncommitted");
    }
    return formatGitRelativeAge(timestamp, nowEpoch);
}

QColor BlameLine::heatmapColor(qint64 nowEpoch) const
{
    if (uncommitted) {
        return QColor(QStringLiteral("#22c55e")); // Fresh green for local uncommitted edits
    }
    return gitHeatmapColorForAge(timestamp, nowEpoch);
}
