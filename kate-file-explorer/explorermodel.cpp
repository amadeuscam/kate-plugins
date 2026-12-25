#include "explorermodel.h"

#include "fileops.h"

#include <QDir>
#include <QFileInfo>
#include <QMimeData>
#include <QPainter>
#include <QUrl>

// ============================================================================
// ExplorerFileModel
// ============================================================================

ExplorerFileModel::ExplorerFileModel(QObject *parent)
    : QFileSystemModel(parent)
{
    setReadOnly(false);
    setFilter(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::AllDirs);
}

void ExplorerFileModel::setExplorerRoot(const QString &rootPath)
{
    m_explorerRoot = FileOps::normalizeCleanPath(rootPath);
}

void ExplorerFileModel::setGitTracker(GitStatusTracker *tracker)
{
    if (m_gitTracker == tracker) {
        return;
    }
    if (m_gitTracker) {
        disconnect(m_gitTracker, nullptr, this, nullptr);
    }
    m_gitTracker = tracker;
    if (m_gitTracker) {
        connect(m_gitTracker, &GitStatusTracker::statusUpdated, this, &ExplorerFileModel::notifyVisualRefresh);
    }
    notifyVisualRefresh();
}

void ExplorerFileModel::setCutPaths(const QStringList &paths)
{
    m_cutPaths.clear();
    for (const QString &p : paths) {
        const QString clean = FileOps::normalizeCleanPath(p);
        if (!clean.isEmpty()) {
            m_cutPaths.insert(clean);
        }
    }
    notifyVisualRefresh();
}

void ExplorerFileModel::clearCutPaths()
{
    if (m_cutPaths.isEmpty()) {
        return;
    }
    m_cutPaths.clear();
    notifyVisualRefresh();
}

bool ExplorerFileModel::isCutPath(const QString &path) const
{
    return m_cutPaths.contains(FileOps::normalizeCleanPath(path));
}

void ExplorerFileModel::setOpenDocuments(const QSet<QString> &openPaths, const QString &activePath)
{
    QSet<QString> normalized;
    normalized.reserve(openPaths.size());
    for (const QString &p : openPaths) {
        const QString clean = FileOps::normalizeCleanPath(p);
        if (!clean.isEmpty()) {
            normalized.insert(clean);
        }
    }
    const QString cleanActive = FileOps::normalizeCleanPath(activePath);
    if (!cleanActive.isEmpty()) {
        normalized.insert(cleanActive);
    }
    if (normalized == m_openPaths && cleanActive == m_activePath) {
        return;
    }

    auto collectAncestors = [](const QString &filePath, QSet<QString> &out) {
        if (filePath.isEmpty()) {
            return;
        }
        QDir dir = QFileInfo(filePath).absoluteDir();
        for (int depth = 0; depth < 40; ++depth) {
            const QString d = FileOps::normalizeCleanPath(dir.absolutePath());
            if (d.isEmpty() || out.contains(d)) {
                break;
            }
            out.insert(d);
            if (!dir.cdUp()) {
                break;
            }
        }
    };

    QSet<QString> openAnc;
    for (const QString &p : normalized) {
        collectAncestors(p, openAnc);
    }
    QSet<QString> activeAnc;
    collectAncestors(cleanActive, activeAnc);

    m_openPaths = std::move(normalized);
    m_openAncestorDirs = std::move(openAnc);
    m_activeAncestorDirs = std::move(activeAnc);
    m_activePath = cleanActive;
    notifyVisualRefresh();
}

bool ExplorerFileModel::isOpenDocument(const QString &path) const
{
    return !m_openPaths.isEmpty() && m_openPaths.contains(FileOps::normalizeCleanPath(path));
}

bool ExplorerFileModel::isActiveDocument(const QString &path) const
{
    return !m_activePath.isEmpty() && m_activePath == FileOps::normalizeCleanPath(path);
}

