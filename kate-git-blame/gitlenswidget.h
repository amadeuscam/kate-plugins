#pragma once

#include "gitengine.h"
#include "gitgraph.h"

#include <KSyntaxHighlighting/Theme>
#include <QColor>
#include <QFileSystemWatcher>
#include <QList>
#include <QThreadPool>
#include <QTimer>
#include <QWidget>
#include <functional>

class AiCommitGenerator;
class GitDiffWidget;
class GitFileRowDelegate;
class GitHistoryDelegate;
class QCheckBox;
class QFrame;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QTabWidget;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

class GitLensWidget : public QWidget {
    Q_OBJECT
public:
    explicit GitLensWidget(QWidget *parent = nullptr);
    ~GitLensWidget() override;

    void setActiveDocument(const QString &absFilePath, int zeroBasedLine = 0);
    void setRepositoryRoot(const QString &repoRoot, bool userPinned = false);
    void setActiveCursorLine(int zeroBasedLine);
    void setBlameGutterChecked(bool checked);
    void refreshAll();
    void applyTheme(const KSyntaxHighlighting::Theme &theme);

    // Programmatic focus helpers (called from BlameCard & actions)
    void inspectCommit(const QString &hash, const QString &focusedRelPath = {}, bool openInMainTab = true);
    void openCommitDiffInTab(const QString &hash, const QString &focusedRelPath = {});
    void compareCommitWithWorking(const QString &hash, const QString &relPath);
    void showFileHistoryTab(bool lineHistoryMode = false);

