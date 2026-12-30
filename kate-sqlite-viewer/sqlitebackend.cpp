#include "sqlitebackend.h"

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QUuid>
#include <algorithm>

SqliteBackend::SqliteBackend()
    : m_connName(QStringLiteral("kate_sqlite_%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)))
{
}

SqliteBackend::~SqliteBackend()
{
    close();
}

bool SqliteBackend::hasSqliteExtension(const QString &filePath)
{
    const QString lower = filePath.toLower();
    return lower.endsWith(QStringLiteral(".sqlite"))
        || lower.endsWith(QStringLiteral(".sqlite3"))
        || lower.endsWith(QStringLiteral(".db"))
        || lower.endsWith(QStringLiteral(".s3db"))
        || lower.endsWith(QStringLiteral(".sl3"));
}

bool SqliteBackend::isSqliteFile(const QString &filePath)
{
    if (filePath.isEmpty()) {
        return false;
    }
    const QFileInfo fi(filePath);
    if (!fi.exists() || !fi.isFile()) {
        return false;
    }
    // Empty file with explicit .sqlite/.sqlite3 extension can still be opened as a valid empty DB
    if (fi.size() == 0) {
        return hasSqliteExtension(filePath);
    }
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray header = f.read(16);
    static const QByteArray kMagic("SQLite format 3\0", 16);
    return header == kMagic;
}

QString SqliteBackend::quoteIdent(const QString &identifier)
{
    QString escaped = identifier;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

QString SqliteBackend::formatBytes(qint64 bytes)
{
    if (bytes < 1024) {
        return QStringLiteral("%1 B").arg(bytes);
    }
    if (bytes < 1024 * 1024) {
        return QStringLiteral("%1 KB").arg(static_cast<double>(bytes) / 1024.0, 0, 'f', 1);
    }
    if (bytes < 1024LL * 1024LL * 1024LL) {
        return QStringLiteral("%1 MB").arg(static_cast<double>(bytes) / (1024.0 * 1024.0), 0, 'f', 2);
    }
    return QStringLiteral("%1 GB").arg(static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0), 0, 'f', 2);
}

QString SqliteBackend::formatCellDisplay(const QVariant &v)
{
    if (!v.isValid() || v.isNull()) {
        return QStringLiteral("NULL");
    }
    if (v.typeId() == QMetaType::QByteArray) {
        const QByteArray ba = v.toByteArray();
        return QStringLiteral("<BLOB · %1>").arg(formatBytes(ba.size()));
    }
    QString s = v.toString();
    if (s.size() > 240) {
        s = s.left(237) + QStringLiteral("…");
    }
    s.replace(QLatin1Char('\n'), QStringLiteral(" ↵ "));
    s.replace(QLatin1Char('\r'), QString());
    return s;
}

bool SqliteBackend::open(const QString &filePath, bool readOnly, QString *errorOut)
{
    close();
    if (filePath.isEmpty() || !QFileInfo::exists(filePath)) {
        if (errorOut) {
            *errorOut = QStringLiteral("Database file does not exist: %1").arg(filePath);
        }
        return false;
    }

    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connName);
    db.setDatabaseName(filePath);
    QStringList opts;
    opts << QStringLiteral("QSQLITE_BUSY_TIMEOUT=3000");
    if (readOnly) {
        opts << QStringLiteral("QSQLITE_OPEN_READONLY");
    }
    db.setConnectOptions(opts.join(QLatin1Char(';')));

    if (!db.open()) {
        if (errorOut) {
            *errorOut = db.lastError().text();
        }
        db = QSqlDatabase();
        QSqlDatabase::removeDatabase(m_connName);
        return false;
    }

    m_filePath = filePath;
    m_readOnly = readOnly;
    m_open = true;
    return true;
}

void SqliteBackend::close()
{
    if (m_open || QSqlDatabase::contains(m_connName)) {
        {
            QSqlDatabase db = QSqlDatabase::database(m_connName, false);
            if (db.isOpen()) {
                db.close();
            }
        }
        QSqlDatabase::removeDatabase(m_connName);
    }
    m_open = false;
}

bool SqliteBackend::isOpen() const
{
    return m_open && QSqlDatabase::contains(m_connName);
}

SqliteSchema SqliteBackend::loadSchema()
{
    SqliteSchema schema;
    schema.filePath = m_filePath;
    schema.fileSizeBytes = QFileInfo(m_filePath).size();

    if (!isOpen()) {
        schema.error = QStringLiteral("Database is not open.");
        return schema;
    }

    QSqlDatabase db = QSqlDatabase::database(m_connName, false);

    auto runScalar = [&](const QString &sql) -> QVariant {
        QSqlQuery q(db);
        if (q.exec(sql) && q.next()) {
            return q.value(0);
        }
        return {};
    };

    schema.sqliteVersion = runScalar(QStringLiteral("SELECT sqlite_version()")).toString();
    schema.journalMode = runScalar(QStringLiteral("PRAGMA journal_mode")).toString();
    schema.pageSize = runScalar(QStringLiteral("PRAGMA page_size")).toInt();
    schema.pageCount = runScalar(QStringLiteral("PRAGMA page_count")).toInt();

    QSqlQuery q(db);
    if (!q.exec(QStringLiteral(
            "SELECT type, name, tbl_name, sql FROM sqlite_master "
            "WHERE name NOT LIKE 'sqlite_%' "
            "ORDER BY type, name COLLATE NOCASE"))) {
        schema.error = q.lastError().text();
        return schema;
    }

    while (q.next()) {
        SqliteObjectInfo obj;
        obj.type = q.value(0).toString();
        obj.name = q.value(1).toString();
        obj.tableName = q.value(2).toString();
        obj.ddl = q.value(3).toString();

        if (obj.type == QLatin1String("table") || obj.type == QLatin1String("view")) {
            QSqlQuery colQ(db);
            if (colQ.exec(QStringLiteral("PRAGMA table_info(%1)").arg(quoteIdent(obj.name)))) {
                while (colQ.next()) {
                    SqliteColumnInfo col;
                    col.cid = colQ.value(0).toInt();
                    col.name = colQ.value(1).toString();
                    col.type = colQ.value(2).toString();
                    col.notNull = (colQ.value(3).toInt() != 0);
                    col.defaultValue = colQ.value(4).isNull() ? QString() : colQ.value(4).toString();
                    col.primaryKey = (colQ.value(5).toInt() != 0);
                    obj.columns.append(col);
                }
            }
            if (obj.type == QLatin1String("table")) {
                QSqlQuery cntQ(db);
                if (cntQ.exec(QStringLiteral("SELECT COUNT(*) FROM %1").arg(quoteIdent(obj.name))) && cntQ.next()) {
                    obj.rowCount = cntQ.value(0).toLongLong();
                }
                schema.tables.append(obj);
            } else {
                schema.views.append(obj);
            }
        } else if (obj.type == QLatin1String("index")) {
            schema.indexes.append(obj);
        } else if (obj.type == QLatin1String("trigger")) {
            schema.triggers.append(obj);
        }
    }

    schema.valid = true;
    return schema;
}

SqliteQueryResult SqliteBackend::loadTablePage(const QString &tableName,
                                               int pageIndex,
                                               int pageSize,
                                               const QString &searchFilter,
                                               const QString &sortColumn,
                                               bool sortDesc)
{
    SqliteQueryResult res;
    res.isSelect = true;
    if (!isOpen() || tableName.isEmpty()) {
        res.error = QStringLiteral("Invalid table query.");
        return res;
    }

    QSqlDatabase db = QSqlDatabase::database(m_connName, false);
    const QString quotedTable = quoteIdent(tableName);

    // Fetch column names safely via PRAGMA table_info
    QStringList cols;
    {
        QSqlQuery cq(db);
        if (cq.exec(QStringLiteral("PRAGMA table_info(%1)").arg(quotedTable))) {
            while (cq.next()) {
                cols.append(cq.value(1).toString());
            }
        }
    }

    QString whereSql;
    const QString needle = searchFilter.trimmed();
    const bool hasFilter = !needle.isEmpty() && !cols.isEmpty();
    if (hasFilter) {
        QStringList clauses;
        for (const QString &c : cols) {
            clauses.append(QStringLiteral("CAST(%1 AS TEXT) LIKE ?").arg(quoteIdent(c)));
        }
        whereSql = QStringLiteral(" WHERE ") + clauses.join(QStringLiteral(" OR "));
    }

    QString orderSql;
    if (!sortColumn.isEmpty() && cols.contains(sortColumn)) {
        orderSql = QStringLiteral(" ORDER BY %1 %2").arg(quoteIdent(sortColumn), sortDesc ? QStringLiteral("DESC") : QStringLiteral("ASC"));
    }

    const int safeLimit = qBound(10, pageSize, 2000);
    const int safeOffset = std::max(0, pageIndex) * safeLimit;

    QElapsedTimer timer;
    timer.start();

    // 1. Total matching row count
    {
        QSqlQuery cntQ(db);
        cntQ.prepare(QStringLiteral("SELECT COUNT(*) FROM %1%2").arg(quotedTable, whereSql));
        if (hasFilter) {
            const QString likeArg = QLatin1Char('%') + needle + QLatin1Char('%');
            for (int i = 0; i < cols.size(); ++i) {
                cntQ.addBindValue(likeArg);
            }
        }
        if (cntQ.exec() && cntQ.next()) {
            res.totalMatchingRows = cntQ.value(0).toLongLong();
        }
    }

    // 2. Fetch page rows
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT * FROM %1%2%3 LIMIT ? OFFSET ?").arg(quotedTable, whereSql, orderSql));
    if (hasFilter) {
        const QString likeArg = QLatin1Char('%') + needle + QLatin1Char('%');
        for (int i = 0; i < cols.size(); ++i) {
            q.addBindValue(likeArg);
        }
    }
    q.addBindValue(safeLimit);
    q.addBindValue(safeOffset);

    if (!q.exec()) {
        res.error = q.lastError().text();
        res.elapsedMs = static_cast<double>(timer.nsecsElapsed()) / 1e6;
        return res;
    }

    const QSqlRecord rec = q.record();
    const int colCount = rec.count();
    res.columns.reserve(colCount);
    for (int i = 0; i < colCount; ++i) {
        res.columns.append(rec.fieldName(i));
    }

    while (q.next()) {
        QVariantList row;
        row.reserve(colCount);
        for (int i = 0; i < colCount; ++i) {
            row.append(q.value(i));
        }
        res.rows.append(row);
    }

    res.elapsedMs = static_cast<double>(timer.nsecsElapsed()) / 1e6;
    res.ok = true;
    return res;
}

SqliteQueryResult SqliteBackend::executeSql(const QString &sql, int maxRows)
{
    SqliteQueryResult res;
    if (!isOpen()) {
        res.error = QStringLiteral("Database is not open.");
        return res;
    }
    const QString trimmed = sql.trimmed();
    if (trimmed.isEmpty()) {
        res.error = QStringLiteral("Enter an SQL query first.");
        return res;
    }

    QSqlDatabase db = QSqlDatabase::database(m_connName, false);
    QElapsedTimer timer;
    timer.start();

    QSqlQuery q(db);
    if (!q.exec(trimmed)) {
        res.error = q.lastError().text();
        res.elapsedMs = static_cast<double>(timer.nsecsElapsed()) / 1e6;
        return res;
    }

    res.isSelect = q.isSelect();
    if (res.isSelect) {
        const QSqlRecord rec = q.record();
        const int colCount = rec.count();
        res.columns.reserve(colCount);
        for (int i = 0; i < colCount; ++i) {
            res.columns.append(rec.fieldName(i));
        }
        const int limit = std::max(1, maxRows);
        while (q.next()) {
            if (res.rows.size() >= limit) {
                res.truncated = true;
                break;
            }
            QVariantList row;
            row.reserve(colCount);
            for (int i = 0; i < colCount; ++i) {
                row.append(q.value(i));
            }
            res.rows.append(row);
        }
        res.totalMatchingRows = res.rows.size();
    } else {
        res.affectedRows = std::max(0, q.numRowsAffected());
    }

    res.elapsedMs = static_cast<double>(timer.nsecsElapsed()) / 1e6;
    res.ok = true;
    return res;
}

QString SqliteBackend::exportCsv(const QStringList &columns, const QList<QVariantList> &rows)
{
    auto esc = [](const QString &s) {
        if (s.contains(QLatin1Char(',')) || s.contains(QLatin1Char('"'))
            || s.contains(QLatin1Char('\n')) || s.contains(QLatin1Char('\r'))) {
            QString copy = s;
            copy.replace(QLatin1Char('"'), QStringLiteral("\"\""));
            return QLatin1Char('"') + copy + QLatin1Char('"');
        }
        return s;
    };

    QStringList lines;
    lines.reserve(rows.size() + 1);
    QStringList hdr;
    for (const QString &c : columns) {
        hdr.append(esc(c));
    }
    lines.append(hdr.join(QLatin1Char(',')));

    for (const QVariantList &row : rows) {
        QStringList cells;
        cells.reserve(row.size());
        for (const QVariant &v : row) {
            if (!v.isValid() || v.isNull()) {
                cells.append(QString());
            } else if (v.typeId() == QMetaType::QByteArray) {
                cells.append(esc(QString::fromLatin1(v.toByteArray().toHex())));
            } else {
                cells.append(esc(v.toString()));
            }
        }
        lines.append(cells.join(QLatin1Char(',')));
    }
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

QString SqliteBackend::exportJson(const QStringList &columns, const QList<QVariantList> &rows)
{
    QJsonArray arr;
    for (const QVariantList &row : rows) {
        QJsonObject obj;
        const int n = std::min<int>(static_cast<int>(columns.size()), static_cast<int>(row.size()));
        for (int i = 0; i < n; ++i) {
            const QVariant &v = row.at(i);
            if (!v.isValid() || v.isNull()) {
                obj.insert(columns.at(i), QJsonValue::Null);
            } else if (v.typeId() == QMetaType::Bool) {
                obj.insert(columns.at(i), v.toBool());
            } else if (v.typeId() == QMetaType::Int || v.typeId() == QMetaType::LongLong || v.typeId() == QMetaType::UInt || v.typeId() == QMetaType::ULongLong) {
                obj.insert(columns.at(i), static_cast<qint64>(v.toLongLong()));
            } else if (v.typeId() == QMetaType::Double || v.typeId() == QMetaType::Float) {
                obj.insert(columns.at(i), v.toDouble());
            } else if (v.typeId() == QMetaType::QByteArray) {
                obj.insert(columns.at(i), QStringLiteral("0x") + QString::fromLatin1(v.toByteArray().toHex()));
            } else {
                obj.insert(columns.at(i), v.toString());
            }
        }
        arr.append(obj);
    }
    return QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Indented));
}
