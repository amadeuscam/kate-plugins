#pragma once

#include "explorersettings.h"

#include <QElapsedTimer>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QWidget>

class ExplorerFileModel;
class ExplorerFilterProxy;
class ExplorerItemDelegate;
class ExplorerTreeView;
class GitStatusTracker;

class QAction;
class QLabel;
class QLineEdit;
class QToolButton;

namespace KTextEditor
{
class MainWindow;
class View;
}

class ExplorerWidget : public QWidget
{
    Q_OBJECT

public:
    explicit ExplorerWidget(KTextEditor::MainWindow *mainWindow, QWidget *parent = nullptr);
    ~ExplorerWidget() override;

    void setRootPath(const QString &path, bool userPinned = false);
    QString rootPath() const { return m_rootPath; }

    void focusTree();
    void revealActiveDocument();
    void openFolderDialog();
    void syncRootWithActiveDocument(bool force = false);
    void applyStyleSettings(const ExplorerStyleSettings &settings);

Q_SIGNALS:
    void configureRequested();
    void rootPathChanged(const QString &path);

private Q_SLOTS:
    void onItemClicked(const QModelIndex &proxyIndex);
    void onItemActivated(const QModelIndex &proxyIndex);
    void onContextMenuRequested(const QPoint &pos);
    void onFilesDropped(const QStringList &sources, const QString &targetDir, Qt::DropAction action);
    void onClipboardChanged();
    void onKateProjectChanged();

    void actionNewFile();
    void actionNewFolder();
    void actionCut();
    void actionCopy();
    void actionPaste();
    void actionDuplicate();
    void actionRename();
    void actionMoveToTrash();
    void actionDeletePermanently();
    void actionCopyPath();
    void actionCopyRelativePath();
    void actionRevealInFileManager();
    void actionOpenInTerminal();
    void openTerminalInDirectory(const QString &dir);
    void actionRefresh();
    void actionCollapseAll();
    void actionGoUp();
    void actionToggleHidden(bool checked);

private:
    QStringList selectedPaths() const;
    QString primarySelectedPath() const;
    QString targetDirectoryForCreation() const;
    void selectAndRevealPath(const QString &path);
    void updateOpenDocumentsAfterMove(const QString &oldPath, const QString &newPath);
    void showStatusWarning(const QString &message);
    void applyThemeToModel();
    void connectToKateProjectPlugin();
    void syncOpenDocuments(const QString &excludePath = QString());
    QString activeKateProjectBaseDir() const;
    static QString detectProjectRoot(const QString &filePath);

    QPointer<KTextEditor::MainWindow> m_mainWindow;
    QPointer<QObject> m_kateProjectView;
    ExplorerFileModel *m_fsModel = nullptr;
    ExplorerFilterProxy *m_proxy = nullptr;
    GitStatusTracker *m_gitTracker = nullptr;

    QToolButton *m_rootBtn = nullptr;
    QToolButton *m_hiddenBtn = nullptr;
    QLineEdit *m_filterEdit = nullptr;
    ExplorerItemDelegate *m_delegate = nullptr;
    ExplorerTreeView *m_tree = nullptr;
    QWidget *m_emptyState = nullptr;
    QLabel *m_statusLabel = nullptr;

    QString m_rootPath;
    bool m_rootUserPinned = false;
    bool m_rootIsFallback = true;
    bool m_showHidden = true;
    bool m_singleClickOpen = true;
    QString m_lastOpenedPath;
    QElapsedTimer m_lastOpenTimer;
};
