#include "gitengine.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QProcess>
#include <QRegularExpression>

namespace {

bool runGit(const QString &workingDir,
            const QStringList &args,
            QByteArray *stdoutOut = nullptr,
            QString *errorOut = nullptr,
            bool readOnly = true,
            int timeoutMs = 15000)
{
    QProcess proc;
    proc.setWorkingDirectory(workingDir);
    QStringList fullArgs;
    fullArgs << QStringLiteral("-c") << QStringLiteral("core.quotepath=false");
    if (readOnly) {
        fullArgs << QStringLiteral("--no-optional-locks");
    }
    fullArgs << args;
    proc.start(QStringLiteral("git"), fullArgs);
    if (!proc.waitForStarted(4000)) {
        if (errorOut) {
            *errorOut = QStringLiteral("Failed to start git: %1").arg(proc.errorString());
        }
        return false;
    }
    if (!proc.waitForFinished(timeoutMs)) {
        proc.kill();
        proc.waitForFinished(1000);
        if (errorOut) {
            *errorOut = QStringLiteral("git command timed out");
        }
        return false;
    }
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        if (errorOut) {
            QString err = QString::fromUtf8(proc.readAllStandardError()).trimmed();
            if (err.isEmpty()) {
                const QString outText = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
                if (!outText.isEmpty()) {
                    const QStringList lines = outText.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
                    // Prefer the final summary line (e.g. "nothing added to commit...")
                    err = lines.isEmpty() ? outText : lines.last().trimmed();
                }
            }
            *errorOut = err.isEmpty() ? QStringLiteral("git exited with code %1").arg(proc.exitCode()) : err;
        }
        return false;
    }
    if (stdoutOut) {
        *stdoutOut = proc.readAllStandardOutput();
    }
    return true;
}

QString unquoteGitPath(const QString &raw)
{
    if (raw.size() >= 2 && raw.startsWith(QLatin1Char('"')) && raw.endsWith(QLatin1Char('"'))) {
        QByteArray bytes;
        const QByteArray utf8 = raw.mid(1, raw.size() - 2).toUtf8();
        for (int i = 0; i < utf8.size(); ++i) {
            if (utf8[i] == '\\' && i + 1 < utf8.size()) {
                const char next = utf8[++i];
                if (next >= '0' && next <= '7' && i + 2 < utf8.size()) {
                    const int val = ((next - '0') << 6) | ((utf8[i + 1] - '0') << 3) | (utf8[i + 2] - '0');
                    bytes.append(static_cast<char>(val));
                    i += 2;
                } else if (next == 'n') {
                    bytes.append('\n');
                } else if (next == 't') {
                    bytes.append('\t');
                } else {
                    bytes.append(next);
                }
            } else {
                bytes.append(utf8[i]);
            }
        }
        return QString::fromUtf8(bytes);
    }
    return raw;
}

const QString kCommitLogFormat = QStringLiteral("%H%x1f%h%x1f%P%x1f%an%x1f%ae%x1f%at%x1f%s%x1f%D%x1e");

} // namespace

QList<GitCommit> GitEngine::parseCommitLog(const QByteArray &output)
{
    QList<GitCommit> commits;
    if (output.isEmpty()) {
        return commits;
    }
    const QList<QByteArray> records = output.split('\x1e');
    commits.reserve(records.size());
    for (const QByteArray &rawRec : records) {
        const QByteArray rec = rawRec.trimmed();
        if (rec.isEmpty()) {
            continue;
        }
        const QList<QByteArray> fields = rec.split('\x1f');
        if (fields.size() < 7) {
            continue;
        }
        GitCommit c;
        c.hash = QString::fromLatin1(fields.at(0)).trimmed();
        if (c.hash.size() < 7) {
            continue;
        }
        c.shortHash = QString::fromLatin1(fields.at(1)).trimmed();
        const QString parentsStr = QString::fromLatin1(fields.at(2)).trimmed();
        if (!parentsStr.isEmpty()) {
            c.parents = parentsStr.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        }
        c.author = QString::fromUtf8(fields.at(3)).trimmed();
        c.email = QString::fromUtf8(fields.at(4)).trimmed();
        c.timestamp = fields.at(5).trimmed().toLongLong();
        if (c.timestamp > 0) {
            c.dateTime = QDateTime::fromSecsSinceEpoch(c.timestamp).toString(QStringLiteral("yyyy-MM-dd HH:mm"));
        }
        c.summary = QString::fromUtf8(fields.at(6)).trimmed();
        if (fields.size() >= 8) {
            const QString refsStr = QString::fromUtf8(fields.at(7)).trimmed();
            if (!refsStr.isEmpty()) {
                for (const QString &part : refsStr.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                    const QString t = part.trimmed();
                    if (!t.isEmpty()) {
                        c.refs.append(t);
                    }
                }
            }
        }
        commits.append(std::move(c));
    }
    return commits;
}

