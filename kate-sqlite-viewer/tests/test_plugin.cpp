#include "sqlitebackend.h"
#include "sqliteviewerwidget.h"

#include <KPluginFactory>
#include <KTextEditor/Plugin>

#include <QFile>
#include <QPluginLoader>
#include <QTemporaryDir>
#include <QtTest>

class SqlitePluginIntegrationTest : public QObject {
    Q_OBJECT
private Q_SLOTS:
    void loadsPluginAndOpensViewerWidget()
    {
        QPluginLoader loader(QStringLiteral(PLUGIN_PATH));
        QVERIFY2(loader.load(), qPrintable(loader.errorString()));

        auto *factory = qobject_cast<KPluginFactory *>(loader.instance());
        QVERIFY(factory != nullptr);

        auto *plugin = factory->create<KTextEditor::Plugin>(nullptr, QVariantList{});
        QVERIFY(plugin != nullptr);
        delete plugin;

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dbPath = dir.filePath(QStringLiteral("demo.sqlite3"));
        {
            QFile f(dbPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
        }
        SqliteBackend b;
        QVERIFY(b.open(dbPath, false));
        QVERIFY(b.executeSql(QStringLiteral("CREATE TABLE notes (id INTEGER PRIMARY KEY, body TEXT)")).ok);
        QVERIFY(b.executeSql(QStringLiteral("INSERT INTO notes VALUES (1, 'hello sqlite')")).ok);
        b.close();

        SqliteViewerWidget viewer(dbPath);
        viewer.resize(1000, 650);
        viewer.show();
        QTest::qWait(60);
        QCOMPARE(viewer.windowTitle(), QStringLiteral("demo.sqlite3"));
    }
};

QTEST_MAIN(SqlitePluginIntegrationTest)
#include "test_plugin.moc"