    // Exposed for tests
    QString repoRoot() const { return m_repoRoot; }
    bool isUserPinned() const { return m_userPinned; }
    int commitCount() const { return m_commits.size(); }
    int statusCount() const { return m_statusEntries.size(); }

Q_SIGNALS:
    void detectRepoRequested();
    void toggleBlameGutterRequested();
    void openFileRequested(const QString &absPath);
    void openDiffTabRequested(const QString &title, const QString &subtitle, const QString &diffText, const QString &commitHash);
    void openRevisionContentRequested(const QString &suggestedName, const QString &content);
    void repoMutated();

protected:
    void showEvent(QShowEvent *event) override;
    void changeEvent(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void setupUi();
    void applyStylesheet();
    void watchGitDir(const QString &repoRoot);

    void refreshStatus();
    void refreshCommits();
    void refreshFileHistory();
    void refreshRefs();

    void populateCommitsList();
    void populateCommitFilesTree();
    void populateFileHistoryList();
    void populateStatusTree();
    void populateRefsTree();
    void updateHeaderBadges();
    void updateChangesToolbarState();

    void onCommitSelected(int row);
    void onCommitFileSelected(QTreeWidgetItem *item);
    void onHistoryCommitSelected(int row);
    void openStatusDiffInTab(const QString &relPath, bool staged);
    void showStatusContextMenu(const QPoint &pos);
    void showRefsContextMenu(const QPoint &pos);
    void showCommitContextMenu(const QPoint &pos);
    void showHistoryContextMenu(const QPoint &pos);

    void openRepoDialog();
    void doCommit();
    void doGenerateCommitMessage();
    void updateAiCommitButtonUi();
    void doStageAll();
    void doStageSelected();
    void doUnstageSelected();
    void doDiscardSelected();
    void doStashPush();
    void doRemoteOp(const QString &op);
    void runGitMutation(std::function<bool(const QString &root, QString *err)> op,
                        const QString &successToast,
                        bool refreshAllTabs,
                        std::function<void()> onSuccess = {});
    void openFileAtRevision(const QString &hash, const QString &relPath);
    void showToast(const QString &msg, bool isError = false);

    QString m_repoRoot;
    bool m_userPinned = false;
    QString m_activeAbsFile;
    QString m_activeRelFile;
    int m_activeLine = 0;

    GitRepoSummary m_summary;
    QList<GitStatusEntry> m_statusEntries;
    QList<GitCommit> m_commits;
    QList<GitGraphRow> m_graphRows;
    QList<GitCommit> m_fileHistory;
    QList<GitBranchInfo> m_branches;
    QList<GitTagInfo> m_tags;
    QList<GitStashInfo> m_stashes;
    GitCommitDetails m_currentCommitDetails;

    quint64 m_repoGen = 0;
    quint64 m_commitGen = 0;
    quint64 m_historyGen = 0;
    quint64 m_detailGen = 0;
    quint64 m_aiGen = 0;
    bool m_commitsDirty = true;
    bool m_historyDirty = true;
    bool m_refsDirty = true;
    bool m_aiContextLoading = false;
    int m_aiAnimPhase = 0;
    AiCommitGenerator *m_aiGenerator = nullptr;
    QTimer m_aiAnimTimer;

    QThreadPool m_pool;
    QFileSystemWatcher m_gitWatcher;
    QTimer m_gitWatchDebounce;
    QTimer m_filterDebounce;
    QTimer m_lineHistoryDebounce;
    QTimer m_toastTimer;
    QTimer m_statusClickTimer;
    QString m_pendingStatusDiffRel;
    bool m_pendingStatusDiffStaged = false;
    QTimer m_commitFileClickTimer;
    QString m_pendingCommitFileRel;

    // Header
    QWidget *m_headerBar = nullptr;
    QToolButton *m_repoBranchBtn = nullptr;
    QLabel *m_aheadBehindPill = nullptr;
    QLabel *m_dirtyPill = nullptr;
    QToolButton *m_fetchBtn = nullptr;
    QToolButton *m_pullBtn = nullptr;
    QToolButton *m_pushBtn = nullptr;
    QToolButton *m_blameGutterBtn = nullptr;
    QToolButton *m_refreshBtn = nullptr;
    QLabel *m_toastLbl = nullptr;

    QTabWidget *m_tabs = nullptr;

    // Tab 1: Commits (Graph)
    QLineEdit *m_commitFilter = nullptr;
    QCheckBox *m_allBranchesChk = nullptr;
    QLabel *m_commitsEmptyLbl = nullptr;
    QListWidget *m_commitsList = nullptr;
    QLabel *m_commitFilesCountLbl = nullptr;
    QLineEdit *m_commitFilesFilterEdit = nullptr;
    QToolButton *m_commitFilesFullDiffBtn = nullptr;
    QToolButton *m_commitFilesCollapseBtn = nullptr;
    QToolButton *m_commitFilesTreeModeBtn = nullptr;
    bool m_commitFilesTreeMode = true;
    bool m_commitFilesAllExpanded = true;
    QTreeWidget *m_commitFilesTree = nullptr;

    // Tab 0: Changes (Working Tree)
    QFrame *m_commitInputFrame = nullptr;
    QLineEdit *m_commitMsgEdit = nullptr;
    QToolButton *m_aiCommitBtn = nullptr;
    QPushButton *m_commitBtn = nullptr;
    QLineEdit *m_statusFilterEdit = nullptr;
    QToolButton *m_collapseBtn = nullptr;
    QToolButton *m_treeModeBtn = nullptr;
    bool m_allExpanded = true;
    QToolButton *m_stageSelBtn = nullptr;
    QToolButton *m_unstageSelBtn = nullptr;
    QToolButton *m_discardSelBtn = nullptr;
    QToolButton *m_stageAllBtn = nullptr;
    QToolButton *m_stashPushBtn = nullptr;
    QLabel *m_statusEmptyLbl = nullptr;
    QTreeWidget *m_statusTree = nullptr;
    bool m_treeViewMode = true;

    GitFileRowDelegate *m_statusDelegate = nullptr;
    GitFileRowDelegate *m_commitFilesDelegate = nullptr;
    GitHistoryDelegate *m_historyDelegate = nullptr;

    // Tab 3: File & Line History
    QLabel *m_historyFileLbl = nullptr;
    QToolButton *m_fileModeBtn = nullptr;
    QToolButton *m_lineModeBtn = nullptr;
    QLabel *m_historyEmptyLbl = nullptr;
    QListWidget *m_historyList = nullptr;
    GitDiffWidget *m_historyDiff = nullptr;

    // Tab 4: Refs (Branches / Tags / Stashes)
    QTreeWidget *m_refsTree = nullptr;

    // Theme colors (derived from Kate's native QPalette)
    bool m_applyingStyle = false;
    QColor m_bgCol = QColor(QStringLiteral("#1b1e20"));
    QColor m_panelCol = QColor(QStringLiteral("#232629"));
    QColor m_buttonCol = QColor(QStringLiteral("#31363b"));
    QColor m_borderCol = QColor(QStringLiteral("#3b4045"));
    QColor m_fgCol = QColor(QStringLiteral("#eff0f1"));
    QColor m_accentCol = QColor(QStringLiteral("#3daee9"));
    bool m_isDark = true;
};
