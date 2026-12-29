#include "blameparser.h"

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
};

QTEST_GUILESS_MAIN(BlameTest)
#include "test_blame.moc"