bool ExplorerFileModel::hasOpenDescendant(const QString &dirPath) const
{
    return !m_openAncestorDirs.isEmpty() && m_openAncestorDirs.contains(FileOps::normalizeCleanPath(dirPath));
}

bool ExplorerFileModel::hasActiveDescendant(const QString &dirPath) const
{
    return !m_activeAncestorDirs.isEmpty() && m_activeAncestorDirs.contains(FileOps::normalizeCleanPath(dirPath));
}

void ExplorerFileModel::setDarkTheme(bool dark)
{
    if (m_darkTheme == dark) {
        return;
    }
    m_darkTheme = dark;
    notifyVisualRefresh();
}

void ExplorerFileModel::notifyVisualRefresh()
{
    if (m_explorerRoot.isEmpty()) {
        return;
    }
    const QModelIndex rootIdx = index(m_explorerRoot);
    if (!rootIdx.isValid()) {
        return;
    }
    // Emit dataChanged recursively on loaded children so Git badges and cut dimming repaint immediately.
    QList<QModelIndex> stack = {rootIdx};
    while (!stack.isEmpty()) {
        const QModelIndex parent = stack.takeLast();
        const int rows = rowCount(parent);
        if (rows <= 0) {
            continue;
        }
        const QModelIndex topLeft = index(0, 0, parent);
        const QModelIndex bottomRight = index(rows - 1, 0, parent);
        Q_EMIT dataChanged(topLeft,
                           bottomRight,
                           {Qt::DisplayRole,
                            Qt::FontRole,
                            Qt::ForegroundRole,
                            GitBadgeRole,
                            GitColorRole,
                            IsCutRole,
                            IsOpenDocumentRole,
                            IsActiveDocumentRole});
        for (int r = 0; r < rows; ++r) {
            const QModelIndex child = index(r, 0, parent);
            if (isDir(child) && rowCount(child) > 0) {
                stack.append(child);
            }
        }
    }
}

Qt::ItemFlags ExplorerFileModel::flags(const QModelIndex &index) const
{
    if (!index.isValid()) {
        return Qt::ItemIsDropEnabled;
    }
    Qt::ItemFlags f = QFileSystemModel::flags(index);
    // Allow drag on any item and drop on both folders and files (dropping on a file targets its parent dir)
    f |= Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled;
    // Inline editing handled explicitly via our Rename dialog/action so double-click opens files cleanly
    f &= ~Qt::ItemIsEditable;
    return f;
}

Qt::DropActions ExplorerFileModel::supportedDropActions() const
{
    return Qt::MoveAction | Qt::CopyAction;
}

Qt::DropActions ExplorerFileModel::supportedDragActions() const
{
    return Qt::MoveAction | Qt::CopyAction;
}

QStringList ExplorerFileModel::mimeTypes() const
{
    return {QStringLiteral("text/uri-list")};
}

QMimeData *ExplorerFileModel::mimeData(const QModelIndexList &indexes) const
{
    QStringList paths;
    for (const QModelIndex &idx : indexes) {
        if (!idx.isValid() || idx.column() != 0) {
            continue;
        }
        const QString p = FileOps::normalizeCleanPath(filePath(idx));
        if (!p.isEmpty() && !paths.contains(p)) {
            paths.append(p);
        }
    }
    return FileOps::createClipboardMimeData(paths, false);
}

QString ExplorerFileModel::resolveDropDirectory(const QModelIndex &parent) const
{
    if (!parent.isValid()) {
        return m_explorerRoot;
    }
    const QString path = FileOps::normalizeCleanPath(filePath(parent));
    if (path.isEmpty()) {
        return m_explorerRoot;
    }
    QFileInfo fi(path);
    return fi.isDir() ? path : FileOps::normalizeCleanPath(fi.absolutePath());
}

