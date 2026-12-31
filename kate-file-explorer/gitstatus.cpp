#include "gitstatus.h"

#include "fileops.h"

#include <QDir>
#include <QFileInfo>

namespace
{
int statusPriority(GitStatusTracker::Status s)
{
    switch (s) {
    case GitStatusTracker::Status::Conflict:
        return 7;
    case GitStatusTracker::Status::Modified:
        return 6;
    case GitStatusTracker::Status::Deleted:
        return 5;
    case GitStatusTracker::Status::Renamed:
        return 4;
    case GitStatusTracker::Status::Added:
        return 3;
    case GitStatusTracker::Status::Untracked:
        return 2;
    case GitStatusTracker::Status::DirModified:
        return 2;
    case GitStatusTracker::Status::DirUntracked:
        return 1;
    case GitStatusTracker::Status::None:
        return 0;
    }
    return 0;
}

void propagateToParentDirs(QHash<QString, GitStatusTracker::Status> &map,
                           const QString &filePath,
                           const QString &gitRoot,
                           GitStatusTracker::Status fileStatus)
{
    const GitStatusTracker::Status dirStatus = (fileStatus == GitStatusTracker::Status::Untracked)
        ? GitStatusTracker::Status::DirUntracked
        : GitStatusTracker::Status::DirModified;

    const QString cleanRoot = FileOps::normalizeCleanPath(gitRoot);
    QDir dir = QFileInfo(filePath).absoluteDir();
    for (int depth = 0; depth < 32; ++depth) {
        const QString dirPath = FileOps::normalizeCleanPath(dir.absolutePath());
        if (dirPath.isEmpty()) {
            break;
        }
        const auto existing = map.value(dirPath, GitStatusTracker::Status::None);
        if (statusPriority(dirStatus) > statusPriority(existing)) {
            map.insert(dirPath, dirStatus);
        }
        if (dirPath == cleanRoot || !dir.cdUp()) {
            break;
        }
    }
}
} // namespace

GitStatusTracker::GitStatusTracker(QObject *parent)
    : QObject(parent)
{
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(300);
    connect(&m_debounce, &QTimer::timeout, this, &GitStatusTracker::refreshNow);
}

GitStatusTracker::~GitStatusTracker()
{
    m_debounce.stop();
    if (m_rootProc && m_rootProc->state() != QProcess::NotRunning) {
        m_rootProc->kill();
        m_rootProc->waitForFinished(500);
    }
    if (m_statusProc && m_statusProc->state() != QProcess::NotRunning) {
        m_statusProc->kill();
        m_statusProc->waitForFinished(500);
    }
}

void GitStatusTracker::setRootPath(const QString &rootPath)
{
    const QString clean = FileOps::normalizeCleanPath(rootPath);
    if (clean == m_rootPath) {
        return;
    }
    m_rootPath = clean;
    m_gitTopLevel.clear();
    m_statuses.clear();
    Q_EMIT statusUpdated();
    if (!m_rootPath.isEmpty()) {
        resolveGitRootAndRun();
    }
}

void GitStatusTracker::scheduleRefresh()
{
    if (!m_rootPath.isEmpty()) {
        m_debounce.start();
    }
}

void GitStatusTracker::refreshNow()
{
    if (m_rootPath.isEmpty()) {
        return;
    }
    if (m_gitTopLevel.isEmpty()) {
        resolveGitRootAndRun();
    } else {
        runGitStatus();
    }
}

