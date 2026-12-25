#include "todoscanner.h"

#include <QDir>
#include <QFile>
#include <QPluginLoader>
#include <QTemporaryDir>
#include <QtTest>

class TestTodoTree : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testMatchLines()
    {
        QString tag, msg;
        int col = -1;

        QVERIFY(TodoScanner::matchLine(QStringLiteral("    # TODO: refactor this loop"), &tag, &msg, &col));
        QCOMPARE(tag, QStringLiteral("TODO"));
        QCOMPARE(msg, QStringLiteral("refactor this loop"));
        QVERIFY(col > 0);

        QVERIFY(TodoScanner::matchLine(QStringLiteral("// FIXME(lucian): handle null pointer"), &tag, &msg, &col));
        QCOMPARE(tag, QStringLiteral("FIXME"));
        QCOMPARE(msg, QStringLiteral("handle null pointer"));

        QVERIFY(TodoScanner::matchLine(QStringLiteral("/* NOTE: keep sorted */"), &tag, &msg, &col));
        QCOMPARE(tag, QStringLiteral("NOTE"));
        QCOMPARE(msg, QStringLiteral("keep sorted"));

        QVERIFY(TodoScanner::matchLine(QStringLiteral("<!-- BUG: broken layout -->"), &tag, &msg, &col));
        QCOMPARE(tag, QStringLiteral("BUG"));
        QCOMPARE(msg, QStringLiteral("broken layout"));

        // Non-comment identifier should not match
        QVERIFY(!TodoScanner::matchLine(QStringLiteral("const todo_list = []"), &tag, &msg, &col));
    }

    void testParseRipgrepOutputAndFallbackScan()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QVERIFY(QDir().mkpath(tmp.filePath(QStringLiteral("src"))));

        {
            QFile f(tmp.filePath(QStringLiteral("src/app.py")));
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write("# TODO: add caching\nx = 1\n# HACK - temporary workaround\n");
        }
        {
            QFile ignored(tmp.filePath(QStringLiteral(".git/HEAD")));
            QVERIFY(QDir().mkpath(tmp.filePath(QStringLiteral(".git"))));
            QVERIFY(ignored.open(QIODevice::WriteOnly | QIODevice::Text));
            ignored.write("# TODO: should be skipped\n");
        }

        const auto items = TodoScanner::scanDirectorySync(tmp.path());
        QCOMPARE(items.size(), 2);
        QCOMPARE(items.at(0).tag, QStringLiteral("TODO"));
        QCOMPARE(items.at(0).line, 1);
        QCOMPARE(items.at(1).tag, QStringLiteral("HACK"));
        QCOMPARE(items.at(1).line, 3);

        const QByteArray rgOut = "src/app.py:1:3:# TODO: add caching\nsrc/app.py:3:3:# HACK - temporary workaround\n";
        const auto parsed = TodoScanner::parseRipgrepOutput(rgOut, tmp.path());
        QCOMPARE(parsed.size(), 2);
        QCOMPARE(parsed.at(0).relPath, QStringLiteral("src/app.py"));
        QCOMPARE(parsed.at(0).message, QStringLiteral("add caching"));
    }

    void testPluginBinaryLoads()
    {
        QPluginLoader loader(QStringLiteral(PLUGIN_PATH));
        QVERIFY2(loader.metaData().value(QStringLiteral("MetaData")).isObject(), qPrintable(loader.errorString()));
        const auto kplugin = loader.metaData().value(QStringLiteral("MetaData")).toObject().value(QStringLiteral("KPlugin")).toObject();
        QCOMPARE(kplugin.value(QStringLiteral("Name")).toString(), QStringLiteral("TODO Tree"));
    }
};

QTEST_MAIN(TestTodoTree)
#include "test_todo_tree.moc"