bool ExplorerFileModel::canDropMimeData(const QMimeData *data,
                                        Qt::DropAction action,
                                        int /*row*/,
                                        int /*column*/,
                                        const QModelIndex &parent) const
{
    if (!data || !data->hasUrls() || (action != Qt::MoveAction && action != Qt::CopyAction)) {
        return false;
    }
    const QString targetDir = resolveDropDirectory(parent);
    if (targetDir.isEmpty() || !QFileInfo(targetDir).isDir()) {
        return false;
    }
    for (const QUrl &u : data->urls()) {
        if (!u.isLocalFile()) {
            continue;
        }
        const QString src = FileOps::normalizeCleanPath(u.toLocalFile());
        if (src.isEmpty()) {
            continue;
        }
        // Prevent dropping a directory into itself or a descendant
        if (QFileInfo(src).isDir() && FileOps::isPathInsideOrEqual(targetDir, src)) {
            return false;
        }
        // Allow at least one valid local item
        return true;
    }
    return false;
}

bool ExplorerFileModel::dropMimeData(const QMimeData *data,
                                     Qt::DropAction action,
                                     int /*row*/,
                                     int /*column*/,
                                     const QModelIndex &parent)
{
    if (!data || !data->hasUrls()) {
        return false;
    }
    const QString targetDir = resolveDropDirectory(parent);
    if (targetDir.isEmpty()) {
        return false;
    }
    QStringList sources;
    for (const QUrl &u : data->urls()) {
        if (u.isLocalFile()) {
            const QString src = FileOps::normalizeCleanPath(u.toLocalFile());
            if (!src.isEmpty() && !sources.contains(src)) {
                sources.append(src);
            }
        }
    }
    if (sources.isEmpty()) {
        return false;
    }
    Q_EMIT filesDropped(sources, targetDir, action);
    return true;
}

QVariant ExplorerFileModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.column() != 0) {
        return QFileSystemModel::data(index, role);
    }

    const QString path = FileOps::normalizeCleanPath(filePath(index));
    const bool cut = !m_cutPaths.isEmpty() && m_cutPaths.contains(path);

    if (role == IsCutRole) {
        return cut;
    }

    if (role == IsOpenDocumentRole) {
        return !m_openPaths.isEmpty() && m_openPaths.contains(path);
    }

    if (role == IsActiveDocumentRole) {
        return !m_activePath.isEmpty() && m_activePath == path;
    }

    if (role == GitBadgeRole) {
        if (m_gitTracker) {
            return GitStatusTracker::badgeForStatus(m_gitTracker->statusForPath(path));
        }
        return QString();
    }

    if (role == GitColorRole) {
        if (m_gitTracker) {
            const auto st = m_gitTracker->statusForPath(path);
            if (st != GitStatusTracker::Status::None) {
                return GitStatusTracker::colorForStatus(st, m_darkTheme);
            }
        }
        return QVariant();
    }

    if (role == Qt::ForegroundRole) {
        QColor color;
        if (m_gitTracker) {
            const auto st = m_gitTracker->statusForPath(path);
            if (st != GitStatusTracker::Status::None) {
                color = GitStatusTracker::colorForStatus(st, m_darkTheme);
            }
        }
        if (cut) {
            if (!color.isValid()) {
                color = m_darkTheme ? QColor(180, 180, 190) : QColor(90, 90, 100);
            }
            color.setAlpha(115);
            return color;
        }
        if (color.isValid()) {
            return color;
        }
    }

    return QFileSystemModel::data(index, role);
}

// ============================================================================
// ExplorerFilterProxy
// ============================================================================

ExplorerFilterProxy::ExplorerFilterProxy(QObject *parent)
    : QSortFilterProxyModel(parent)
{
    setDynamicSortFilter(true);
    setRecursiveFilteringEnabled(true);
    setSortCaseSensitivity(Qt::CaseInsensitive);
}

void ExplorerFilterProxy::setExplorerRoot(const QString &rootPath)
{
    beginFilterChange();
    m_explorerRoot = FileOps::normalizeCleanPath(rootPath);
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
}

void ExplorerFilterProxy::setFilterText(const QString &text)
{
    const QString trimmed = text.trimmed();
    if (trimmed == m_filterText) {
        return;
    }
    beginFilterChange();
    m_filterText = trimmed;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
}