void GitStatusTracker::resolveGitRootAndRun()
{
    if (m_rootProc) {
        QProcess *old = m_rootProc;
        m_rootProc = nullptr;
        old->disconnect(this);
        if (old->state() != QProcess::NotRunning) {
            connect(old, &QProcess::finished, old, &QObject::deleteLater);
            old->kill();
        } else {
            old->deleteLater();
        }
    }
    m_rootProc = new QProcess(this);
    const QString targetRoot = m_rootPath;
    connect(m_rootProc, &QProcess::finished, this, [this, proc = m_rootProc, targetRoot](int exitCode, QProcess::ExitStatus exitStatus) {
        const QByteArray out = proc ? proc->readAllStandardOutput() : QByteArray();
        if (proc == m_rootProc) {
            m_rootProc = nullptr;
        }
        if (proc) {
            proc->deleteLater();
        }
        if (targetRoot != m_rootPath) {
            return;
        }
        if (exitStatus == QProcess::NormalExit && exitCode == 0) {
            m_gitTopLevel = FileOps::normalizeCleanPath(QString::fromUtf8(out).trimmed());
            if (!m_gitTopLevel.isEmpty()) {
                runGitStatus();
                return;
            }
        }
        m_gitTopLevel.clear();
        if (!m_statuses.isEmpty()) {
            m_statuses.clear();
            Q_EMIT statusUpdated();
        }
    });
    m_rootProc->start(QStringLiteral("git"), {QStringLiteral("-C"), m_rootPath, QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel")});
}

void GitStatusTracker::runGitStatus()
{
    if (m_gitTopLevel.isEmpty()) {
        return;
    }
    if (m_statusProc) {
        QProcess *old = m_statusProc;
        m_statusProc = nullptr;
        old->disconnect(this);
        if (old->state() != QProcess::NotRunning) {
            connect(old, &QProcess::finished, old, &QObject::deleteLater);
            old->kill();
        } else {
            old->deleteLater();
        }
    }
    m_statusProc = new QProcess(this);
    const QString top = m_gitTopLevel;
    connect(m_statusProc, &QProcess::finished, this, [this, proc = m_statusProc, top](int exitCode, QProcess::ExitStatus exitStatus) {
        const QByteArray out = proc ? proc->readAllStandardOutput() : QByteArray();
        if (proc == m_statusProc) {
            m_statusProc = nullptr;
        }
        if (proc) {
            proc->deleteLater();
        }
        if (top != m_gitTopLevel) {
            return;
        }
        if (exitStatus == QProcess::NormalExit && exitCode == 0) {
            auto parsed = parsePorcelainZ(out, top);
            if (parsed != m_statuses) {
                m_statuses = std::move(parsed);
                Q_EMIT statusUpdated();
            }
        }
    });
    m_statusProc->start(QStringLiteral("git"),
                        {QStringLiteral("-C"),
                         m_gitTopLevel,
                         QStringLiteral("status"),
                         QStringLiteral("--porcelain=v1"),
                         QStringLiteral("-z"),
                         QStringLiteral("--untracked-files=all")});
}

GitStatusTracker::Status GitStatusTracker::statusForPath(const QString &path) const
{
    if (m_statuses.isEmpty() || path.isEmpty()) {
        return Status::None;
    }
    return m_statuses.value(FileOps::normalizeCleanPath(path), Status::None);
}

QString GitStatusTracker::badgeForStatus(Status status)
{
    switch (status) {
    case Status::Modified:
        return QStringLiteral("M");
    case Status::Added:
        return QStringLiteral("A");
    case Status::Untracked:
        return QStringLiteral("U");
    case Status::Deleted:
        return QStringLiteral("D");
    case Status::Renamed:
        return QStringLiteral("R");
    case Status::Conflict:
        return QStringLiteral("!");
    case Status::DirModified:
    case Status::DirUntracked:
        return QStringLiteral("•");
    case Status::None:
        return QString();
    }
    return QString();
}

QColor GitStatusTracker::colorForStatus(Status status, bool isDarkTheme)
{
    switch (status) {
    case Status::Modified:
    case Status::DirModified:
        return isDarkTheme ? QColor(QStringLiteral("#e2c08d")) : QColor(QStringLiteral("#9a6700"));
    case Status::Untracked:
    case Status::Added:
    case Status::Renamed:
    case Status::DirUntracked:
        return isDarkTheme ? QColor(QStringLiteral("#73c991")) : QColor(QStringLiteral("#1a7f37"));
    case Status::Deleted:
        return isDarkTheme ? QColor(QStringLiteral("#c74e39")) : QColor(QStringLiteral("#cf222e"));
    case Status::Conflict:
        return isDarkTheme ? QColor(QStringLiteral("#e4676b")) : QColor(QStringLiteral("#d1242f"));
    case Status::None:
        return QColor();
    }
    return QColor();
}

QHash<QString, GitStatusTracker::Status> GitStatusTracker::parsePorcelainZ(const QByteArray &output, const QString &gitRoot)
{
    QHash<QString, Status> result;
    if (output.isEmpty() || gitRoot.isEmpty()) {
        return result;
    }

    const QDir rootDir(gitRoot);
    const QList<QByteArray> tokens = output.split('\0');
    for (int i = 0; i < tokens.size(); ++i) {
        const QByteArray &tok = tokens.at(i);
        if (tok.size() < 4) {
            continue;
        }
        const char x = tok.at(0);
        const char y = tok.at(1);
        const QString relPath = QString::fromUtf8(tok.mid(3));

        // Renames/copies in -z format have a second NUL-terminated original path token immediately following
        if (x == 'R' || x == 'C' || y == 'R' || y == 'C') {
            ++i;
        }

        Status st = Status::None;
        if (x == '?' && y == '?') {
            st = Status::Untracked;
        } else if (x == 'U' || y == 'U' || (x == 'A' && y == 'A') || (x == 'D' && y == 'D')) {
            st = Status::Conflict;
        } else if (x == 'D' || y == 'D') {
            st = Status::Deleted;
        } else if (x == 'R' || y == 'R') {
            st = Status::Renamed;
        } else if (x == 'A') {
            st = Status::Added;
        } else if (x == 'M' || y == 'M') {
            st = Status::Modified;
        }

        if (st == Status::None) {
            continue;
        }

        const QString absPath = FileOps::normalizeCleanPath(rootDir.filePath(relPath));
        result.insert(absPath, st);
        propagateToParentDirs(result, absPath, gitRoot, st);
    }
    return result;
}
