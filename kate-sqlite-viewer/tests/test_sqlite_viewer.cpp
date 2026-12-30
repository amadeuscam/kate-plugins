#include "sqlitebackend.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

class SqliteBackendTest : public QObject {
    Q_OBJECT
private Q_SLOTS:
    void schemaPaginationFilteringSortingSqlAndExport()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dbPath = dir.filePath(QStringLiteral("sample.sqlite3"));
        {
            QFile empty(dbPath);
            QVERIFY(empty.open(QIODevice::WriteOnly));
        }
        QVERIFY(SqliteBackend::hasSqliteExtension(dbPath));
        QVERIFY(SqliteBackend::isSqliteFile(dbPath));

        SqliteBackend backend;
        QString err;
        QVERIFY2(backend.open(dbPath, false, &err), qPrintable(err));

        QVERIFY(backend.executeSql(
                           QStringLiteral("CREATE TABLE items ("
                                          "id INTEGER PRIMARY KEY, "
                                          "name TEXT NOT NULL, "
                                          "score REAL, "
                                          "meta TEXT, "
                                          "raw BLOB)"))
                    .ok);
        QVERIFY(backend.executeSql(
                           QStringLiteral("INSERT INTO items (id, name, score, meta, raw) VALUES "
                                          "(1, 'alpha', 9.5, '{\"tag\":\"ai\"}', X'DEADBEEF'), "
                                          "(2, 'beta', NULL, 'note, with \"quotes\"', NULL), "
                                          "(3, 'gamma', 4.2, 'plain', X'0102')"))
                    .ok);
        QVERIFY(backend.executeSql(QStringLiteral("CREATE VIEW top_items AS SELECT id, name FROM items WHERE score > 5")).ok);
        QVERIFY(backend.executeSql(QStringLiteral("CREATE INDEX idx_items_name ON items(name)")).ok);
        backend.close();

        // Reopen in safe Read-Only mode and verify magic header
        QVERIFY(SqliteBackend::isSqliteFile(dbPath));
        QVERIFY2(backend.open(dbPath, true, &err), qPrintable(err));

        const SqliteSchema schema = backend.loadSchema();
        QVERIFY(schema.valid);
        QCOMPARE(schema.tables.size(), 1);
        QCOMPARE(schema.tables[0].name, QStringLiteral("items"));
        QCOMPARE(schema.tables[0].rowCount, 3);
        QCOMPARE(schema.tables[0].columns.size(), 5);
        QVERIFY(schema.tables[0].columns[0].primaryKey);
        QCOMPARE(schema.views.size(), 1);
        QCOMPARE(schema.indexes.size(), 1);

        // Filtered & sorted table page
        const SqliteQueryResult filtered = backend.loadTablePage(QStringLiteral("items"), 0, 50, QStringLiteral("alpha"));
        QVERIFY(filtered.ok);
        QCOMPARE(filtered.totalMatchingRows, 1);
        QCOMPARE(filtered.rows.size(), 1);
        QCOMPARE(filtered.rows[0][1].toString(), QStringLiteral("alpha"));
        QCOMPARE(SqliteBackend::formatCellDisplay(filtered.rows[0][4]), QStringLiteral("<BLOB · 4 B>"));

        const SqliteQueryResult sorted = backend.loadTablePage(QStringLiteral("items"), 0, 50, {}, QStringLiteral("name"), true);
        QVERIFY(sorted.ok);
        QCOMPARE(sorted.rows.size(), 3);
        QCOMPARE(sorted.rows[0][1].toString(), QStringLiteral("gamma"));
        QCOMPARE(SqliteBackend::formatCellDisplay(sorted.rows[1][2]), QStringLiteral("NULL"));

        // Export CSV & JSON
        const QString csv = SqliteBackend::exportCsv(sorted.columns, sorted.rows);
        QVERIFY(csv.contains(QStringLiteral("id,name,score,meta,raw")));
        QVERIFY(csv.contains(QStringLiteral("\"note, with \"\"quotes\"\"\"")));

        const QString json = SqliteBackend::exportJson(filtered.columns, filtered.rows);
        QVERIFY(json.contains(QStringLiteral("\"name\": \"alpha\"")));
        QVERIFY(json.contains(QStringLiteral("0xdeadbeef")));

        // Read-only mode must reject writes safely
        const SqliteQueryResult blockedWrite = backend.executeSql(QStringLiteral("DELETE FROM items"));
        QVERIFY(!blockedWrite.ok);

        // Non-SQLite text file must be rejected by magic header check
        const QString txtPath = dir.filePath(QStringLiteral("fake.db"));
        QFile fake(txtPath);
        QVERIFY(fake.open(QIODevice::WriteOnly));
        fake.write("not a sqlite database file\n");
        fake.close();
        QVERIFY(!SqliteBackend::isSqliteFile(txtPath));
    }
};

QTEST_GUILESS_MAIN(SqliteBackendTest)
#include "test_sqlite_viewer.moc"