bool ExplorerFilterProxy::filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const
{
    const auto *fsModel = qobject_cast<const QFileSystemModel *>(sourceModel());
    if (!fsModel) {
        return true;
    }
    const QModelIndex idx = fsModel->index(sourceRow, 0, sourceParent);
    if (!idx.isValid()) {
        return false;
    }

    const QString path = FileOps::normalizeCleanPath(fsModel->filePath(idx));
    // Never filter out the explorer root or any of its filesystem ancestors, otherwise the tree root disappears.
    if (!m_explorerRoot.isEmpty() && FileOps::isPathInsideOrEqual(m_explorerRoot, path)) {
        return true;
    }

    const QString name = fsModel->fileName(idx);
    // Always hide Kate / editor temporary swap files (e.g. .file.py.kate-swp)
    if (name.endsWith(QLatin1String(".kate-swp"))
        || (name.startsWith(QLatin1Char('.')) && (name.endsWith(QLatin1String(".swp")) || name.endsWith(QLatin1String(".swo"))))) {
        return false;
    }

    if (m_filterText.isEmpty()) {
        return true;
    }

    return name.contains(m_filterText, Qt::CaseInsensitive);
}

bool ExplorerFilterProxy::lessThan(const QModelIndex &left, const QModelIndex &right) const
{
    const auto *fsModel = qobject_cast<const QFileSystemModel *>(sourceModel());
    if (fsModel) {
        const bool leftDir = fsModel->isDir(left);
        const bool rightDir = fsModel->isDir(right);
        if (leftDir != rightDir) {
            return leftDir; // Folders always first (VS Code order)
        }
        return QString::localeAwareCompare(fsModel->fileName(left).toLower(), fsModel->fileName(right).toLower()) < 0;
    }
    return QSortFilterProxyModel::lessThan(left, right);
}

// ============================================================================
// ExplorerItemDelegate
// ============================================================================

ExplorerItemDelegate::ExplorerItemDelegate(QObject *parent)
    : QStyledItemDelegate(parent)
{
}

void ExplorerItemDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    QStyleOptionViewItem opt = option;
    initStyleOption(&opt, index);

    const QString badge = index.data(ExplorerFileModel::GitBadgeRole).toString();
    const bool isCut = index.data(ExplorerFileModel::IsCutRole).toBool();
    const bool isOpen = index.data(ExplorerFileModel::IsOpenDocumentRole).toBool();
    const bool isActive = index.data(ExplorerFileModel::IsActiveDocumentRole).toBool();
    const bool isSelected = (opt.state & QStyle::State_Selected);
    const bool isDark = opt.palette.color(QPalette::Base).lightness() < 128;

    if (isActive) {
        opt.font.setBold(true);
    }

    if (isOpen || isActive) {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        const QRect pillRect = opt.rect.adjusted(2, 1, -2, -1);
        if (!isSelected) {
            const QColor fill = isActive
                ? (isDark ? QColor(61, 174, 233, 62) : QColor(9, 105, 218, 40))
                : (isDark ? QColor(61, 174, 233, 30) : QColor(9, 105, 218, 18));
            painter->setPen(Qt::NoPen);
            painter->setBrush(fill);
            painter->drawRoundedRect(pillRect, 4, 4);
        }
        // Subtle vertical accent bar on the left edge so open/active files always stand out clearly
        const QColor barColor = isActive
            ? (isDark ? QColor(QStringLiteral("#4fc1ff")) : QColor(QStringLiteral("#0969da")))
            : (isDark ? QColor(61, 174, 233, 145) : QColor(9, 105, 218, 115));
        const int barWidth = isActive ? 3 : 2;
        painter->setPen(Qt::NoPen);
        painter->setBrush(barColor);
        painter->drawRoundedRect(QRect(pillRect.left(), pillRect.top() + 2, barWidth, qMax(4, pillRect.height() - 4)), 1.5, 1.5);
        painter->restore();
    }

    if (isCut) {
        painter->save();
        painter->setOpacity(0.5);
    }

    // Reserve space on the right if there is a Git badge so filename elision doesn't collide with it
    if (!badge.isEmpty()) {
        QStyleOptionViewItem textOpt = opt;
        textOpt.rect.adjust(0, 0, -22, 0);
        QStyledItemDelegate::paint(painter, textOpt, index);

        painter->save();
        QFont badgeFont = opt.font;
        badgeFont.setBold(true);
        badgeFont.setPointSizeF(qMax(8.0, badgeFont.pointSizeF() - 1.0));
        painter->setFont(badgeFont);

        QColor badgeColor = index.data(ExplorerFileModel::GitColorRole).value<QColor>();
        if (!badgeColor.isValid()) {
            badgeColor = opt.palette.color(QPalette::Text);
        }
        if (opt.state & QStyle::State_Selected) {
            badgeColor = opt.palette.color(QPalette::HighlightedText);
        }
        painter->setPen(badgeColor);
        const QRect badgeRect(opt.rect.right() - 20, opt.rect.top(), 18, opt.rect.height());
        painter->drawText(badgeRect, Qt::AlignCenter, badge);
        painter->restore();
    } else {
        QStyledItemDelegate::paint(painter, opt, index);
    }

    if (isCut) {
        painter->restore();
    }
}

