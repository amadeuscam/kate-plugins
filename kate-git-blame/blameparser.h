#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

struct BlameLine {
    QString author;
    QString email;
    QString dateTime;
    QString hash;
    QString summary;
    bool uncommitted = false;

    QString inlineText() const;
};

bool parseBlame(const QByteArray &output, QVector<BlameLine> &result);