QList<GitFileChange> GitEngine::parseNameStatusAndNumStat(const QByteArray &nameStatus, const QByteArray &numStat)
{
    QList<GitFileChange> files;
    QHash<QString, int> idxByPath;

    for (const QByteArray &raw : nameStatus.split('\n')) {
        const QString line = QString::fromUtf8(raw).trimmed();
        if (line.isEmpty()) {
            continue;
        }
        const QStringList parts = line.split(QLatin1Char('\t'));
        if (parts.size() < 2) {
            continue;
        }
        GitFileChange fc;
        fc.status = parts.at(0).left(1).toUpper();
        if ((fc.status == QLatin1String("R") || fc.status == QLatin1String("C")) && parts.size() >= 3) {
            fc.oldPath = parts.at(1);
            fc.path = parts.at(2);
        } else {
            fc.path = parts.at(1);
        }
        idxByPath.insert(fc.path, files.size());
        files.append(fc);
    }

    for (const QByteArray &raw : numStat.split('\n')) {
        const QString line = QString::fromUtf8(raw).trimmed();
        if (line.isEmpty()) {
            continue;
        }
        const QStringList parts = line.split(QLatin1Char('\t'));
        if (parts.size() < 3) {
            continue;
        }
        const int ins = (parts.at(0) == QLatin1String("-")) ? 0 : parts.at(0).toInt();
        const int del = (parts.at(1) == QLatin1String("-")) ? 0 : parts.at(1).toInt();
        QString path = parts.at(2);
        if (parts.size() >= 4) {
            path = parts.at(3);
        }
        auto it = idxByPath.find(path);
        if (it != idxByPath.end()) {
            files[it.value()].insertions = ins;
            files[it.value()].deletions = del;
        } else {
            // Handle rename notation "dir/{old => new}"
            for (GitFileChange &fc : files) {
                if (!fc.oldPath.isEmpty() && path.contains(QFileInfo(fc.path).fileName())) {
                    fc.insertions = ins;
                    fc.deletions = del;
                    break;
                }
            }
        }
    }
    return files;
}

GitRepoSummary GitEngine::parsePorcelainV2(const QByteArray &output, const QString &repoRoot, QList<GitStatusEntry> *entriesOut)
{
    GitRepoSummary s;
    s.valid = true;
    s.repoRoot = repoRoot;
    s.repoName = QFileInfo(repoRoot).fileName();
    if (entriesOut) {
        entriesOut->clear();
    }

    for (const QByteArray &raw : output.split('\n')) {
        const QString line = QString::fromUtf8(raw);
        if (line.isEmpty()) {
            continue;
        }
        if (line.startsWith(QLatin1String("# branch.oid "))) {
            const QString oid = line.mid(13).trimmed();
            if (oid == QLatin1String("(initial)")) {
                s.unbornHead = true;
            }
        } else if (line.startsWith(QLatin1String("# branch.head "))) {
            s.branch = line.mid(14).trimmed();
        } else if (line.startsWith(QLatin1String("# branch.upstream "))) {
            s.upstream = line.mid(18).trimmed();
        } else if (line.startsWith(QLatin1String("# branch.ab "))) {
            static const QRegularExpression reAb(QStringLiteral(R"(\+(\d+)\s+-(\d+))"));
            const auto m = reAb.match(line);
            if (m.hasMatch()) {
                s.ahead = m.captured(1).toInt();
                s.behind = m.captured(2).toInt();
            }
        } else if (line.startsWith(QLatin1String("1 ")) || line.startsWith(QLatin1String("2 "))) {
            // Format: 1 XY sub mH mI mW hH hI path
            // Format: 2 XY sub mH mI mW hH hI Xscore path\torigPath
            const QChar x = (line.size() > 2) ? line.at(2) : QLatin1Char('.');
            const QChar y = (line.size() > 3) ? line.at(3) : QLatin1Char('.');
            const int spaceNeed = line.startsWith(QLatin1Char('2')) ? 9 : 8;
            int pos = 0;
            for (int sc = 0; sc < spaceNeed && pos >= 0; ++sc) {
                pos = line.indexOf(QLatin1Char(' '), pos);
                if (pos >= 0) {
                    ++pos;
                }
            }
            if (pos <= 0 || pos >= line.size()) {
                continue;
            }
            QString rest = line.mid(pos);
            GitStatusEntry e;
            e.indexStatus = x;
            e.workTreeStatus = y;
            e.isStaged = (x != QLatin1Char('.'));
            e.isUnstaged = (y != QLatin1Char('.'));
            const int tabIdx = rest.indexOf(QLatin1Char('\t'));
            if (tabIdx >= 0) {
                e.path = unquoteGitPath(rest.left(tabIdx));
                e.origPath = unquoteGitPath(rest.mid(tabIdx + 1));
            } else {
                e.path = unquoteGitPath(rest);
            }
            if (e.isStaged) {
                ++s.stagedCount;
            }
            if (e.isUnstaged) {
                ++s.unstagedCount;
            }
            if (entriesOut) {
                entriesOut->append(e);
            }
        } else if (line.startsWith(QLatin1String("? "))) {
            GitStatusEntry e;
            e.indexStatus = QLatin1Char('?');
            e.workTreeStatus = QLatin1Char('?');
            e.path = unquoteGitPath(line.mid(2).trimmed());
            e.isUntracked = true;
            ++s.untrackedCount;
            if (entriesOut) {
                entriesOut->append(e);
            }
        }
    }
    return s;
}

