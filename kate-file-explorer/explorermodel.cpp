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
        Q_EMIT dataChanged(topLeft, bottomRight, {Qt::ForegroundRole, GitBadgeRole, GitColorRole, IsCutRole});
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