// ============================================================================
// ExplorerTreeView — illuminates tree branch lines for open & active files
// ============================================================================

ExplorerTreeView::ExplorerTreeView(QWidget *parent)
    : QTreeView(parent)
{
}

void ExplorerTreeView::setExplorerModels(ExplorerFileModel *fsModel, ExplorerFilterProxy *proxy)
{
    m_fsModel = fsModel;
    m_proxy = proxy;
}

QString ExplorerTreeView::pathForProxyIndex(const QModelIndex &proxyIndex) const
{
    if (!proxyIndex.isValid() || !m_fsModel || !m_proxy) {
        return QString();
    }
    const QModelIndex src = m_proxy->mapToSource(proxyIndex);
    return src.isValid() ? FileOps::normalizeCleanPath(m_fsModel->filePath(src)) : QString();
}

bool ExplorerTreeView::subtreeHasOpen(const QModelIndex &proxyIndex, bool activeOnly) const
{
    const QString p = pathForProxyIndex(proxyIndex);
    if (p.isEmpty() || !m_fsModel) {
        return false;
    }
    if (activeOnly) {
        return m_fsModel->isActiveDocument(p) || m_fsModel->hasActiveDescendant(p);
    }
    return m_fsModel->isOpenDocument(p) || m_fsModel->hasOpenDescendant(p);
}