QList<GitBranchInfo> GitEngine::parseBranches(const QByteArray &output)
{
    QList<GitBranchInfo> out;
    for (const QByteArray &raw : output.split('\n')) {
        if (raw.trimmed().isEmpty()) {
            continue;
        }
        const QList<QByteArray> fields = raw.split('\x1f');
        if (fields.size() < 6) {
            continue;
        }
        GitBranchInfo b;
        b.isCurrent = (fields.at(0).trimmed() == "*");
        const QString refName = QString::fromUtf8(fields.at(1)).trimmed();
        b.isRemote = refName.startsWith(QLatin1String("refs/remotes/"));
        b.name = QString::fromUtf8(fields.at(2)).trimmed();
        if (b.name.endsWith(QLatin1String("/HEAD"))) {
            continue;
        }
        b.upstream = QString::fromUtf8(fields.at(3)).trimmed();
        b.lastHash = QString::fromLatin1(fields.at(4)).trimmed();
        b.lastTimestamp = fields.at(5).trimmed().toLongLong();
        if (fields.size() >= 7) {
            b.lastSubject = QString::fromUtf8(fields.at(6)).trimmed();
        }
        out.append(std::move(b));
    }
    return out;
}

QList<GitTagInfo> GitEngine::parseTags(const QByteArray &output)
{
    QList<GitTagInfo> out;
    for (const QByteArray &raw : output.split('\n')) {
        if (raw.trimmed().isEmpty()) {
            continue;
        }
        const QList<QByteArray> fields = raw.split('\x1f');
        if (fields.size() < 4) {
            continue;
        }
        GitTagInfo t;
        t.name = QString::fromUtf8(fields.at(0)).trimmed();
        t.hash = QString::fromLatin1(fields.at(1)).trimmed();
        t.timestamp = fields.at(2).trimmed().toLongLong();
        t.subject = QString::fromUtf8(fields.at(3)).trimmed();
        out.append(std::move(t));
    }
    return out;
}

QList<GitStashInfo> GitEngine::parseStashes(const QByteArray &output)
{
    QList<GitStashInfo> out;
    for (const QByteArray &raw : output.split('\n')) {
        if (raw.trimmed().isEmpty()) {
            continue;
        }
        const QList<QByteArray> fields = raw.split('\x1f');
        if (fields.size() < 4) {
            continue;
        }
        GitStashInfo s;
        s.ref = QString::fromUtf8(fields.at(0)).trimmed();
        s.hash = QString::fromLatin1(fields.at(1)).trimmed();
        s.timestamp = fields.at(2).trimmed().toLongLong();
        s.message = QString::fromUtf8(fields.at(3)).trimmed();
        out.append(std::move(s));
    }
    return out;
}

