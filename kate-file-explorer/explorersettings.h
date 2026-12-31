#pragma once

#include <QColor>
#include <QString>

struct ExplorerStyleSettings {
    QColor activeColor = QColor(QStringLiteral("#4fc1ff"));
    bool highlightActiveRow = true;
    bool highlightBranchLines = true;
    double branchLineWidth = 1.75;
    int rowFillOpacityPct = 22;
    bool singleClickOpen = true;

    static ExplorerStyleSettings defaults();
    static ExplorerStyleSettings load();
    void save() const;

    bool operator==(const ExplorerStyleSettings &other) const;
    bool operator!=(const ExplorerStyleSettings &other) const { return !(*this == other); }
};
