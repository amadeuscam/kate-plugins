#include "fileops.h"

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QMimeData>
#include <QUrl>

namespace FileOps
{

namespace
{
bool copyRecursively(const QString &srcPath, const QString &dstPath, QString *error)
{
    QFileInfo srcInfo(srcPath);
    if (!srcInfo.exists() && !srcInfo.isSymLink()) {
        if (error) {
            *error = QStringLiteral("Source does not exist: %1").arg(srcPath);
        }
        return false;
    }

    if (srcInfo.isSymLink()) {
        const QString target = srcInfo.symLinkTarget();
        if (!QFile::link(target, dstPath)) {
            if (error) {
                *error = QStringLiteral("Could not create symbolic link: %1").arg(dstPath);
            }
            return false;
        }
        return true;
    }

    if (srcInfo.isDir()) {
        if (!QDir().mkpath(dstPath)) {
            if (error) {
                *error = QStringLiteral("Could not create folder: %1").arg(dstPath);
            }
            return false;
        }
        QDir srcDir(srcPath);
        const QFileInfoList entries = srcDir.entryInfoList(QDir::NoDotAndDotDot | QDir::AllEntries | QDir::Hidden | QDir::System);
        for (const QFileInfo &entry : entries) {
            const QString childSrc = entry.absoluteFilePath();
            const QString childDst = QDir(dstPath).filePath(entry.fileName());
            if (!copyRecursively(childSrc, childDst, error)) {
                return false;
            }
        }
        return true;
    }

    if (!QFile::copy(srcPath, dstPath)) {
        if (error) {
            *error = QStringLiteral("Could not copy '%1' to '%2'.").arg(srcInfo.fileName(), dstPath);
        }
        return false;
    }
    return true;
}

bool removeEntryPermanently(const QString &path, QString *error)
{
    QFileInfo info(path);
    if (!info.exists() && !info.isSymLink()) {
        return true;
    }
    if (info.isDir() && !info.isSymLink()) {
        QDir dir(path);
        if (!dir.removeRecursively()) {
            if (error) {
                *error = QStringLiteral("Could not delete folder: %1").arg(path);
            }
            return false;
        }
        return true;
    }
    if (!QFile::remove(path)) {
        if (error) {
            *error = QStringLiteral("Could not delete file: %1").arg(path);
        }
        return false;
    }
    return true;
}

bool validateRelativeCreationPath(const QString &relativeName, QString *error)
{
    const QString trimmed = relativeName.trimmed();
    if (trimmed.isEmpty()) {
        if (error) {
            *error = QStringLiteral("Name cannot be empty.");
        }
        return false;
    }
    if (QDir::isAbsolutePath(trimmed)) {
        if (error) {
            *error = QStringLiteral("Use a relative path inside the selected folder.");
        }
        return false;
    }
    const QStringList parts = trimmed.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        if (part == QLatin1String(".") || part == QLatin1String("..")) {
            if (error) {
                *error = QStringLiteral("Name contains invalid segments ('.' or '..').");
            }
            return false;
        }
    }
    return true;
}
} // namespace