QString GitEngine::findRepoRoot(const QString &fileOrDirPath)
{
    if (fileOrDirPath.isEmpty()) {
        return {};
    }
    const QFileInfo fi(fileOrDirPath);
    const QString dir = fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath();
    if (dir.isEmpty() || !QDir(dir).exists()) {
        return {};
    }
    QByteArray out;
    if (!runGit(dir, {QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel")}, &out, nullptr, true, 5000)) {
        return {};
    }
    return QString::fromUtf8(out).trimmed();
}

QString GitEngine::relativePathInRepo(const QString &repoRoot, const QString &absFilePath)
{
    if (repoRoot.isEmpty() || absFilePath.isEmpty()) {
        return {};
    }
    const QDir root(repoRoot);
    const QString rel = root.relativeFilePath(QFileInfo(absFilePath).absoluteFilePath());
    if (rel.startsWith(QLatin1String(".."))) {
        return {};
    }
    return rel;
}

GitRepoSummary GitEngine::loadStatus(const QString &repoRoot, QList<GitStatusEntry> *entriesOut)
{
    GitRepoSummary s;
    if (repoRoot.isEmpty()) {
        return s;
    }
    QByteArray out;
    if (!runGit(repoRoot,
                {QStringLiteral("status"),
                 QStringLiteral("--porcelain=v2"),
                 QStringLiteral("--branch"),
                 QStringLiteral("--untracked-files=all")},
                &out)) {
        return s;
    }
    return parsePorcelainV2(out, repoRoot, entriesOut);
}

QList<GitCommit> GitEngine::loadCommits(const QString &repoRoot,
                                        int limit,
                                        const QString &filterQuery,
                                        const QString &relFilePath,
                                        bool allBranches)
{
    if (repoRoot.isEmpty()) {
        return {};
    }
    QStringList args = {
        QStringLiteral("log"),
        QStringLiteral("--max-count=%1").arg(qBound(10, limit, 500)),
        QStringLiteral("--date-order"),
        QStringLiteral("--format=%1").arg(kCommitLogFormat),
    };
    if (relFilePath.isEmpty()) {
        if (allBranches) {
            args << QStringLiteral("--all");
        }
    } else {
        args << QStringLiteral("--follow");
    }

    const QString q = filterQuery.trimmed();
    if (!q.isEmpty()) {
        // Match commit message or author case-insensitively
        args << QStringLiteral("--regexp-ignore-case") << QStringLiteral("--grep=%1").arg(q);
    }
    if (!relFilePath.isEmpty()) {
        args << QStringLiteral("--") << relFilePath;
    }

    QByteArray out;
    if (!runGit(repoRoot, args, &out)) {
        return {};
    }
    QList<GitCommit> commits = parseCommitLog(out);

    // If grep returned nothing and user typed a short hash or author name, also run an author/hash fallback
    if (commits.isEmpty() && !q.isEmpty()) {
        QStringList fallbackArgs = {
            QStringLiteral("log"),
            QStringLiteral("--max-count=%1").arg(qBound(10, limit, 500)),
            QStringLiteral("--date-order"),
            QStringLiteral("--format=%1").arg(kCommitLogFormat),
        };
        if (relFilePath.isEmpty() && allBranches) {
            fallbackArgs << QStringLiteral("--all");
        } else if (!relFilePath.isEmpty()) {
            fallbackArgs << QStringLiteral("--follow") << QStringLiteral("--") << relFilePath;
        }
        QByteArray fbOut;
        if (runGit(repoRoot, fallbackArgs, &fbOut)) {
            for (const GitCommit &c : parseCommitLog(fbOut)) {
                if (c.hash.startsWith(q, Qt::CaseInsensitive)
                    || c.author.contains(q, Qt::CaseInsensitive)
                    || c.summary.contains(q, Qt::CaseInsensitive)
                    || c.refs.join(QLatin1Char(' ')).contains(q, Qt::CaseInsensitive)) {
                    commits.append(c);
                }
            }
        }
    }
    return commits;
}

QList<GitCommit> GitEngine::loadLineHistory(const QString &repoRoot, const QString &relFilePath, int oneBasedLine, int limit)
{
    if (repoRoot.isEmpty() || relFilePath.isEmpty() || oneBasedLine < 1) {
        return {};
    }
    const QStringList args = {
        QStringLiteral("log"),
        QStringLiteral("--no-patch"),
        QStringLiteral("--max-count=%1").arg(qBound(5, limit, 200)),
        QStringLiteral("--format=%1").arg(kCommitLogFormat),
        QStringLiteral("-L"),
        QStringLiteral("%1,%1:%2").arg(oneBasedLine).arg(relFilePath),
    };
    QByteArray out;
    if (!runGit(repoRoot, args, &out)) {
        return {};
    }
    return parseCommitLog(out);
}

GitCommitDetails GitEngine::loadCommitDetails(const QString &repoRoot, const QString &hash, const QString &relFilePath)
{
    GitCommitDetails details;
    if (repoRoot.isEmpty() || hash.isEmpty()) {
        details.error = QStringLiteral("Invalid repository or commit hash.");
        return details;
    }

    // 1. Metadata + body
    QByteArray metaOut;
    QString err;
    if (!runGit(repoRoot,
                {QStringLiteral("show"), QStringLiteral("--no-patch"), QStringLiteral("--format=%H%x1f%h%x1f%P%x1f%an%x1f%ae%x1f%at%x1f%s%x1f%D%x1f%b"), hash},
                &metaOut,
                &err)) {
        details.error = err;
        return details;
    }
    const QList<QByteArray> fields = metaOut.split('\x1f');
    if (fields.size() >= 8) {
        details.commit.hash = QString::fromLatin1(fields.at(0)).trimmed();
        details.commit.shortHash = QString::fromLatin1(fields.at(1)).trimmed();
        const QString pStr = QString::fromLatin1(fields.at(2)).trimmed();
        if (!pStr.isEmpty()) {
            details.commit.parents = pStr.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        }
        details.commit.author = QString::fromUtf8(fields.at(3)).trimmed();
        details.commit.email = QString::fromUtf8(fields.at(4)).trimmed();
        details.commit.timestamp = fields.at(5).trimmed().toLongLong();
        if (details.commit.timestamp > 0) {
            details.commit.dateTime = QDateTime::fromSecsSinceEpoch(details.commit.timestamp).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        }
        details.commit.summary = QString::fromUtf8(fields.at(6)).trimmed();
        const QString refsStr = QString::fromUtf8(fields.at(7)).trimmed();
        if (!refsStr.isEmpty()) {
            for (const QString &r : refsStr.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                details.commit.refs.append(r.trimmed());
            }
        }
        if (fields.size() >= 9) {
            details.commit.body = QString::fromUtf8(fields.at(8)).trimmed();
        }
    }

    // 2. Changed files + numstat
    QByteArray nsOut, numOut;
    runGit(repoRoot, {QStringLiteral("diff-tree"), QStringLiteral("--no-commit-id"), QStringLiteral("--name-status"), QStringLiteral("-r"), QStringLiteral("--root"), QStringLiteral("-M"), hash}, &nsOut);
    runGit(repoRoot, {QStringLiteral("diff-tree"), QStringLiteral("--no-commit-id"), QStringLiteral("--numstat"), QStringLiteral("-r"), QStringLiteral("--root"), QStringLiteral("-M"), hash}, &numOut);
    details.files = parseNameStatusAndNumStat(nsOut, numOut);
    for (const GitFileChange &fc : details.files) {
        details.totalInsertions += fc.insertions;
        details.totalDeletions += fc.deletions;
    }

    // 3. Patch diff (for specific file if requested, otherwise full commit capped cleanly)
    QStringList diffArgs = {QStringLiteral("show"), QStringLiteral("--format="), QStringLiteral("--patch"), QStringLiteral("--unified=3"), hash};
    if (!relFilePath.isEmpty()) {
        diffArgs << QStringLiteral("--") << relFilePath;
    }
    QByteArray patchOut;
    if (runGit(repoRoot, diffArgs, &patchOut)) {
        if (patchOut.size() > 350000) {
            patchOut.truncate(350000);
            patchOut.append("\n... [diff truncated at 350 KB — select a single file to view full diff] ...\n");
        }
        details.diffText = QString::fromUtf8(patchOut);
    }

    details.valid = true;
    return details;
}

QString GitEngine::loadCommitQuickStat(const QString &repoRoot, const QString &hash)
{
    if (repoRoot.isEmpty() || hash.isEmpty()) {
        return {};
    }
    QByteArray out;
    if (!runGit(repoRoot, {QStringLiteral("show"), QStringLiteral("--shortstat"), QStringLiteral("--format="), hash}, &out, nullptr, true, 5000)) {
        return {};
    }
    return QString::fromUtf8(out).trimmed();
}

namespace {
bool isNoisyDiffFile(const QString &relPath)
{
    const QString lower = relPath.toLower();
    static const QStringList kNoisyNames = {
        QStringLiteral("package-lock.json"),
        QStringLiteral("yarn.lock"),
        QStringLiteral("pnpm-lock.yaml"),
        QStringLiteral("uv.lock"),
        QStringLiteral("cargo.lock"),
        QStringLiteral("poetry.lock"),
        QStringLiteral("composer.lock"),
        QStringLiteral("gemfile.lock"),
    };
    const QString base = QFileInfo(lower).fileName();
    if (kNoisyNames.contains(base)) {
        return true;
    }
    static const QStringList kNoisyExts = {
        QStringLiteral(".lock"),
        QStringLiteral(".min.js"),
        QStringLiteral(".min.css"),
        QStringLiteral(".map"),
        QStringLiteral(".bin"),
        QStringLiteral(".pyc"),
        QStringLiteral(".pyo"),
        QStringLiteral(".sqlite"),
        QStringLiteral(".sqlite3"),
        QStringLiteral(".db"),
        QStringLiteral(".pdf"),
        QStringLiteral(".png"),
        QStringLiteral(".jpg"),
        QStringLiteral(".jpeg"),
        QStringLiteral(".gif"),
        QStringLiteral(".webp"),
        QStringLiteral(".ico"),
        QStringLiteral(".zip"),
        QStringLiteral(".gz"),
        QStringLiteral(".tar"),
        QStringLiteral(".so"),
        QStringLiteral(".o"),
        QStringLiteral(".a"),
        QStringLiteral(".woff"),
        QStringLiteral(".woff2"),
        QStringLiteral(".ttf"),
    };
    for (const QString &ext : kNoisyExts) {
        if (lower.endsWith(ext)) {
            return true;
        }
    }
    return false;
}
} // namespace

GitCommitContext GitEngine::loadCommitContext(const QString &repoRoot, int maxDiffChars)
{
    GitCommitContext ctx;
    if (repoRoot.isEmpty()) {
        return ctx;
    }

    QList<GitStatusEntry> entries;
    const GitRepoSummary summary = loadStatus(repoRoot, &entries);
    if (!summary.valid || entries.isEmpty()) {
        return ctx;
    }

    ctx.hasChanges = true;
    ctx.branch = summary.branch;
    ctx.stagedOnly = (summary.stagedCount > 0);

    // Collect recent commit subjects to match repo conventions (skip silently on unborn repo)
    if (!summary.unbornHead) {
        QByteArray logOut;
        if (runGit(repoRoot, {QStringLiteral("log"), QStringLiteral("-n"), QStringLiteral("5"), QStringLiteral("--format=%s")}, &logOut, nullptr, true, 4000)) {
            const QStringList lines = QString::fromUtf8(logOut).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
            for (const QString &ln : lines) {
                const QString trimmed = ln.trimmed();
                if (!trimmed.isEmpty()) {
                    ctx.recentCommits.append(trimmed);
                }
            }
        }
    }

    // Filter target entries: staged only if anything is staged, otherwise working tree changes
    QList<GitStatusEntry> targets;
    targets.reserve(entries.size());
    for (const GitStatusEntry &e : entries) {
        if (ctx.stagedOnly) {
            if (e.isStaged) {
                targets.append(e);
            }
        } else {
            if (e.isUnstaged || e.isUntracked) {
                targets.append(e);
            }
        }
    }
    if (targets.isEmpty()) {
        ctx.hasChanges = false;
        return ctx;
    }

    // Build concise status list (capped to 60 lines)
    QStringList statusLines;
    constexpr int kMaxStatusLines = 60;
    for (int i = 0; i < targets.size() && i < kMaxStatusLines; ++i) {
        const GitStatusEntry &e = targets.at(i);
        const QChar code = ctx.stagedOnly ? e.indexStatus : (e.isUntracked ? QLatin1Char('A') : e.workTreeStatus);
        statusLines.append(QStringLiteral("%1 %2").arg(code, e.path));
    }
    if (targets.size() > kMaxStatusLines) {
        statusLines.append(QStringLiteral("... (+%1 more files)").arg(targets.size() - kMaxStatusLines));
    }
    ctx.statusSummary = statusLines.join(QLatin1Char('\n'));

    // Stat summary
    {
        QStringList statArgs = {QStringLiteral("diff"), QStringLiteral("--stat=100,80"), QStringLiteral("--no-color")};
        if (ctx.stagedOnly) {
            statArgs << QStringLiteral("--cached");
        }
        QByteArray statOut;
        if (runGit(repoRoot, statArgs, &statOut, nullptr, true, 6000)) {
            ctx.diffStat = QString::fromUtf8(statOut).trimmed();
        }
    }

    // Budgeted unified diff across meaningful (non-noisy) files
    const int budgetTotal = std::max(1000, maxDiffChars);
    const int perFileCap = std::min(2400, budgetTotal / 2);
    int remaining = budgetTotal;
    int filesIncluded = 0;
    constexpr int kMaxPatchFiles = 15;
    QStringList diffChunks;

    for (const GitStatusEntry &e : targets) {
        if (remaining < 200 || filesIncluded >= kMaxPatchFiles) {
            break;
        }
        if (isNoisyDiffFile(e.path)) {
            continue;
        }

        QString chunk;
        if (ctx.stagedOnly || !e.isUntracked) {
            QStringList diffArgs = {QStringLiteral("diff"), QStringLiteral("--unified=2"), QStringLiteral("--no-color"), QStringLiteral("--no-ext-diff")};
            if (ctx.stagedOnly) {
                diffArgs << QStringLiteral("--cached");
            }
            diffArgs << QStringLiteral("--") << e.path;
            QByteArray out;
            if (runGit(repoRoot, diffArgs, &out, nullptr, true, 5000) && !out.isEmpty()) {
                chunk = QString::fromUtf8(out);
            }
        } else {
            // Untracked text file snippet
            const QString abs = QDir(repoRoot).filePath(e.path);
            const QFileInfo fi(abs);
            if (!fi.isDir() && fi.isReadable()) {
                QFile f(abs);
                if (f.open(QIODevice::ReadOnly)) {
                    const QByteArray raw = f.read(4096);
                    if (!raw.contains('\0') && !raw.isEmpty()) {
                        const QStringList lines = QString::fromUtf8(raw).split(QLatin1Char('\n'));
                        const int maxLines = std::min<int>(45, static_cast<int>(lines.size()));
                        chunk = QStringLiteral("diff --git a/%1 b/%1\nnew file\n--- /dev/null\n+++ b/%1\n").arg(e.path);
                        for (int li = 0; li < maxLines; ++li) {
                            chunk += QLatin1Char('+') + lines.at(li) + QLatin1Char('\n');
                        }
                        if (lines.size() > maxLines || fi.size() > 4096) {
                            chunk += QStringLiteral("... [new file truncated]\n");
                        }
                    }
                }
            }
        }

        if (chunk.trimmed().isEmpty()) {
            continue;
        }
        const int cap = std::min(perFileCap, remaining);
        if (chunk.size() > cap) {
            chunk = chunk.left(cap) + QStringLiteral("\n... [file diff truncated]\n");
        }
        diffChunks.append(chunk);
        remaining -= chunk.size();
        ++filesIncluded;
    }

    ctx.diffText = diffChunks.join(QLatin1Char('\n'));
    return ctx;
}

QString GitEngine::loadWorkingDiff(const QString &repoRoot, const QString &relFilePath, bool staged)
{
    if (repoRoot.isEmpty() || relFilePath.isEmpty()) {
        return {};
    }
    QStringList args = {QStringLiteral("diff"), QStringLiteral("--unified=3")};
    if (staged) {
        args << QStringLiteral("--cached");
    }
    args << QStringLiteral("--") << relFilePath;
    QByteArray out;
    if (!runGit(repoRoot, args, &out)) {
        return {};
    }
    if (out.isEmpty()) {
        // Untracked file: generate a synthetic added-file diff
        const QString abs = QDir(repoRoot).filePath(relFilePath);
        const QFileInfo fi(abs);
        if (fi.isDir()) {
            return QStringLiteral("(Untracked directory: %1)").arg(relFilePath);
        }
        QFile f(abs);
        if (f.open(QIODevice::ReadOnly)) {
            const QByteArray data = f.read(200000);
            if (data.contains('\0')) {
                return QStringLiteral("(Binary untracked file: %1, %2 bytes)").arg(relFilePath).arg(fi.size());
            }
            QString synthetic = QStringLiteral("diff --git a/%1 b/%1\nnew file\n--- /dev/null\n+++ b/%1\n").arg(relFilePath);
            const QStringList lines = QString::fromUtf8(data).split(QLatin1Char('\n'));
            synthetic += QStringLiteral("@@ -0,0 +1,%1 @@\n").arg(lines.size());
            for (const QString &l : lines) {
                synthetic += QLatin1Char('+') + l + QLatin1Char('\n');
            }
            return synthetic;
        }
    }
    return QString::fromUtf8(out);
}

QString GitEngine::loadCompareWithWorking(const QString &repoRoot, const QString &hash, const QString &relFilePath)
{
    if (repoRoot.isEmpty() || hash.isEmpty() || relFilePath.isEmpty()) {
        return {};
    }
    QByteArray out;
    if (!runGit(repoRoot, {QStringLiteral("diff"), QStringLiteral("--unified=3"), hash, QStringLiteral("--"), relFilePath}, &out)) {
        return {};
    }
    if (out.isEmpty()) {
        return QStringLiteral("(No differences between %1 and working tree for %2)").arg(hash.left(8), relFilePath);
    }
    return QString::fromUtf8(out);
}

QString GitEngine::loadFileAtRevision(const QString &repoRoot, const QString &hash, const QString &relFilePath, QString *errorOut)
{
    if (repoRoot.isEmpty() || hash.isEmpty() || relFilePath.isEmpty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("Invalid revision request");
        }
        return {};
    }
    QByteArray out;
    if (!runGit(repoRoot, {QStringLiteral("show"), QStringLiteral("%1:%2").arg(hash, relFilePath)}, &out, errorOut)) {
        return {};
    }
    return QString::fromUtf8(out);
}

void GitEngine::loadRefs(const QString &repoRoot,
                         QList<GitBranchInfo> *branchesOut,
                         QList<GitTagInfo> *tagsOut,
                         QList<GitStashInfo> *stashesOut)
{
    if (repoRoot.isEmpty()) {
        return;
    }
    if (branchesOut) {
        QByteArray out;
        if (runGit(repoRoot,
                   {QStringLiteral("for-each-ref"),
                    QStringLiteral("--sort=-committerdate"),
                    QStringLiteral("--format=%(HEAD)%00%(refname)%00%(refname:short)%00%(upstream:short)%00%(objectname:short)%00%(committerdate:unix)%00%(subject)"),
                    QStringLiteral("refs/heads"),
                    QStringLiteral("refs/remotes")},
                   &out)) {
            out.replace('\0', '\x1f');
            *branchesOut = parseBranches(out);
        }
    }
    if (tagsOut) {
        QByteArray out;
        if (runGit(repoRoot,
                   {QStringLiteral("for-each-ref"),
                    QStringLiteral("--sort=-creatordate"),
                    QStringLiteral("--count=80"),
                    QStringLiteral("--format=%(refname:short)%00%(objectname:short)%00%(creatordate:unix)%00%(subject)"),
                    QStringLiteral("refs/tags")},
                   &out)) {
            out.replace('\0', '\x1f');
            *tagsOut = parseTags(out);
        }
    }
    if (stashesOut) {
        QByteArray out;
        if (runGit(repoRoot,
                   {QStringLiteral("stash"), QStringLiteral("list"), QStringLiteral("--format=%gd%x1f%h%x1f%at%x1f%gs")},
                   &out)) {
            *stashesOut = parseStashes(out);
        }
    }
}

QString GitEngine::loadStashDiff(const QString &repoRoot, const QString &stashRef)
{
    QByteArray out;
    if (!runGit(repoRoot, {QStringLiteral("stash"), QStringLiteral("show"), QStringLiteral("-p"), stashRef}, &out)) {
        return {};
    }
    return QString::fromUtf8(out);
}

bool GitEngine::stageFile(const QString &repoRoot, const QString &relPath, QString *errorOut)
{
    return runGit(repoRoot, {QStringLiteral("add"), QStringLiteral("--"), relPath}, nullptr, errorOut, false);
}

bool GitEngine::unstageFile(const QString &repoRoot, const QString &relPath, QString *errorOut)
{
    // If HEAD exists, reset HEAD; on unborn initial branch (no commits yet), fall back to git rm --cached.
    QString err;
    if (runGit(repoRoot, {QStringLiteral("reset"), QStringLiteral("HEAD"), QStringLiteral("--"), relPath}, nullptr, &err, false)) {
        return true;
    }
    if (runGit(repoRoot, {QStringLiteral("rm"), QStringLiteral("--cached"), QStringLiteral("--"), relPath}, nullptr, errorOut, false)) {
        return true;
    }
    if (errorOut && errorOut->isEmpty()) {
        *errorOut = err;
    }
    return false;
}

bool GitEngine::stageAll(const QString &repoRoot, QString *errorOut)
{
    return runGit(repoRoot, {QStringLiteral("add"), QStringLiteral("-A")}, nullptr, errorOut, false);
}

bool GitEngine::discardFile(const QString &repoRoot, const QString &relPath, bool isUntracked, QString *errorOut)
{
    if (isUntracked) {
        return runGit(repoRoot, {QStringLiteral("clean"), QStringLiteral("-f"), QStringLiteral("--"), relPath}, nullptr, errorOut, false);
    }
    return runGit(repoRoot, {QStringLiteral("checkout"), QStringLiteral("--"), relPath}, nullptr, errorOut, false);
}

bool GitEngine::commitStaged(const QString &repoRoot, const QString &message, QString *errorOut)
{
    if (message.trimmed().isEmpty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("Commit message cannot be empty.");
        }
        return false;
    }
    return runGit(repoRoot, {QStringLiteral("commit"), QStringLiteral("-m"), message}, nullptr, errorOut, false);
}

