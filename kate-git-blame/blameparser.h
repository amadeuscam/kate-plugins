#pragma once

#include <QByteArray>
#include <QColor>
#include <QString>
#include <QVector>

struct BlameLine {
    QString author;
    QString email;
    QString dateTime;
    qint64 timestamp = 0;
    QString hash;
    QString summary;
    bool uncommitted = false;

    QString inlineText() const;
    QString relativeAge(qint64 nowEpoch = -1) const;
    QColor heatmapColor(qint64 nowEpoch = -1) const;
};

QString formatGitRelativeAge(qint64 timestamp, qint64 nowEpoch = -1);
QColor gitHeatmapColorForAge(qint64 timestamp, qint64 nowEpoch = -1);

bool parseBlame(const QByteArray &output, QVector<BlameLine> &result);
