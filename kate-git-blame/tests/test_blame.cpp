#include "aicommitgenerator.h"
#include "blameparser.h"
#include "gitdiffparser.h"
#include "gitengine.h"
#include "gitgraph.h"

#include <QDateTime>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

class BlameTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void realRepository()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        auto run = [&](const QStringList &args, const QByteArray &input = QByteArray()) {
            QProcess process;
            process.setWorkingDirectory(dir.path());
            process.start(QStringLiteral("git"), args);
            if (!process.waitForStarted()) {
                return QByteArray();
            }
            process.write(input);
            process.closeWriteChannel();
            if (!process.waitForFinished() || process.exitCode() != 0) {
                qWarning() << process.readAllStandardError();
                return QByteArray();
            }
            return process.readAllStandardOutput();
        };
        run({QStringLiteral("init"), QStringLiteral("-q")});
        QFile file(dir.filePath(QStringLiteral("-file.txt")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("first\nsecond\n"), 13);
        file.close();
        run({QStringLiteral("add"), QStringLiteral("--"), QStringLiteral("-file.txt")});
        run({QStringLiteral("-c"), QStringLiteral("user.name=Author"),
             QStringLiteral("-c"), QStringLiteral("user.email=test@example.invalid"),
             QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("First commit")});
        const QByteArray output = run({QStringLiteral("blame"), QStringLiteral("--line-porcelain"),
                                       QStringLiteral("--contents"), QStringLiteral("-"),
                                       QStringLiteral("--"), QStringLiteral("-file.txt")},
                                      "first\nmodified\nnew\n");
        QVERIFY(!output.isEmpty());
        QVector<BlameLine> result;
        QVERIFY(parseBlame(output, result));
        QCOMPARE(result.size(), 3);
        QCOMPARE(result[0].author, QStringLiteral("Author"));
        QCOMPARE(result[0].email, QStringLiteral("test@example.invalid"));
        QCOMPARE(result[0].hash.size(), 40);
        QVERIFY(!result[0].dateTime.isEmpty());
        QCOMPARE(result[0].summary, QStringLiteral("First commit"));
        QVERIFY(!result[0].uncommitted);
        QVERIFY(result[1].uncommitted);
        QVERIFY(result[2].uncommitted);
    }

    void rejectsTruncated()
    {
        QVector<BlameLine> lines;
        QVERIFY(!parseBlame("0123456789012345678901234567890123456789 1 1 1\nauthor Name\n", lines));
    }

    void inlineTimestamp()
    {
        const QByteArray output =
            "0123456789012345678901234567890123456789 1 1 1\n"
            "author Author\n"
            "author-time 1700000000\n"
            "summary First commit\n"
            "\tline\n";
        QVector<BlameLine> lines;
        QVERIFY(parseBlame(output, lines));
        QCOMPARE(lines.size(), 1);
        const QString timestamp = QDateTime::fromSecsSinceEpoch(1700000000).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        QCOMPARE(lines[0].inlineText(), QStringLiteral("Author · %1 · First commit").arg(timestamp));
        lines[0].uncommitted = true;
        QCOMPARE(lines[0].inlineText(), QStringLiteral("Uncommitted"));
    }

    void gitGraphAndEngineParsers()
    {
        // 1. Graph layout with a merge commit (M -> [A, B], B -> A, A -> root)
        const QList<GitGraphCommitInput> graphInput = {
            {QStringLiteral("m1"), {QStringLiteral("a1"), QStringLiteral("b1")}},
            {QStringLiteral("b1"), {QStringLiteral("a1")}},
            {QStringLiteral("a1"), {QStringLiteral("r0")}},
            {QStringLiteral("r0"), {}},
        };
        const QList<GitGraphRow> rows = GitGraphLayout::compute(graphInput);
        QCOMPARE(rows.size(), 4);
        QVERIFY(rows[0].isMerge);
        QCOMPARE(rows[0].lane, 0);
        QCOMPARE(rows[1].lane, 1); // Branch B occupies lane 1
        QCOMPARE(rows[2].lane, 0); // Back to main lane 0 after merge converges
        QCOMPARE(rows[3].lane, 0);

        // 2. Porcelain v2 status parser
        const QByteArray porcelain =
            "# branch.oid 1234567890abcdef\n"
            "# branch.head main\n"
            "# branch.upstream origin/main\n"
            "# branch.ab +2 -1\n"
            "1 M. N... 100644 100644 100644 aaa bbb src/app.cpp\n"
            "1 .M N... 100644 100644 100644 aaa bbb README.md\n"
            "? new_file.txt\n";
        QList<GitStatusEntry> entries;
        const GitRepoSummary st = GitEngine::parsePorcelainV2(porcelain, QStringLiteral("/tmp/repo"), &entries);
        QVERIFY(st.valid);
        QCOMPARE(st.branch, QStringLiteral("main"));
        QCOMPARE(st.ahead, 2);
        QCOMPARE(st.behind, 1);
        QCOMPARE(st.stagedCount, 1);
        QCOMPARE(st.unstagedCount, 1);
        QCOMPARE(st.untrackedCount, 1);
        QCOMPARE(entries.size(), 3);

        // 3. Relative age & heatmap colors
        const qint64 now = 1800000000;
        QCOMPARE(formatGitRelativeAge(now - 30, now), QStringLiteral("just now"));
        QCOMPARE(formatGitRelativeAge(now - 7200, now), QStringLiteral("2h ago"));
        QCOMPARE(formatGitRelativeAge(now - 86400 * 5, now), QStringLiteral("5d ago"));
        const QColor recentHeat = gitHeatmapColorForAge(now - 3600, now);
        const QColor oldHeat = gitHeatmapColorForAge(now - 86400 * 300, now);
        QVERIFY(recentHeat.red() > oldHeat.red()); // Recent is warmer than old

        // 4. Live git repo end-to-end: commits, details, line history, stage & commit
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        auto run = [&](const QStringList &args) {
            QProcess p;
            p.setWorkingDirectory(dir.path());
            p.start(QStringLiteral("git"), args);
            return p.waitForFinished() && p.exitCode() == 0;
        };
        QVERIFY(run({QStringLiteral("init"), QStringLiteral("-q")}));
        QVERIFY(run({QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Tester")}));
        QVERIFY(run({QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("t@example.invalid")}));

        QFile f(dir.filePath(QStringLiteral("hello.txt")));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("line1\nline2\n");
        f.close();

        QString err;
        QVERIFY2(GitEngine::stageFile(dir.path(), QStringLiteral("hello.txt"), &err), qPrintable(err));
        QVERIFY2(GitEngine::commitStaged(dir.path(), QStringLiteral("Initial commit"), &err), qPrintable(err));

        const QString foundRoot = GitEngine::findRepoRoot(f.fileName());
        QVERIFY(!foundRoot.isEmpty());

        const auto commits = GitEngine::loadCommits(foundRoot, 20);
        QCOMPARE(commits.size(), 1);
        QCOMPARE(commits.first().summary, QStringLiteral("Initial commit"));

        const GitCommitDetails det = GitEngine::loadCommitDetails(foundRoot, commits.first().hash);
        QVERIFY(det.valid);
        QCOMPARE(det.files.size(), 1);
        QCOMPARE(det.files.first().path, QStringLiteral("hello.txt"));
        QCOMPARE(det.totalInsertions, 2);
        QVERIFY(det.diffText.contains(QStringLiteral("+line1")));

        const auto lineHist = GitEngine::loadLineHistory(foundRoot, QStringLiteral("hello.txt"), 1);
        QCOMPARE(lineHist.size(), 1);

        // 5. Unborn initial repo (0 commits, nested untracked file, stage + unstage without HEAD)
        QTemporaryDir unbornDir;
        QVERIFY(unbornDir.isValid());
        {
            QProcess p;
            p.setWorkingDirectory(unbornDir.path());
            p.start(QStringLiteral("git"), {QStringLiteral("init"), QStringLiteral("-q")});
            QVERIFY(p.waitForFinished() && p.exitCode() == 0);
        }
        QDir(unbornDir.path()).mkpath(QStringLiteral("sub"));
        QFile uf(unbornDir.filePath(QStringLiteral("sub/main.py")));
        QVERIFY(uf.open(QIODevice::WriteOnly));
        uf.write("print('hi')\n");
        uf.close();

        QList<GitStatusEntry> unbornEntries;
        const GitRepoSummary unbornSum = GitEngine::loadStatus(unbornDir.path(), &unbornEntries);
        QVERIFY(unbornSum.valid);
        QVERIFY(unbornSum.unbornHead);
        QCOMPARE(unbornSum.untrackedCount, 1);
        QCOMPARE(unbornEntries.size(), 1);
        QCOMPARE(unbornEntries.first().path, QStringLiteral("sub/main.py"));

        const QString unbornDiff = GitEngine::loadWorkingDiff(unbornDir.path(), QStringLiteral("sub/main.py"), false);
        QVERIFY(unbornDiff.contains(QStringLiteral("+print('hi')")));

        QVERIFY2(GitEngine::stageFile(unbornDir.path(), QStringLiteral("sub/main.py"), &err), qPrintable(err));
        QVERIFY2(GitEngine::unstageFile(unbornDir.path(), QStringLiteral("sub/main.py"), &err), qPrintable(err));
    }

    void structuredDiffParserAndWordDiff()
    {
        const QString raw = QStringLiteral(
            "diff --git a/tests/test_views.py b/tests/test_views.py\n"
            "index f43f3fa..9e0611d 100644\n"
            "--- a/tests/test_views.py\n"
            "+++ b/tests/test_views.py\n"
            "@@ -93,4 +93,5 @@ class TestProductos:\n"
            "     @pytest.mark.django_db\n"
            "-    def test_get_existing(self, api_client):\n"
            "+    def test_get_existing_anonymous(self, api_client):\n"
            "+        assert True\n"
            "     return\n");

        const QList<DiffFile> files = GitDiffParser::parse(raw);
        QCOMPARE(files.size(), 1);
        QCOMPARE(files.first().displayPath, QStringLiteral("tests/test_views.py"));
        QCOMPARE(files.first().insertions, 2);
        QCOMPARE(files.first().deletions, 1);
        QCOMPARE(files.first().hunks.size(), 1);

        const DiffHunk &h = files.first().hunks.first();
        QCOMPARE(h.headerText, QStringLiteral("class TestProductos:"));
        QCOMPARE(h.lines.size(), 5);
        QCOMPARE(h.lines[0].oldLine, 93);
        QCOMPARE(h.lines[0].newLine, 93);
        QCOMPARE(h.lines[1].kind, DiffLineKind::Removed);
        QCOMPARE(h.lines[2].kind, DiffLineKind::Added);
        // Word-level diff highlights the renamed function token
        QVERIFY(!h.lines[1].wordHighlights.isEmpty());
        QVERIFY(!h.lines[2].wordHighlights.isEmpty());

        const QList<SplitDiffRow> split = GitDiffParser::buildSplitRows(h);
        QCOMPARE(split.size(), 4);
        QVERIFY(split[1].hasLeft && split[1].hasRight); // Paired modified line
        QVERIFY(!split[2].hasLeft && split[2].hasRight); // Extra inserted line on right only
    }

    void aiCommitContextAndCleaner()
    {
        QCOMPARE(AiCommitGenerator::cleanCommitMessage(QStringLiteral("<think>\nThinking...\n</think>\n\n`feat(git): add AI summary`")),
                 QStringLiteral("feat(git): add AI summary"));
        QCOMPARE(AiCommitGenerator::cleanCommitMessage(QStringLiteral("Commit message: \"Fix alignment bug\"\n\nMore details")),
                 QStringLiteral("Fix alignment bug"));
        QCOMPARE(AiCommitGenerator::cleanCommitMessage(QStringLiteral("```\n- Add sparkles button\n```")),
                 QStringLiteral("Add sparkles button"));

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        auto run = [&](const QStringList &args) {
            QProcess p;
            p.setWorkingDirectory(dir.path());
            p.start(QStringLiteral("git"), args);
            QVERIFY(p.waitForFinished() && p.exitCode() == 0);
        };
        run({QStringLiteral("init"), QStringLiteral("-q")});
        run({QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Dev")});
        run({QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("dev@example.invalid")});

        // Initial commit so recentCommits is populated
        {
            QFile f(dir.filePath(QStringLiteral("app.py")));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("def run():\n    return 1\n");
        }
        run({QStringLiteral("add"), QStringLiteral("app.py")});
        run({QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("feat: initial app")});

        // Clean working tree -> hasChanges == false
        const GitCommitContext cleanCtx = GitEngine::loadCommitContext(dir.path());
        QVERIFY(!cleanCtx.hasChanges);

        // Unstaged edit + lockfile (lockfile listed in statusSummary, skipped in diffText)
        {
            QFile f(dir.filePath(QStringLiteral("app.py")));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("def run():\n    return 42\n");
        }
        {
            QFile lf(dir.filePath(QStringLiteral("uv.lock")));
            QVERIFY(lf.open(QIODevice::WriteOnly));
            lf.write("huge lockfile content\n");
        }
        const GitCommitContext workingCtx = GitEngine::loadCommitContext(dir.path());
        QVERIFY(workingCtx.hasChanges);
        QVERIFY(!workingCtx.stagedOnly);
        QCOMPARE(workingCtx.recentCommits.size(), 1);
        QCOMPARE(workingCtx.recentCommits.first(), QStringLiteral("feat: initial app"));
        QVERIFY(workingCtx.statusSummary.contains(QStringLiteral("app.py")));
        QVERIFY(workingCtx.statusSummary.contains(QStringLiteral("uv.lock")));
        QVERIFY(workingCtx.diffText.contains(QStringLiteral("+    return 42")));
        QVERIFY(!workingCtx.diffText.contains(QStringLiteral("huge lockfile content")));

        // Stage app.py -> stagedOnly == true and focuses strictly on staged diff
        run({QStringLiteral("add"), QStringLiteral("app.py")});
        const GitCommitContext stagedCtx = GitEngine::loadCommitContext(dir.path());
        QVERIFY(stagedCtx.hasChanges);
        QVERIFY(stagedCtx.stagedOnly);
        QVERIFY(stagedCtx.statusSummary.contains(QStringLiteral("app.py")));
        QVERIFY(!stagedCtx.statusSummary.contains(QStringLiteral("uv.lock")));
        QVERIFY(stagedCtx.diffText.contains(QStringLiteral("+    return 42")));
    }
};

QTEST_GUILESS_MAIN(BlameTest)
#include "test_blame.moc"