void ExplorerTreeView::drawBranches(QPainter *painter, const QRect &rect, const QModelIndex &index) const
{
    QTreeView::drawBranches(painter, rect, index);

    if (!m_fsModel || !m_proxy || !index.isValid() || rect.width() <= 0) {
        return;
    }

    const QModelIndex root = rootIndex();
    // Build chain from outermost child under root down to index
    QList<QModelIndex> chain;
    QModelIndex cur = index;
    while (cur.isValid() && cur != root) {
        chain.prepend(cur);
        cur = cur.parent();
    }
    const int depth = chain.size();
    if (depth < 2) {
        return;
    }

    const int indent = qMax(1, indentation());
    const bool isDark = palette().color(QPalette::Base).lightness() < 128;
    const QColor activeLineColor = isDark ? QColor(QStringLiteral("#4fc1ff")) : QColor(QStringLiteral("#0969da"));
    const QColor openLineColor = isDark ? QColor(79, 193, 255, 135) : QColor(9, 105, 218, 120);

    const QString rowPath = pathForProxyIndex(index);
    const bool rowIsActive = m_fsModel->isActiveDocument(rowPath);
    const bool rowIsOpen = m_fsModel->isOpenDocument(rowPath);
    const bool rowActiveBranch = rowIsActive || m_fsModel->hasActiveDescendant(rowPath);
    const bool rowOpenBranch = rowIsOpen || m_fsModel->hasOpenDescendant(rowPath);

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, false);

    // Column col (0 .. depth - 2) is the vertical branch line descending from chain[col]
    for (int col = 0; col < depth - 1; ++col) {
        const QModelIndex anc = chain.at(col);
        const QString ancPath = pathForProxyIndex(anc);
        const bool ancHasActive = m_fsModel->hasActiveDescendant(ancPath);
        const bool ancHasOpen = m_fsModel->hasOpenDescendant(ancPath);
        if (!ancHasOpen && !ancHasActive) {
            continue;
        }

        // Check whether any sibling of chain[col + 1] below this row also leads to an open/active file
        const QModelIndex childAtLevel = chain.at(col + 1);
        const int siblings = m_proxy->rowCount(anc);
        bool activeBelow = false;
        bool openBelow = false;
        for (int r = childAtLevel.row() + 1; r < siblings; ++r) {
            const QModelIndex sib = m_proxy->index(r, 0, anc);
            if (!openBelow && subtreeHasOpen(sib, false)) {
                openBelow = true;
            }
            if (!activeBelow && subtreeHasOpen(sib, true)) {
                activeBelow = true;
            }
            if (openBelow && activeBelow) {
                break;
            }
        }

        const bool isDirectParentCol = (col == depth - 2);
        // For non-direct ancestor columns (col < depth - 2), that ancestor ALREADY connected
        // into chain[col + 1] on chain[col + 1]'s own row — only continue its vertical trunk
        // downward here if a LATER sibling of chain[col + 1] also contains an open/active file!
        const bool drawOpen = isDirectParentCol ? (rowOpenBranch || openBelow) : openBelow;
        const bool drawActive = isDirectParentCol ? (rowActiveBranch || activeBelow) : activeBelow;

        if (!drawOpen && !drawActive) {
            continue;
        }

        // Align directly on top of Qt/Breeze's branch line column:
        // direct parent column (col == depth - 2) sits in the rightmost slot (colsFromRight = 0).
        const int colsFromRight = (depth - 2) - col;
        const int cx = rect.right() - colsFromRight * indent - indent / 2;
        if (cx < rect.left() || cx > rect.right()) {
            continue;
        }
        const int cy = rect.center().y();
        const int yBottom = rect.bottom() + 1; // +1 eliminates 1px gaps between consecutive rows

        // Only paint vertical trunk without overwriting folder chevrons:
        // on a folder row with children (isDirectParentCol && hasChildren), stop above the chevron.
        const bool rowHasChevron = isDirectParentCol && m_proxy->hasChildren(index);

        auto paintLine = [&](const QColor &color, qreal width, bool continuesDown, bool drawLeafTick) {
            QPen pen(color, width);
            pen.setCapStyle(Qt::FlatCap);
            painter->setPen(pen);
            if (rowHasChevron) {
                // Connect neatly to top of chevron (and continue below chevron if siblings follow)
                const int chevronHalf = 5;
                if (cy - chevronHalf > rect.top()) {
                    painter->drawLine(cx, rect.top(), cx, cy - chevronHalf);
                }
                if (continuesDown && cy + chevronHalf < yBottom) {
                    painter->drawLine(cx, cy + chevronHalf, cx, yBottom);
                }
            } else {
                const int yEnd = continuesDown ? yBottom : cy;
                painter->drawLine(cx, rect.top(), cx, yEnd);
                if (drawLeafTick) {
                    painter->drawLine(cx, cy, rect.right(), cy);
                }
            }
        };

        if (drawOpen) {
            paintLine(openLineColor, 1.5, openBelow, isDirectParentCol && rowIsOpen);
        }
        if (drawActive) {
            paintLine(activeLineColor, 1.75, activeBelow, isDirectParentCol && rowIsActive);
        }
    }

    painter->restore();
}
