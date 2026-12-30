#pragma once

#include <QList>
#include <QSqlDatabase>
#include <QString>
#include <QStringList>
#include <QVariant>

struct SqliteColumnInfo {
    int cid = 0;
    QString name;
    QString type;
    bool notNull = false;
    QString defaultValue;
    bool primaryKey = false;
};

struct SqliteObjectInfo {
    QString type; // "table", "view", "index", "trigger"
    QString name;
    QString tableName;
    QString ddl;
    qint64 rowCount = -1; // populated for tables/views
    QList<SqliteColumnInfo> columns;
};

struct SqliteSchema {
    bool valid = false;
    QString error;
    QString filePath;
    qint64 fileSizeBytes = 0;
    QString sqliteVersion;
    QString journalMode;
    int pageSize = 0;
    int pageCount = 0;
    QList<SqliteObjectInfo> tables;
    QList<SqliteObjectInfo> views;
    QList<SqliteObjectInfo> indexes;
    QList<SqliteObjectInfo> triggers;
};

struct SqliteQueryResult {
    bool ok = false;
    QString error;
    QStringList columns;
    QList<QVariantList> rows;
    qint64 totalMatchingRows = -1; // for paginated table queries
    int affectedRows = 0;
    double elapsedMs = 0.0;
    bool isSelect = false;
    bool truncated = false;
};

class SqliteBackend {
public:
    SqliteBackend();
    ~SqliteBackend();

    bool open(const QString &filePath, bool readOnly, QString *errorOut = nullptr);
    void close();
    bool isOpen() const;
    bool isReadOnly() const { return m_readOnly; }
    QString filePath() const { return m_filePath; }

    SqliteSchema loadSchema();
    SqliteQueryResult loadTablePage(const QString &tableName,
                                    int pageIndex,
                                    int pageSize,
                                    const QString &searchFilter = {},
                                    const QString &sortColumn = {},
                                    bool sortDesc = false);
    SqliteQueryResult executeSql(const QString &sql, int maxRows = 5000);

    // Pure helpers (unit-tested directly)
    static bool isSqliteFile(const QString &filePath);
    static bool hasSqliteExtension(const QString &filePath);
    static QString quoteIdent(const QString &identifier);
    static QString formatCellDisplay(const QVariant &v);
    static QString formatBytes(qint64 bytes);
    static QString exportCsv(const QStringList &columns, const QList<QVariantList> &rows);
    static QString exportJson(const QStringList &columns, const QList<QVariantList> &rows);

private:
    QString m_connName;
    QString m_filePath;
    bool m_readOnly = true;
    bool m_open = false;
};