QString normalizeCleanPath(const QString &path)
{
    if (path.isEmpty()) {
        return QString();
    }
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

bool isPathInsideOrEqual(const QString &candidate, const QString &ancestor)
{
    const QString cleanCand = normalizeCleanPath(candidate);
    const QString cleanAnc = normalizeCleanPath(ancestor);
    if (cleanCand.isEmpty() || cleanAnc.isEmpty()) {
        return false;
    }
    if (cleanCand == cleanAnc) {
        return true;
    }
    const QString prefix = cleanAnc.endsWith(QLatin1Char('/')) ? cleanAnc : (cleanAnc + QLatin1Char('/'));
    return cleanCand.startsWith(prefix);
}

QString uniqueDestinationPath(const QString &targetDir, const QString &baseName)
{
    QDir dir(targetDir);
    QString candidate = dir.filePath(baseName);
    if (!QFileInfo::exists(candidate) && !QFileInfo(candidate).isSymLink()) {
        return candidate;
    }

    QString stem = baseName;
    QString ext;
    const int dot = baseName.lastIndexOf(QLatin1Char('.'));
    // Preserve extension for regular files (but not leading dot like ".env")
    if (dot > 0 && dot < baseName.size() - 1) {
        stem = baseName.left(dot);
        ext = baseName.mid(dot);
    }

    candidate = dir.filePath(QStringLiteral("%1 copy%2").arg(stem, ext));
    if (!QFileInfo::exists(candidate) && !QFileInfo(candidate).isSymLink()) {
        return candidate;
    }

    for (int i = 2; i < 10000; ++i) {
        candidate = dir.filePath(QStringLiteral("%1 copy %2%3").arg(stem).arg(i).arg(ext));
        if (!QFileInfo::exists(candidate) && !QFileInfo(candidate).isSymLink()) {
            return candidate;
        }
    }
    return candidate;
}

QString createFile(const QString &baseDir, const QString &relativeName, QString *error)
{
    if (!validateRelativeCreationPath(relativeName, error)) {
        return QString();
    }
    const QString fullPath = QDir(baseDir).filePath(relativeName.trimmed());
    QFileInfo fi(fullPath);
    if (fi.exists() || fi.isSymLink()) {
        if (error) {
            *error = QStringLiteral("An item already exists at: %1").arg(fullPath);
        }
        return QString();
    }
    if (!QDir().mkpath(fi.absolutePath())) {
        if (error) {
            *error = QStringLiteral("Could not create parent folders for: %1").arg(fullPath);
        }
        return QString();
    }
    QFile f(fullPath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        if (error) {
            *error = QStringLiteral("Could not create file: %1").arg(f.errorString());
        }
        return QString();
    }
    f.close();
    return normalizeCleanPath(fullPath);
}

QString createFolder(const QString &baseDir, const QString &relativeName, QString *error)
{
    if (!validateRelativeCreationPath(relativeName, error)) {
        return QString();
    }
    const QString fullPath = QDir(baseDir).filePath(relativeName.trimmed());
    QFileInfo fi(fullPath);
    if (fi.exists() || fi.isSymLink()) {
        if (error) {
            *error = QStringLiteral("An item already exists at: %1").arg(fullPath);
        }
        return QString();
    }
    if (!QDir().mkpath(fullPath)) {
        if (error) {
            *error = QStringLiteral("Could not create folder: %1").arg(fullPath);
        }
        return QString();
    }
    return normalizeCleanPath(fullPath);
}

QString renamePath(const QString &oldPath, const QString &newName, QString *error)
{
    const QString trimmed = newName.trimmed();
    if (trimmed.isEmpty() || trimmed.contains(QLatin1Char('/')) || trimmed == QLatin1String(".") || trimmed == QLatin1String("..")) {
        if (error) {
            *error = QStringLiteral("Invalid name: '%1'.").arg(newName);
        }
        return QString();
    }
    QFileInfo oldInfo(oldPath);
    if (!oldInfo.exists() && !oldInfo.isSymLink()) {
        if (error) {
            *error = QStringLiteral("Does not exist: %1").arg(oldPath);
        }
        return QString();
    }
    const QString newPath = QDir(oldInfo.absolutePath()).filePath(trimmed);
    if (normalizeCleanPath(newPath) == normalizeCleanPath(oldPath)) {
        return normalizeCleanPath(oldPath);
    }
    if (QFileInfo::exists(newPath) || QFileInfo(newPath).isSymLink()) {
        if (error) {
            *error = QStringLiteral("An item named '%1' already exists.").arg(trimmed);
        }
        return QString();
    }
    if (!QDir().rename(oldPath, newPath)) {
        if (error) {
            *error = QStringLiteral("Could not rename '%1' to '%2'.").arg(oldInfo.fileName(), trimmed);
        }
        return QString();
    }
    return normalizeCleanPath(newPath);
}

QString copyEntry(const QString &srcPath, const QString &targetDir, QString *error, const QString &preferredName)
{
    QFileInfo srcInfo(srcPath);
    if (!srcInfo.exists() && !srcInfo.isSymLink()) {
        if (error) {
            *error = QStringLiteral("Source does not exist: %1").arg(srcPath);
        }
        return QString();
    }
    QFileInfo targetInfo(targetDir);
    if (!targetInfo.exists() || !targetInfo.isDir()) {
        if (error) {
            *error = QStringLiteral("Target folder does not exist: %1").arg(targetDir);
        }
        return QString();
    }
    if (srcInfo.isDir() && !srcInfo.isSymLink() && isPathInsideOrEqual(targetDir, srcPath)) {
        if (error) {
            *error = QStringLiteral("Cannot copy a folder into itself.");
        }
        return QString();
    }

    const QString baseName = preferredName.isEmpty() ? srcInfo.fileName() : preferredName;
    const QString dstPath = uniqueDestinationPath(targetDir, baseName);
    if (!copyRecursively(srcPath, dstPath, error)) {
        return QString();
    }
    return normalizeCleanPath(dstPath);
}

QString moveEntry(const QString &srcPath, const QString &targetDir, QString *error)
{
    QFileInfo srcInfo(srcPath);
    if (!srcInfo.exists() && !srcInfo.isSymLink()) {
        if (error) {
            *error = QStringLiteral("Source does not exist: %1").arg(srcPath);
        }
        return QString();
    }
    QFileInfo targetInfo(targetDir);
    if (!targetInfo.exists() || !targetInfo.isDir()) {
        if (error) {
            *error = QStringLiteral("Target folder does not exist: %1").arg(targetDir);
        }
        return QString();
    }
    if (normalizeCleanPath(srcInfo.absolutePath()) == normalizeCleanPath(targetDir)) {
        // Already in the target directory: no-op
        return normalizeCleanPath(srcPath);
    }
    if (srcInfo.isDir() && !srcInfo.isSymLink() && isPathInsideOrEqual(targetDir, srcPath)) {
        if (error) {
            *error = QStringLiteral("Cannot move a folder into itself.");
        }
        return QString();
    }

    const QString dstPath = QDir(targetDir).filePath(srcInfo.fileName());
    if (QFileInfo::exists(dstPath) || QFileInfo(dstPath).isSymLink()) {
        if (error) {
            *error = QStringLiteral("'%1' already exists in the target folder.").arg(srcInfo.fileName());
        }
        return QString();
    }

    // Fast atomic move on same filesystem
    if (QDir().rename(srcPath, dstPath)) {
        return normalizeCleanPath(dstPath);
    }

    // Cross-filesystem fallback: copy recursively, then remove source
    if (!copyRecursively(srcPath, dstPath, error)) {
        return QString();
    }
    if (!removeEntryPermanently(srcPath, error)) {
        return QString();
    }
    return normalizeCleanPath(dstPath);
}

QString duplicateEntry(const QString &srcPath, QString *error)
{
    QFileInfo srcInfo(srcPath);
    if (!srcInfo.exists() && !srcInfo.isSymLink()) {
        if (error) {
            *error = QStringLiteral("Does not exist: %1").arg(srcPath);
        }
        return QString();
    }
    const QString dstPath = uniqueDestinationPath(srcInfo.absolutePath(), srcInfo.fileName());
    if (!copyRecursively(srcPath, dstPath, error)) {
        return QString();
    }
    return normalizeCleanPath(dstPath);
}

bool trashEntries(const QStringList &paths, QString *error)
{
    for (const QString &path : paths) {
        if (!QFileInfo::exists(path) && !QFileInfo(path).isSymLink()) {
            continue;
        }
        if (!QFile::moveToTrash(path)) {
            if (error) {
                *error = QStringLiteral("Could not move to Trash: %1").arg(path);
            }
            return false;
        }
    }
    return true;
}

bool deleteEntriesPermanently(const QStringList &paths, QString *error)
{
    for (const QString &path : paths) {
        if (!removeEntryPermanently(path, error)) {
            return false;
        }
    }
    return true;
}

QMimeData *createClipboardMimeData(const QStringList &paths, bool cut)
{
    auto *mime = new QMimeData();
    QList<QUrl> urls;
    QStringList gnomeLines;
    gnomeLines.append(cut ? QStringLiteral("cut") : QStringLiteral("copy"));
    for (const QString &p : paths) {
        const QString clean = normalizeCleanPath(p);
        if (clean.isEmpty()) {
            continue;
        }
        const QUrl url = QUrl::fromLocalFile(clean);
        urls.append(url);
        gnomeLines.append(url.toString(QUrl::FullyEncoded));
    }
    mime->setUrls(urls);
    mime->setText(paths.join(QLatin1Char('\n')));
    // KDE / Dolphin cut indicator
    mime->setData(QStringLiteral("application/x-kde-cutselection"), cut ? QByteArrayLiteral("1") : QByteArrayLiteral("0"));
    // GNOME / GTK / VS Code / Electron file clipboard format
    mime->setData(QStringLiteral("x-special/gnome-copied-files"), gnomeLines.join(QLatin1Char('\n')).toUtf8());
    return mime;
}

void writePathsToClipboard(const QStringList &paths, bool cut)
{
    if (QClipboard *cb = QApplication::clipboard()) {
        cb->setMimeData(createClipboardMimeData(paths, cut));
    }
}

QPair<QStringList, bool> readPathsFromMimeData(const QMimeData *mime)
{
    QStringList paths;
    bool cut = false;
    if (!mime) {
        return {paths, false};
    }

    if (mime->hasFormat(QStringLiteral("application/x-kde-cutselection"))) {
        const QByteArray val = mime->data(QStringLiteral("application/x-kde-cutselection")).trimmed();
        if (val == "1") {
            cut = true;
        }
    }

    if (mime->hasFormat(QStringLiteral("x-special/gnome-copied-files"))) {
        const QString raw = QString::fromUtf8(mime->data(QStringLiteral("x-special/gnome-copied-files")));
        const QStringList lines = raw.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        if (!lines.isEmpty()) {
            if (lines.first().trimmed() == QLatin1String("cut")) {
                cut = true;
            }
            for (int i = 1; i < lines.size(); ++i) {
                const QUrl u(lines.at(i).trimmed());
                if (u.isLocalFile()) {
                    const QString local = normalizeCleanPath(u.toLocalFile());
                    if (!local.isEmpty() && !paths.contains(local)) {
                        paths.append(local);
                    }
                }
            }
        }
    }

    if (paths.isEmpty() && mime->hasUrls()) {
        for (const QUrl &u : mime->urls()) {
            if (u.isLocalFile()) {
                const QString local = normalizeCleanPath(u.toLocalFile());
                if (!local.isEmpty() && !paths.contains(local)) {
                    paths.append(local);
                }
            }
        }
    }

    return {paths, cut};
}

QPair<QStringList, bool> readPathsFromClipboard()
{
    if (const QClipboard *cb = QApplication::clipboard()) {
        return readPathsFromMimeData(cb->mimeData());
    }
    return {{}, false};
}

} // namespace FileOps
