#pragma once

#include <QPair>
#include <QString>
#include <QStringList>

class QMimeData;

namespace FileOps
{

struct MoveRecord {
    QString oldPath;
    QString newPath;
};

QString normalizeCleanPath(const QString &path);
bool isPathInsideOrEqual(const QString &candidate, const QString &ancestor);
QString uniqueDestinationPath(const QString &targetDir, const QString &baseName);

QString createFile(const QString &baseDir, const QString &relativeName, QString *error = nullptr);
QString createFolder(const QString &baseDir, const QString &relativeName, QString *error = nullptr);
QString renamePath(const QString &oldPath, const QString &newName, QString *error = nullptr);
QString copyEntry(const QString &srcPath, const QString &targetDir, QString *error = nullptr, const QString &preferredName = QString());
QString moveEntry(const QString &srcPath, const QString &targetDir, QString *error = nullptr);
QString duplicateEntry(const QString &srcPath, QString *error = nullptr);

bool trashEntries(const QStringList &paths, QString *error = nullptr);
bool deleteEntriesPermanently(const QStringList &paths, QString *error = nullptr);

QMimeData *createClipboardMimeData(const QStringList &paths, bool cut);
void writePathsToClipboard(const QStringList &paths, bool cut);
QPair<QStringList, bool> readPathsFromMimeData(const QMimeData *mime);
QPair<QStringList, bool> readPathsFromClipboard();

} // namespace FileOps
