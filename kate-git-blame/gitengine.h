#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

struct GitCommit {
    QString hash;
    QString shortHash;
    QStringList parents;
    QString author;
    QString email;
    qint64 timestamp = 0;
    QString dateTime;
    QString summary;
    QString body;
    QStringList refs; // e.g. "HEAD -> main", "origin/main", "tag: v1.0"
};

struct GitFileChange {
    QString status; // M, A, D, R, C, ?
    QString path;
    QString oldPath;
    int insertions = 0;
    int deletions = 0;
};

struct GitCommitDetails {
    bool valid = false;
    QString error;
    GitCommit commit;
    QList<GitFileChange> files;
    QString diffText;
    int totalInsertions = 0;
    int totalDeletions = 0;
};

struct GitStatusEntry {
    QChar indexStatus = QLatin1Char('.');
    QChar workTreeStatus = QLatin1Char('.');
    QString path;
    QString origPath;
    bool isStaged = false;
    bool isUnstaged = false;
    bool isUntracked = false;
};

struct GitRepoSummary {
    bool valid = false;
    bool unbornHead = false;
    QString repoRoot;
    QString repoName;
    QString branch;
    QString upstream;
    int ahead = 0;
    int behind = 0;
    int stagedCount = 0;
    int unstagedCount = 0;
    int untrackedCount = 0;
};

struct GitBranchInfo {
    QString name;
    bool isCurrent = false;
    bool isRemote = false;
    QString upstream;
    QString lastHash;
    QString lastSubject;
    qint64 lastTimestamp = 0;
};

struct GitTagInfo {
    QString name;
    QString hash;
    QString subject;
    qint64 timestamp = 0;
};

struct GitStashInfo {
    QString ref; // stash@{0}
    QString hash;
    QString message;
    qint64 timestamp = 0;
};

struct GitCommitContext {
    bool hasChanges = false;
    bool stagedOnly = false;
    QString branch;
    QString statusSummary;
    QString diffStat;
    QString diffText;
    QStringList recentCommits;
};

class GitEngine {
public:
    // Pure parsers (unit-tested directly)
    static QList<GitCommit> parseCommitLog(const QByteArray &output);
    static QList<GitFileChange> parseNameStatusAndNumStat(const QByteArray &nameStatus, const QByteArray &numStat);
    static GitRepoSummary parsePorcelainV2(const QByteArray &output, const QString &repoRoot, QList<GitStatusEntry> *entriesOut = nullptr);
    static QList<GitBranchInfo> parseBranches(const QByteArray &output);
    static QList<GitTagInfo> parseTags(const QByteArray &output);
    static QList<GitStashInfo> parseStashes(const QByteArray &output);

    // Repository queries (safe to run on worker threads)
    static QString findRepoRoot(const QString &fileOrDirPath);
    static QString relativePathInRepo(const QString &repoRoot, const QString &absFilePath);

    static GitRepoSummary loadStatus(const QString &repoRoot, QList<GitStatusEntry> *entriesOut = nullptr);
    static QList<GitCommit> loadCommits(const QString &repoRoot,
                                        int limit = 150,
                                        const QString &filterQuery = {},
                                        const QString &relFilePath = {},
                                        bool allBranches = true);
    static QList<GitCommit> loadLineHistory(const QString &repoRoot,
                                            const QString &relFilePath,
                                            int oneBasedLine,
                                            int limit = 50);
    static GitCommitDetails loadCommitDetails(const QString &repoRoot,
                                              const QString &hash,
                                              const QString &relFilePath = {});
    static QString loadCommitQuickStat(const QString &repoRoot, const QString &hash);
    static GitCommitContext loadCommitContext(const QString &repoRoot, int maxDiffChars = 12000);
    static QString loadWorkingDiff(const QString &repoRoot, const QString &relFilePath, bool staged);
    static QString loadCompareWithWorking(const QString &repoRoot, const QString &hash, const QString &relFilePath);
    static QString loadFileAtRevision(const QString &repoRoot, const QString &hash, const QString &relFilePath, QString *errorOut = nullptr);

    static void loadRefs(const QString &repoRoot,
                         QList<GitBranchInfo> *branchesOut,
                         QList<GitTagInfo> *tagsOut,
                         QList<GitStashInfo> *stashesOut);
    static QString loadStashDiff(const QString &repoRoot, const QString &stashRef);

    // Write operations
    static bool stageFile(const QString &repoRoot, const QString &relPath, QString *errorOut = nullptr);
    static bool unstageFile(const QString &repoRoot, const QString &relPath, QString *errorOut = nullptr);
    static bool stageAll(const QString &repoRoot, QString *errorOut = nullptr);
    static bool discardFile(const QString &repoRoot, const QString &relPath, bool isUntracked, QString *errorOut = nullptr);
    static bool commitStaged(const QString &repoRoot, const QString &message, QString *errorOut = nullptr);
    static bool checkoutBranch(const QString &repoRoot, const QString &branchName, QString *errorOut = nullptr);
    static bool createBranch(const QString &repoRoot, const QString &newBranchName, const QString &startPoint, QString *errorOut = nullptr);
    static bool stashAction(const QString &repoRoot, const QString &subcmd, const QString &stashRef, QString *errorOut = nullptr);
    static bool stashPush(const QString &repoRoot, const QString &message, QString *errorOut = nullptr);
    static bool runRemoteOp(const QString &repoRoot, const QString &op, QString *outputOut = nullptr, QString *errorOut = nullptr);
};
