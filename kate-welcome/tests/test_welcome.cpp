#include "codingtracker.h"
#include "envstatuscollector.h"
#include "newsfeedfetcher.h"
#include "welcomesettings.h"
#include "welcomestorage.h"

#include <QDate>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

class WelcomeTest : public QObject {
    Q_OBJECT
private Q_SLOTS:
    void formatHelpersAndLanguages()
    {
        QCOMPARE(WelcomeStorage::formatDuration(0), QStringLiteral("0m"));
        QCOMPARE(WelcomeStorage::formatDuration(35), QStringLiteral("<1m"));
        QCOMPARE(WelcomeStorage::formatDuration(300), QStringLiteral("5m"));
        QCOMPARE(WelcomeStorage::formatDuration(3600), QStringLiteral("1h"));
        QCOMPARE(WelcomeStorage::formatDuration(5040), QStringLiteral("1h 24m"));

        QCOMPARE(WelcomeStorage::normalizeLanguage(QStringLiteral("Python"), QStringLiteral("a.py")), QStringLiteral("Python"));
        QCOMPARE(WelcomeStorage::normalizeLanguage(QStringLiteral("Normal"), QStringLiteral("/tmp/test.rs")), QStringLiteral("Rust"));
        QCOMPARE(WelcomeStorage::normalizeLanguage(QStringLiteral("None"), QStringLiteral("/tmp/CMakeLists.txt")), QStringLiteral("CMake"));
        QCOMPARE(WelcomeStorage::normalizeLanguage(QStringLiteral("Normal"), QStringLiteral("/tmp/nb.ipynb")), QStringLiteral("Jupyter"));
    }

    void frecencyRankingAndPersistence()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const QString p1 = dir.filePath(QStringLiteral("alpha"));
        const QString p2 = dir.filePath(QStringLiteral("beta"));
        const QString p3 = dir.filePath(QStringLiteral("gamma"));
        QVERIFY(QDir().mkpath(p1));
        QVERIFY(QDir().mkpath(p2));
        QVERIFY(QDir().mkpath(p3));

        WelcomeStatsData data;
        const qint64 now = 1800000000;
        // alpha: 1 visit long ago, but pinned -> must be #1
        WelcomeStorage::recordProjectVisit(data, p1, now - 86400 * 14);
        WelcomeStorage::setProjectPinned(data, p1, true);

        // beta: 5 recent visits -> must beat gamma (1 recent visit)
        for (int i = 0; i < 5; ++i) {
            WelcomeStorage::recordProjectVisit(data, p2, now - 600 * (5 - i));
        }
        WelcomeStorage::recordProjectVisit(data, p3, now - 100);

        const QList<ProjectEntry> top = WelcomeStorage::topProjects(data, 5, now);
        QCOMPARE(top.size(), 3);
        QCOMPARE(top[0].path, QDir::cleanPath(p1));
        QVERIFY(top[0].pinned);
        QCOMPARE(top[1].path, QDir::cleanPath(p2));
        QCOMPARE(top[2].path, QDir::cleanPath(p3));

        // Coding activity & language breakdown
        const QDate today(2026, 12, 30);
        WelcomeStorage::addActiveSeconds(data, 1800, QStringLiteral("Python"), today);
        WelcomeStorage::addActiveSeconds(data, 900, QStringLiteral("C++"), today.addDays(-1));
        WelcomeStorage::addActiveSeconds(data, 600, QStringLiteral("Python"), today.addDays(-2));

        const auto days = WelcomeStorage::lastNDaysActivity(data, 7, today);
        QCOMPARE(days.size(), 7);
        QCOMPARE(days.last().date, today);
        QCOMPARE(days.last().seconds, 1800);
        QCOMPARE(days[5].seconds, 900);

        const auto langs = WelcomeStorage::topLanguages(data, 5);
        QCOMPARE(langs.size(), 2);
        QCOMPARE(langs[0].language, QStringLiteral("Python"));
        QCOMPARE(langs[0].seconds, 2400);
        QCOMPARE(langs[1].language, QStringLiteral("C++"));
        QCOMPARE(langs[1].seconds, 900);

        // Roundtrip JSON persistence
        const QString statsPath = dir.filePath(QStringLiteral("stats.json"));
        QVERIFY(WelcomeStorage::saveStats(data, statsPath));
        const WelcomeStatsData loaded = WelcomeStorage::loadStats(statsPath);
        QCOMPARE(loaded.projects.size(), 3);
        QCOMPARE(loaded.totalTrackedSeconds, 3300);
        QCOMPARE(loaded.languageSeconds.value(QStringLiteral("Python")), 2400);