bool GitEngine::checkoutBranch(const QString &repoRoot, const QString &branchName, QString *errorOut)
{
    return runGit(repoRoot, {QStringLiteral("checkout"), branchName}, nullptr, errorOut, false);
}

bool GitEngine::createBranch(const QString &repoRoot, const QString &newBranchName, const QString &startPoint, QString *errorOut)
{
    QStringList args = {QStringLiteral("checkout"), QStringLiteral("-b"), newBranchName};
    if (!startPoint.isEmpty()) {
        args << startPoint;
    }
    return runGit(repoRoot, args, nullptr, errorOut, false);
}

bool GitEngine::stashAction(const QString &repoRoot, const QString &subcmd, const QString &stashRef, QString *errorOut)
{
    return runGit(repoRoot, {QStringLiteral("stash"), subcmd, stashRef}, nullptr, errorOut, false);
}

bool GitEngine::stashPush(const QString &repoRoot, const QString &message, QString *errorOut)
{
    QStringList args = {QStringLiteral("stash"), QStringLiteral("push")};
    if (!message.trimmed().isEmpty()) {
        args << QStringLiteral("-m") << message.trimmed();
    }
    return runGit(repoRoot, args, nullptr, errorOut, false);
}

bool GitEngine::runRemoteOp(const QString &repoRoot, const QString &op, QString *outputOut, QString *errorOut)
{
    if (op != QLatin1String("fetch") && op != QLatin1String("pull") && op != QLatin1String("push")) {
        if (errorOut) {
            *errorOut = QStringLiteral("Unsupported git operation: %1").arg(op);
        }
        return false;
    }
    QByteArray out;
    const bool ok = runGit(repoRoot, {op}, &out, errorOut, false, 60000);
    if (outputOut) {
        *outputOut = QString::fromUtf8(out).trimmed();
    }
    return ok;
}
