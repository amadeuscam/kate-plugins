#pragma once

#include <QColor>
#include <QList>
#include <QString>
#include <QStringList>

struct GitGraphCommitInput {
    QString hash;
    QStringList parents;
};

struct GitGraphEdge {
    int fromLane = 0;
    int toLane = 0;
    int colorIndex = 0;
};

struct GitGraphRow {
    int lane = 0;
    int colorIndex = 0;
    bool isMerge = false;
    int maxLane = 0;
    // Lines entering the top half of the row (from previous row's active lanes)
    QList<QPair<int, int>> incomingLanes; // (lane, colorIndex)
    // Connections from this row's midpoint down to the bottom edge (parent links & continuing lanes)
    QList<GitGraphEdge> outgoingEdges;
};

class GitGraphLayout {
public:
    static QList<GitGraphRow> compute(const QList<GitGraphCommitInput> &commits);
    static QColor colorForIndex(int colorIndex);
};
