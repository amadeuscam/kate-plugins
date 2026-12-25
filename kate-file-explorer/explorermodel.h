#pragma once

#include "explorersettings.h"
#include "gitstatus.h"

#include <QFileSystemModel>
#include <QPointer>
#include <QSet>
#include <QSortFilterProxyModel>
#include <QStyledItemDelegate>
#include <QTreeView>

class ExplorerFileModel : public QFileSystemModel
{
    Q_OBJECT

public:
    enum CustomRoles {
        GitBadgeRole = Qt::UserRole + 101,
        GitColorRole = Qt::UserRole + 102,
        IsCutRole = Qt::UserRole + 103,
        IsOpenDocumentRole = Qt::UserRole + 104,
        IsActiveDocumentRole = Qt::UserRole + 105,
    };

    explicit ExplorerFileModel(QObject *parent = nullptr);

    void setExplorerRoot(const QString &rootPath);
    QString explorerRoot() const { return m_explorerRoot; }

    void setGitTracker(GitStatusTracker *tracker);
    void setCutPaths(const QStringList &paths);
    void clearCutPaths();
    bool isCutPath(const QString &path) const;

    void setOpenDocuments(const QSet<QString> &openPaths, const QString &activePath);
    bool isOpenDocument(const QString &path) const;
    bool isActiveDocument(const QString &path) const;
    bool hasOpenDescendant(const QString &dirPath) const;
    bool hasActiveDescendant(const QString &dirPath) const;

    void setDarkTheme(bool dark);

    Qt::ItemFlags flags(const QModelIndex &index) const override;
    Qt::DropActions supportedDropActions() const override;
    Qt::DropActions supportedDragActions() const override;
    QStringList mimeTypes() const override;
    QMimeData *mimeData(const QModelIndexList &indexes) const override;
    bool canDropMimeData(const QMimeData *data, Qt::DropAction action, int row, int column, const QModelIndex &parent) const override;
    bool dropMimeData(const QMimeData *data, Qt::DropAction action, int row, int column, const QModelIndex &parent) override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;

Q_SIGNALS:
    void filesDropped(const QStringList &sourcePaths, const QString &targetDir, Qt::DropAction action);

private:
    QString resolveDropDirectory(const QModelIndex &parent) const;
    void notifyVisualRefresh();

    QString m_explorerRoot;
    QPointer<GitStatusTracker> m_gitTracker;
    QSet<QString> m_cutPaths;
    QSet<QString> m_openPaths;
    QSet<QString> m_openAncestorDirs;
    QSet<QString> m_activeAncestorDirs;
    QString m_activePath;
    bool m_darkTheme = true;
};

class ExplorerFilterProxy : public QSortFilterProxyModel
{
    Q_OBJECT

public:
    explicit ExplorerFilterProxy(QObject *parent = nullptr);

    void setExplorerRoot(const QString &rootPath);
    void setFilterText(const QString &text);
    QString filterText() const { return m_filterText; }

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;
    bool lessThan(const QModelIndex &left, const QModelIndex &right) const override;

private:
    QString m_explorerRoot;
    QString m_filterText;
};

class ExplorerItemDelegate : public QStyledItemDelegate
{
    Q_OBJECT

public:
    explicit ExplorerItemDelegate(QObject *parent = nullptr);

    void setStyleSettings(const ExplorerStyleSettings &settings);
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;

private:
    ExplorerStyleSettings m_style;
};

class ExplorerTreeView : public QTreeView
{
    Q_OBJECT

public:
    explicit ExplorerTreeView(QWidget *parent = nullptr);

    void setExplorerModels(ExplorerFileModel *fsModel, ExplorerFilterProxy *proxy);
    void setStyleSettings(const ExplorerStyleSettings &settings);

protected:
    void drawBranches(QPainter *painter, const QRect &rect, const QModelIndex &index) const override;

private:
    QString pathForProxyIndex(const QModelIndex &proxyIndex) const;
    bool subtreeHasOpen(const QModelIndex &proxyIndex, bool activeOnly) const;

    QPointer<ExplorerFileModel> m_fsModel;
    QPointer<ExplorerFilterProxy> m_proxy;
    ExplorerStyleSettings m_style;
};