        // Notes roundtrip
        const QString notesPath = dir.filePath(QStringLiteral("notes.md"));
        QVERIFY(WelcomeStorage::saveNotes(QStringLiteral("- [ ] Ship Kate Welcome\n"), notesPath));
        QCOMPARE(WelcomeStorage::loadNotes(notesPath), QStringLiteral("- [ ] Ship Kate Welcome\n"));
    }

    void parseKateRecentFilesFormat()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString sessPath = dir.filePath(QStringLiteral("anonymous.katesession"));
        QFile f(sessPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("[General]\nFoo=Bar\n\n"
                "[Recent Files]\n"
                "File1[$e]=$HOME/first.py\n"
                "File2[$e]=$HOME/second.cpp\n"
                "File10[$e]=$HOME/newest.rs\n"
                "Name1[$e]=first.py\n");
        f.close();

        const auto parsed = WelcomeStorage::parseKateRecentFiles(sessPath);
        QCOMPARE(parsed.size(), 3);
        // File10 is numerically highest -> first in MRU order
        QCOMPARE(parsed[0].fileName, QStringLiteral("newest.rs"));
        QCOMPARE(parsed[1].fileName, QStringLiteral("second.cpp"));
        QCOMPARE(parsed[2].fileName, QStringLiteral("first.py"));
        QVERIFY(parsed[0].path.startsWith(QDir::homePath()));
    }

    void probeGitBadgeOnRealRepo()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QProcess p;
        p.setWorkingDirectory(dir.path());
        p.start(QStringLiteral("git"), {QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"), QStringLiteral("main")});
        QVERIFY(p.waitForFinished() && p.exitCode() == 0);

        QFile f(dir.filePath(QStringLiteral("hello.py")));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("print('ok')\n");
        f.close();

        const ProjectGitBadge badge = EnvStatusCollector::probeGitBadge(dir.path());
        QVERIFY(badge.isGitRepo);
        QCOMPARE(badge.branch, QStringLiteral("main"));
        QCOMPARE(badge.dirtyCount, 1);
    }

    void parseRssAndAtomFeedsAndCache()
    {
        const QByteArray rssXml =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
            "<rss version=\"2.0\"><channel><title>HN</title>"
            "<item><title>New Open-Source LLM Runs on CPU</title>"
            "<link>https://example.com/llm-cpu</link>"
            "<pubDate>Wed, 30 Dec 2026 08:00:00 +0000</pubDate></item>"
            "<item><title>Rust 1.92 Compiler Speedups</title>"
            "<link>https://example.com/rust</link>"
            "<pubDate>Wed, 30 Dec 2026 07:00:00 +0000</pubDate></item>"
            "<item><title>Unsafe Link</title><link>javascript:alert(1)</link></item>"
            "</channel></rss>";

        const auto rssItems = NewsFeedFetcher::parseFeedXml(rssXml, QStringLiteral("HN"), QStringLiteral("Dev"), 5);
        QCOMPARE(rssItems.size(), 2); // Unsafe javascript: URL rejected
        QCOMPARE(rssItems[0].category, QStringLiteral("AI")); // Auto-classified via "LLM"
        QCOMPARE(rssItems[1].category, QStringLiteral("Dev"));
        QVERIFY(rssItems[0].publishedSecs > rssItems[1].publishedSecs);

        const QByteArray atomXml =
            "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
            "<feed xmlns=\"http://www.w3.org/2005/Atom\">"
            "<entry><title>Hugging Face Inference Update</title>"
            "<link rel=\"alternate\" href=\"https://huggingface.co/blog/test\"/>"
            "<updated>2026-12-30T09:00:00Z</updated></entry>"
            "</feed>";
        const auto atomItems = NewsFeedFetcher::parseFeedXml(atomXml, QStringLiteral("HF"), QStringLiteral("AI"), 5);
        QCOMPARE(atomItems.size(), 1);
        QCOMPARE(atomItems[0].url, QStringLiteral("https://huggingface.co/blog/test"));
        QCOMPARE(atomItems[0].category, QStringLiteral("AI"));

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString cachePath = dir.filePath(QStringLiteral("news.json"));
        QVERIFY(NewsFeedFetcher::saveCache(rssItems, 1800000500, cachePath));
        qint64 fetchedAt = 0;
        const auto loaded = NewsFeedFetcher::loadCache(&fetchedAt, cachePath);
        QCOMPARE(fetchedAt, 1800000500);
        QCOMPARE(loaded.size(), 2);
        QCOMPARE(loaded[0].title, rssItems[0].title);
    }
};

QTEST_GUILESS_MAIN(WelcomeTest)
#include "test_welcome.moc"
