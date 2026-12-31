#include "explorersettings.h"

#include <QSettings>
#include <QtGlobal>
#include <cmath>

ExplorerStyleSettings ExplorerStyleSettings::defaults()
{
    return ExplorerStyleSettings{};
}

ExplorerStyleSettings ExplorerStyleSettings::load()
{
    ExplorerStyleSettings s = defaults();
    QSettings cfg(QStringLiteral("kate-plugins"), QStringLiteral("kate-file-explorer"));
    const QString colorHex = cfg.value(QStringLiteral("appearance/activeColor"), s.activeColor.name()).toString();
    const QColor parsed(colorHex);
    if (parsed.isValid()) {
        s.activeColor = parsed;
    }
    s.highlightActiveRow = cfg.value(QStringLiteral("appearance/highlightActiveRow"), s.highlightActiveRow).toBool();
    s.highlightBranchLines = cfg.value(QStringLiteral("appearance/highlightBranchLines"), s.highlightBranchLines).toBool();
    s.branchLineWidth = qBound(1.0, cfg.value(QStringLiteral("appearance/branchLineWidth"), s.branchLineWidth).toDouble(), 4.0);
    s.rowFillOpacityPct = qBound(0, cfg.value(QStringLiteral("appearance/rowFillOpacityPct"), s.rowFillOpacityPct).toInt(), 100);
    s.singleClickOpen = cfg.value(QStringLiteral("behavior/singleClickOpen"), s.singleClickOpen).toBool();
    return s;
}

void ExplorerStyleSettings::save() const
{
    QSettings cfg(QStringLiteral("kate-plugins"), QStringLiteral("kate-file-explorer"));
    cfg.setValue(QStringLiteral("appearance/activeColor"), activeColor.name());
    cfg.setValue(QStringLiteral("appearance/highlightActiveRow"), highlightActiveRow);
    cfg.setValue(QStringLiteral("appearance/highlightBranchLines"), highlightBranchLines);
    cfg.setValue(QStringLiteral("appearance/branchLineWidth"), qBound(1.0, branchLineWidth, 4.0));
    cfg.setValue(QStringLiteral("appearance/rowFillOpacityPct"), qBound(0, rowFillOpacityPct, 100));
    cfg.setValue(QStringLiteral("behavior/singleClickOpen"), singleClickOpen);
}

bool ExplorerStyleSettings::operator==(const ExplorerStyleSettings &other) const
{
    return activeColor == other.activeColor
        && highlightActiveRow == other.highlightActiveRow
        && highlightBranchLines == other.highlightBranchLines
        && std::abs(branchLineWidth - other.branchLineWidth) < 0.01
        && rowFillOpacityPct == other.rowFillOpacityPct
        && singleClickOpen == other.singleClickOpen;
}
