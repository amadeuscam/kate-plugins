#include "gitgraph.h"

#include <QVector>
#include <algorithm>

namespace {

struct LaneSlot {
    QString expectedHash; // Empty means free slot
    int colorIndex = 0;
};

int allocateFreeLane(QVector<LaneSlot> &lanes, const QString &hash, int colorIdx)
{
    for (int i = 0; i < lanes.size(); ++i) {
        if (lanes[i].expectedHash.isEmpty()) {
            lanes[i] = {hash, colorIdx};
            return i;
        }
    }
    lanes.append({hash, colorIdx});
    return lanes.size() - 1;
}

void trimTrailingEmpty(QVector<LaneSlot> &lanes)
{
    while (!lanes.isEmpty() && lanes.last().expectedHash.isEmpty()) {
        lanes.removeLast();
    }
}

} // namespace

QColor GitGraphLayout::colorForIndex(int colorIndex)
{
    static const QList<QColor> palette = {
        QColor(QStringLiteral("#4fc1ff")), // Cyan
        QColor(QStringLiteral("#f59e0b")), // Amber
        QColor(QStringLiteral("#a78bfa")), // Violet
        QColor(QStringLiteral("#34d399")), // Emerald
        QColor(QStringLiteral("#f472b6")), // Pink
        QColor(QStringLiteral("#fb7185")), // Coral
        QColor(QStringLiteral("#38bdf8")), // Sky
        QColor(QStringLiteral("#facc15")), // Gold
    };
    const int idx = ((colorIndex % palette.size()) + palette.size()) % palette.size();
    return palette.at(idx);
}

QList<GitGraphRow> GitGraphLayout::compute(const QList<GitGraphCommitInput> &commits)
{
    QList<GitGraphRow> rows;
    rows.reserve(commits.size());

    QVector<LaneSlot> activeLanes;
    int nextColor = 0;

    for (const GitGraphCommitInput &c : commits) {
        GitGraphRow row;
        row.isMerge = c.parents.size() > 1;

        // Snapshot incoming active lanes from above
        for (int i = 0; i < activeLanes.size(); ++i) {
            if (!activeLanes[i].expectedHash.isEmpty()) {
                row.incomingLanes.append({i, activeLanes[i].colorIndex});
            }
        }

        // Find all lanes waiting for this commit
        QList<int> matchingLanes;
        for (int i = 0; i < activeLanes.size(); ++i) {
            if (activeLanes[i].expectedHash == c.hash) {
                matchingLanes.append(i);
            }
        }

        int commitLane = -1;
        int commitColor = 0;
        if (!matchingLanes.isEmpty()) {
            commitLane = matchingLanes.first();
            commitColor = activeLanes[commitLane].colorIndex;
            // Clear duplicate lanes that also pointed to this commit (branches converging into this commit)
            for (int k = 1; k < matchingLanes.size(); ++k) {
                const int dupLane = matchingLanes.at(k);
                row.outgoingEdges.append({dupLane, commitLane, activeLanes[dupLane].colorIndex});
                activeLanes[dupLane].expectedHash.clear();
            }
        } else {
            commitColor = nextColor++;
            commitLane = allocateFreeLane(activeLanes, c.hash, commitColor);
        }

        row.lane = commitLane;
        row.colorIndex = commitColor;

        // Continuing pass-through edges for all OTHER active lanes
        for (int i = 0; i < activeLanes.size(); ++i) {
            if (i != commitLane && !activeLanes[i].expectedHash.isEmpty()) {
                row.outgoingEdges.append({i, i, activeLanes[i].colorIndex});
            }
        }

        // Route this commit to its parent(s)
        if (c.parents.isEmpty()) {
            activeLanes[commitLane].expectedHash.clear();
        } else {
            // Primary parent keeps this lane unless another lane is already tracking it
            const QString &p0 = c.parents.first();
            int existingP0 = -1;
            for (int i = 0; i < activeLanes.size(); ++i) {
                if (i != commitLane && activeLanes[i].expectedHash == p0) {
                    existingP0 = i;
                    break;
                }
            }
            if (existingP0 >= 0) {
                row.outgoingEdges.append({commitLane, existingP0, commitColor});
                activeLanes[commitLane].expectedHash.clear();
            } else {
                activeLanes[commitLane] = {p0, commitColor};
                row.outgoingEdges.append({commitLane, commitLane, commitColor});
            }

            // Additional merge parents
            for (int pIdx = 1; pIdx < c.parents.size(); ++pIdx) {
                const QString &pm = c.parents.at(pIdx);
                int targetLane = -1;
                int edgeColor = 0;
                for (int i = 0; i < activeLanes.size(); ++i) {
                    if (activeLanes[i].expectedHash == pm) {
                        targetLane = i;
                        edgeColor = activeLanes[i].colorIndex;
                        break;
                    }
                }
                if (targetLane < 0) {
                    edgeColor = nextColor++;
                    targetLane = allocateFreeLane(activeLanes, pm, edgeColor);
                }
                row.outgoingEdges.append({commitLane, targetLane, edgeColor});
            }
        }

        int maxL = commitLane;
        for (const auto &in : row.incomingLanes) {
            maxL = std::max(maxL, in.first);
        }
        for (const auto &e : row.outgoingEdges) {
            maxL = std::max({maxL, e.fromLane, e.toLane});
        }
        row.maxLane = maxL;
        rows.append(std::move(row));

        trimTrailingEmpty(activeLanes);
    }

    return rows;
}
