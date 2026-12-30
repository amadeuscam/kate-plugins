#include "welcomestorage.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>
#include <algorithm>
#include <cmath>

double ProjectEntry::frecencyScore(qint64 nowSecs) const
{
    const double ageSecs = std::max<double>(0.0, static_cast<double>(nowSecs - lastOpenedSecs));
    const double ageDays = ageSecs / 86400.0;
    // Smooth half-life ~7 days: rewards both high visit frequency and recent usage
    const double decay = 1.0 / (1.0 + ageDays / 7.0);
    return (static_cast<double>(std::max(1, visitCount)) * 10.0 + 5.0) * decay;
}

QString WelcomeStorage::dataDirPath()
{
    const QString xdg = qEnvironmentVariable("XDG_CONFIG_HOME").trimmed();
    const QString base = xdg.isEmpty() ? (QDir::homePath() + QStringLiteral("/.config")) : xdg;
    return base + QStringLiteral("/kate-plugins");
}

QString WelcomeStorage::statsFilePath()
{
    return dataDirPath() + QStringLiteral("/kate-welcome-stats.json");
}

QString WelcomeStorage::notesFilePath()
{
    return dataDirPath() + QStringLiteral("/kate-welcome-notes.md");
}

QString WelcomeStorage::compactPath(const QString &absPath)
{
    if (absPath.isEmpty()) {
        return {};
    }
    const QString clean = QDir::cleanPath(absPath);
    const QString home = QDir::cleanPath(QDir::homePath());
    if (clean == home) {
        return QStringLiteral("~");
    }
    if (clean.startsWith(home + QLatin1Char('/'))) {
        return QStringLiteral("~/") + clean.mid(home.size() + 1);
    }
    return clean;
}

QString WelcomeStorage::formatDuration(int totalSeconds)
{
    const int s = std::max(0, totalSeconds);
    if (s < 60) {
        return s == 0 ? QStringLiteral("0m") : QStringLiteral("<1m");
    }
    const int totalMins = s / 60;
    const int hours = totalMins / 60;
    const int mins = totalMins % 60;
    if (hours <= 0) {
        return QStringLiteral("%1m").arg(mins);
    }
    if (mins == 0) {
        return QStringLiteral("%1h").arg(hours);
    }
    return QStringLiteral("%1h %2m").arg(hours).arg(mins);
}

QString WelcomeStorage::formatRelativeTime(qint64 unixSecs, qint64 nowSecs)
{
    if (unixSecs <= 0) {
        return {};
    }
    const qint64 now = (nowSecs > 0) ? nowSecs : QDateTime::currentSecsSinceEpoch();
    const qint64 diff = std::max<qint64>(0, now - unixSecs);
    if (diff < 60) {
        return QStringLiteral("just now");
    }
    if (diff < 3600) {
        return QStringLiteral("%1m ago").arg(diff / 60);
    }
    if (diff < 86400) {
        return QStringLiteral("%1h ago").arg(diff / 3600);
    }
    const qint64 days = diff / 86400;
    if (days < 30) {
        return QStringLiteral("%1d ago").arg(days);
    }
    return QStringLiteral("%1mo ago").arg(days / 30);
}

QString WelcomeStorage::normalizeLanguage(const QString &modeName, const QString &filePath)
{
    const QString m = modeName.trimmed();
    if (!m.isEmpty() && m.compare(QStringLiteral("Normal"), Qt::CaseInsensitive) != 0
        && m.compare(QStringLiteral("None"), Qt::CaseInsensitive) != 0) {
        if (m.contains(QStringLiteral("Python"), Qt::CaseInsensitive)) {
            return QStringLiteral("Python");
        }
        if (m.compare(QStringLiteral("C++"), Qt::CaseInsensitive) == 0
            || m.contains(QStringLiteral("ISO C++"), Qt::CaseInsensitive)) {
            return QStringLiteral("C++");
        }
        if (m.contains(QStringLiteral("Rust"), Qt::CaseInsensitive)) {
            return QStringLiteral("Rust");
        }
        if (m.contains(QStringLiteral("TypeScript"), Qt::CaseInsensitive)) {
            return QStringLiteral("TypeScript");
        }
        if (m.contains(QStringLiteral("JavaScript"), Qt::CaseInsensitive)) {
            return QStringLiteral("JavaScript");
        }
        if (m.contains(QStringLiteral("Markdown"), Qt::CaseInsensitive)) {
            return QStringLiteral("Markdown");
        }
        if (m.contains(QStringLiteral("CMake"), Qt::CaseInsensitive)) {
            return QStringLiteral("CMake");
        }
        if (m.contains(QStringLiteral("Bash"), Qt::CaseInsensitive) || m.contains(QStringLiteral("Shell"), Qt::CaseInsensitive)) {
            return QStringLiteral("Shell");
        }
        return m;
    }

    const QString ext = QFileInfo(filePath).suffix().toLower();
    static const QHash<QString, QString> kExtMap = {
        {QStringLiteral("py"), QStringLiteral("Python")},
        {QStringLiteral("ipynb"), QStringLiteral("Jupyter")},
        {QStringLiteral("cpp"), QStringLiteral("C++")},
        {QStringLiteral("cc"), QStringLiteral("C++")},
        {QStringLiteral("cxx"), QStringLiteral("C++")},
        {QStringLiteral("hpp"), QStringLiteral("C++")},
        {QStringLiteral("h"), QStringLiteral("C/C++")},
        {QStringLiteral("c"), QStringLiteral("C")},
        {QStringLiteral("rs"), QStringLiteral("Rust")},
        {QStringLiteral("js"), QStringLiteral("JavaScript")},
        {QStringLiteral("jsx"), QStringLiteral("JavaScript")},
        {QStringLiteral("ts"), QStringLiteral("TypeScript")},
        {QStringLiteral("tsx"), QStringLiteral("TypeScript")},
        {QStringLiteral("md"), QStringLiteral("Markdown")},
        {QStringLiteral("json"), QStringLiteral("JSON")},
        {QStringLiteral("yaml"), QStringLiteral("YAML")},
        {QStringLiteral("yml"), QStringLiteral("YAML")},
        {QStringLiteral("toml"), QStringLiteral("TOML")},
        {QStringLiteral("sh"), QStringLiteral("Shell")},
        {QStringLiteral("bash"), QStringLiteral("Shell")},
        {QStringLiteral("html"), QStringLiteral("HTML")},
        {QStringLiteral("css"), QStringLiteral("CSS")},
        {QStringLiteral("sql"), QStringLiteral("SQL")},
        {QStringLiteral("go"), QStringLiteral("Go")},
        {QStringLiteral("java"), QStringLiteral("Java")},
        {QStringLiteral("cmake"), QStringLiteral("CMake")},
        {QStringLiteral("pdf"), QStringLiteral("PDF")},
    };
    if (kExtMap.contains(ext)) {
        return kExtMap.value(ext);
    }
    if (QFileInfo(filePath).fileName().compare(QStringLiteral("CMakeLists.txt"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("CMake");
    }
    return QStringLiteral("Text");
}

WelcomeStatsData WelcomeStorage::loadStats(const QString &overridePath)
{
    WelcomeStatsData data;
    const QString path = overridePath.isEmpty() ? statsFilePath() : overridePath;
    QFile f(path);
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
        return data;
    }

    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) {
        return data;
    }
    const QJsonObject root = doc.object();
    data.totalTrackedSeconds = std::max(0, root.value(QStringLiteral("total_seconds")).toInt());

    const QJsonArray projArr = root.value(QStringLiteral("projects")).toArray();
    for (const QJsonValue &v : projArr) {
        const QJsonObject o = v.toObject();
        const QString p = QDir::cleanPath(o.value(QStringLiteral("path")).toString().trimmed());
        if (p.isEmpty()) {
            continue;
        }
        ProjectEntry e;
        e.path = p;
        e.displayName = o.value(QStringLiteral("name")).toString().trimmed();
        if (e.displayName.isEmpty()) {
            e.displayName = QFileInfo(p).fileName();
            if (e.displayName.isEmpty()) {
                e.displayName = p;
            }
        }
        e.visitCount = std::max(1, o.value(QStringLiteral("visits")).toInt(1));
        e.lastOpenedSecs = static_cast<qint64>(o.value(QStringLiteral("last_opened")).toDouble(0));
        e.pinned = o.value(QStringLiteral("pinned")).toBool(false);
        data.projects.insert(p, e);
    }

    const QJsonObject dailyObj = root.value(QStringLiteral("daily_seconds")).toObject();
    for (auto it = dailyObj.begin(); it != dailyObj.end(); ++it) {
        const int secs = it.value().toInt();
        if (secs > 0) {
            data.dailySeconds.insert(it.key(), secs);
        }
    }

    const QJsonObject langObj = root.value(QStringLiteral("language_seconds")).toObject();
    for (auto it = langObj.begin(); it != langObj.end(); ++it) {
        const int secs = it.value().toInt();
        if (secs > 0) {
            data.languageSeconds.insert(it.key(), secs);
        }
    }

    const QJsonArray hiddenArr = root.value(QStringLiteral("hidden_recent")).toArray();
    for (const QJsonValue &v : hiddenArr) {
        const QString s = v.toString().trimmed();
        if (!s.isEmpty()) {
            data.hiddenRecentFiles.append(s);
        }
    }

    const QJsonArray recentArr = root.value(QStringLiteral("recent_files")).toArray();
    for (const QJsonValue &v : recentArr) {
        const QJsonObject o = v.toObject();
        const QString p = QDir::cleanPath(o.value(QStringLiteral("path")).toString().trimmed());
        if (p.isEmpty()) {
            continue;
        }
        RecentFileEntry r;
        r.path = p;
        r.fileName = QFileInfo(p).fileName();
        r.dirDisplay = compactPath(QFileInfo(p).absolutePath());
        r.lastOpenedSecs = static_cast<qint64>(o.value(QStringLiteral("last_opened")).toDouble(0));
        r.exists = QFileInfo::exists(p);
        data.trackedRecent.append(r);
    }

    return data;
}

bool WelcomeStorage::saveStats(const WelcomeStatsData &data, const QString &overridePath)
{
    const QString path = overridePath.isEmpty() ? statsFilePath() : overridePath;
    QDir().mkpath(QFileInfo(path).absolutePath());

    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("local_only_no_telemetry"), true);
    root.insert(QStringLiteral("total_seconds"), data.totalTrackedSeconds);

    QJsonArray projArr;
    for (const ProjectEntry &e : data.projects) {
        QJsonObject o;
        o.insert(QStringLiteral("path"), e.path);
        o.insert(QStringLiteral("name"), e.displayName);
        o.insert(QStringLiteral("visits"), e.visitCount);
        o.insert(QStringLiteral("last_opened"), static_cast<double>(e.lastOpenedSecs));
        o.insert(QStringLiteral("pinned"), e.pinned);
        projArr.append(o);
    }
    root.insert(QStringLiteral("projects"), projArr);

    QJsonObject dailyObj;
    const QDate cutoff = QDate::currentDate().addDays(-45);
    for (auto it = data.dailySeconds.constBegin(); it != data.dailySeconds.constEnd(); ++it) {
        const QDate d = QDate::fromString(it.key(), Qt::ISODate);
        if (it.value() > 0 && (!d.isValid() || d >= cutoff)) {
            dailyObj.insert(it.key(), it.value());
        }
    }
    root.insert(QStringLiteral("daily_seconds"), dailyObj);

    QJsonObject langObj;
    for (auto it = data.languageSeconds.constBegin(); it != data.languageSeconds.constEnd(); ++it) {
        if (it.value() > 0) {
            langObj.insert(it.key(), it.value());
        }
    }
    root.insert(QStringLiteral("language_seconds"), langObj);

    QJsonArray hiddenArr;
    for (const QString &h : data.hiddenRecentFiles) {
        hiddenArr.append(h);
    }
    root.insert(QStringLiteral("hidden_recent"), hiddenArr);

    QJsonArray recentArr;
    const int limit = std::min<int>(40, static_cast<int>(data.trackedRecent.size()));
    for (int i = 0; i < limit; ++i) {
        const RecentFileEntry &r = data.trackedRecent.at(i);
        QJsonObject o;
        o.insert(QStringLiteral("path"), r.path);
        o.insert(QStringLiteral("last_opened"), static_cast<double>(r.lastOpenedSecs));
        recentArr.append(o);
    }
    root.insert(QStringLiteral("recent_files"), recentArr);

    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!f.commit()) {
        return false;
    }
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return true;
}

QString WelcomeStorage::loadNotes(const QString &overridePath)
{
    const QString path = overridePath.isEmpty() ? notesFilePath() : overridePath;
    QFile f(path);
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(f.readAll());
}

bool WelcomeStorage::saveNotes(const QString &notes, const QString &overridePath)
{
    const QString path = overridePath.isEmpty() ? notesFilePath() : overridePath;
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    f.write(notes.toUtf8());
    if (!f.commit()) {
        return false;
    }
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return true;
}

QList<ProjectEntry> WelcomeStorage::topProjects(const WelcomeStatsData &data, int maxCount, qint64 nowSecs)
{
    const qint64 now = (nowSecs > 0) ? nowSecs : QDateTime::currentSecsSinceEpoch();
    QList<ProjectEntry> list;
    list.reserve(data.projects.size());
    for (const ProjectEntry &e : data.projects) {
        if (QDir(e.path).exists()) {
            list.append(e);
        }
    }
    std::sort(list.begin(), list.end(), [now](const ProjectEntry &a, const ProjectEntry &b) {
        if (a.pinned != b.pinned) {
            return a.pinned;
        }
        const double sa = a.frecencyScore(now);
        const double sb = b.frecencyScore(now);
        if (std::abs(sa - sb) > 1e-6) {
            return sa > sb;
        }
        return a.lastOpenedSecs > b.lastOpenedSecs;
    });
    if (maxCount > 0 && list.size() > maxCount) {
        list = list.mid(0, maxCount);
    }
    return list;
}

QList<DailyActivity> WelcomeStorage::lastNDaysActivity(const WelcomeStatsData &data, int days, const QDate &today)
{
    const int n = std::max(1, days);
    QList<DailyActivity> out;
    out.reserve(n);
    for (int i = n - 1; i >= 0; --i) {
        const QDate d = today.addDays(-i);
        const QString key = d.toString(Qt::ISODate);
        out.append({d, data.dailySeconds.value(key, 0)});
    }
    return out;
}

QList<LanguageActivity> WelcomeStorage::topLanguages(const WelcomeStatsData &data, int maxCount)
{
    QList<LanguageActivity> list;
    for (auto it = data.languageSeconds.constBegin(); it != data.languageSeconds.constEnd(); ++it) {
        if (it.value() > 0) {
            list.append({it.key(), it.value()});
        }
    }
    std::sort(list.begin(), list.end(), [](const LanguageActivity &a, const LanguageActivity &b) {
        return a.seconds > b.seconds;
    });
    if (maxCount > 0 && list.size() > maxCount) {
        list = list.mid(0, maxCount);
    }
    return list;
}

void WelcomeStorage::recordProjectVisit(WelcomeStatsData &data, const QString &dirPath, qint64 nowSecs)
{
    const QString clean = QDir::cleanPath(dirPath.trimmed());
    if (clean.isEmpty() || !QDir(clean).exists()) {
        return;
    }
    const qint64 now = (nowSecs > 0) ? nowSecs : QDateTime::currentSecsSinceEpoch();
    auto it = data.projects.find(clean);
    if (it != data.projects.end()) {
        // Avoid double-counting rapid repeated signals within 60s
        if (now - it->lastOpenedSecs >= 60) {
            it->visitCount += 1;
        }
        it->lastOpenedSecs = std::max(it->lastOpenedSecs, now);
    } else {
        ProjectEntry e;
        e.path = clean;
        e.displayName = QFileInfo(clean).fileName();
        if (e.displayName.isEmpty()) {
            e.displayName = clean;
        }
        e.visitCount = 1;
        e.lastOpenedSecs = now;
        e.pinned = false;
        data.projects.insert(clean, e);
    }
}

void WelcomeStorage::setProjectPinned(WelcomeStatsData &data, const QString &dirPath, bool pinned)
{
    const QString clean = QDir::cleanPath(dirPath.trimmed());
    auto it = data.projects.find(clean);
    if (it != data.projects.end()) {
        it->pinned = pinned;
    }
}

void WelcomeStorage::removeProject(WelcomeStatsData &data, const QString &dirPath)
{
    data.projects.remove(QDir::cleanPath(dirPath.trimmed()));
}

void WelcomeStorage::recordRecentFile(WelcomeStatsData &data, const QString &filePath, qint64 nowSecs)
{
    const QString clean = QDir::cleanPath(filePath.trimmed());
    if (clean.isEmpty() || !QFileInfo::exists(clean)) {
        return;
    }
    const qint64 now = (nowSecs > 0) ? nowSecs : QDateTime::currentSecsSinceEpoch();
    data.hiddenRecentFiles.removeAll(clean);

    for (int i = 0; i < data.trackedRecent.size(); ++i) {
        if (data.trackedRecent.at(i).path == clean) {
            data.trackedRecent.removeAt(i);
            break;
        }
    }
    RecentFileEntry r;
    r.path = clean;
    r.fileName = QFileInfo(clean).fileName();
    r.dirDisplay = compactPath(QFileInfo(clean).absolutePath());
    r.lastOpenedSecs = now;
    r.exists = true;
    data.trackedRecent.prepend(r);
    if (data.trackedRecent.size() > 40) {
        data.trackedRecent = data.trackedRecent.mid(0, 40);
    }
}

void WelcomeStorage::addActiveSeconds(WelcomeStatsData &data, int seconds, const QString &language, const QDate &today)
{
    if (seconds <= 0) {
        return;
    }
    const QString dayKey = today.toString(Qt::ISODate);
    data.dailySeconds[dayKey] = data.dailySeconds.value(dayKey, 0) + seconds;
    data.totalTrackedSeconds += seconds;
    const QString lang = language.trimmed().isEmpty() ? QStringLiteral("Text") : language.trimmed();
    data.languageSeconds[lang] = data.languageSeconds.value(lang, 0) + seconds;
}

QList<RecentFileEntry> WelcomeStorage::parseKateRecentFiles(const QString &sessionFilePath)
{
    QList<RecentFileEntry> out;
    QFile f(sessionFilePath);
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
        return out;
    }

    bool inSection = false;
    QMap<int, QString> indexedPaths;
    static const QRegularExpression fileKeyRx(QStringLiteral("^File(\\d+)(?:\\[\\$e\\])?=(.+)$"));
    const QString home = QDir::homePath();

    while (!f.atEnd()) {
        const QString line = QString::fromUtf8(f.readLine()).trimmed();
        if (line.startsWith(QLatin1Char('['))) {
            inSection = (line == QLatin1String("[Recent Files]"));
            continue;
        }
        if (!inSection || line.isEmpty()) {
            continue;
        }
        const QRegularExpressionMatch m = fileKeyRx.match(line);
        if (!m.hasMatch()) {
            continue;
        }
        const int idx = m.captured(1).toInt();
        QString rawPath = m.captured(2).trimmed();
        rawPath.replace(QStringLiteral("$HOME"), home);
        if (rawPath.startsWith(QStringLiteral("file://"))) {
            rawPath = QUrl(rawPath).toLocalFile();
        }
        rawPath = QDir::cleanPath(rawPath);
        if (!rawPath.isEmpty()) {
            indexedPaths.insert(idx, rawPath);
        }
    }

    // Higher FileN index in KRecentFilesAction is more recent
    const QList<int> keys = indexedPaths.keys();
    for (int i = keys.size() - 1; i >= 0; --i) {
        const QString p = indexedPaths.value(keys.at(i));
        const QFileInfo fi(p);
        RecentFileEntry e;
        e.path = p;
        e.fileName = fi.fileName().isEmpty() ? p : fi.fileName();
        e.dirDisplay = compactPath(fi.absolutePath());
        e.exists = fi.exists();
        e.lastOpenedSecs = fi.exists() ? fi.lastModified().toSecsSinceEpoch() : 0;
        out.append(e);
    }
    return out;
}

QList<RecentFileEntry> WelcomeStorage::loadMergedRecentFiles(const WelcomeStatsData &data, int maxCount)
{
    QList<RecentFileEntry> merged;
    QSet<QString> seen;
    const QSet<QString> hidden(data.hiddenRecentFiles.cbegin(), data.hiddenRecentFiles.cend());

    auto appendUnique = [&](const RecentFileEntry &e) {
        if (e.path.isEmpty() || seen.contains(e.path) || hidden.contains(e.path)) {
            return;
        }
        // Only show files (skip folders here; folders live in Top Projects)
        if (QFileInfo(e.path).isDir()) {
            return;
        }
        seen.insert(e.path);
        RecentFileEntry copy = e;
        copy.exists = QFileInfo::exists(e.path);
        if (copy.exists) {
            merged.append(copy);
        }
    };

    for (const RecentFileEntry &r : data.trackedRecent) {
        appendUnique(r);
    }

    const QString dataLoc = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    const QString kateDir = dataLoc.isEmpty() ? (QDir::homePath() + QStringLiteral("/.local/share/kate")) : (dataLoc + QStringLiteral("/kate"));
    const QList<RecentFileEntry> anonRecent = parseKateRecentFiles(kateDir + QStringLiteral("/anonymous.katesession"));
    for (const RecentFileEntry &r : anonRecent) {
        appendUnique(r);
    }

    if (maxCount > 0 && merged.size() > maxCount) {
        merged = merged.mid(0, maxCount);
    }
    return merged;
}

QList<SavedSessionEntry> WelcomeStorage::loadSavedSessions()
{
    QList<SavedSessionEntry> out;
    const QString dataLoc = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    const QString sessDirPath = dataLoc.isEmpty()
        ? (QDir::homePath() + QStringLiteral("/.local/share/kate/sessions"))
        : (dataLoc + QStringLiteral("/kate/sessions"));
    const QDir sessDir(sessDirPath);
    if (!sessDir.exists()) {
        return out;
    }
    const QFileInfoList files = sessDir.entryInfoList({QStringLiteral("*.katesession")}, QDir::Files, QDir::Time);
    for (const QFileInfo &fi : files) {
        QString name = fi.completeBaseName();
        name = QUrl::fromPercentEncoding(name.toUtf8());
        if (name.isEmpty()) {
            continue;
        }
        out.append({name, fi.absoluteFilePath(), fi.lastModified().toSecsSinceEpoch()});
    }
    return out;
}

namespace {
QString findUpwardGitRoot(const QString &startDir)
{
    QDir d(startDir);
    if (!d.exists()) {
        return {};
    }
    const QString home = QDir::cleanPath(QDir::homePath());
    for (int depth = 0; depth < 12; ++depth) {
        if (d.exists(QStringLiteral(".git"))) {
            return QDir::cleanPath(d.absolutePath());
        }
        const QString cur = QDir::cleanPath(d.absolutePath());
        if (cur == home || !d.cdUp()) {
            break;
        }
    }
    return {};
}
} // namespace

void WelcomeStorage::bootstrapProjectsFromLocalConfig(WelcomeStatsData &data, qint64 nowSecs)
{
    if (!data.projects.isEmpty()) {
        return;
    }
    const qint64 now = (nowSecs > 0) ? nowSecs : QDateTime::currentSecsSinceEpoch();
    qint64 stamp = now;

    // 1. Seed from sibling local plugins (File Explorer & Kate GitStudio)
    {
        QSettings fe(dataDirPath() + QStringLiteral("/kate-file-explorer.conf"), QSettings::IniFormat);
        const QString lastRoot = fe.value(QStringLiteral("lastRoot")).toString().trimmed();
        if (!lastRoot.isEmpty() && QDir(lastRoot).exists()) {
            recordProjectVisit(data, lastRoot, stamp);
            stamp -= 120;
        }
    }
    {
        QSettings gb(dataDirPath() + QStringLiteral("/kate-git-blame.conf"), QSettings::IniFormat);
        const QString lastRepo = gb.value(QStringLiteral("lastRepoRoot")).toString().trimmed();
        if (!lastRepo.isEmpty() && QDir(lastRepo).exists()) {
            recordProjectVisit(data, lastRepo, stamp);
            stamp -= 120;
        }
    }

    // 2. Seed Git roots (or parent folders) from Kate's local Recent Files
    const QString dataLoc = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    const QString kateDir = dataLoc.isEmpty() ? (QDir::homePath() + QStringLiteral("/.local/share/kate")) : (dataLoc + QStringLiteral("/kate"));
    const QList<RecentFileEntry> recent = parseKateRecentFiles(kateDir + QStringLiteral("/anonymous.katesession"));
    for (const RecentFileEntry &r : recent) {
        if (!r.exists) {
            continue;
        }
        const QString parentDir = QFileInfo(r.path).absolutePath();
        const QString gitRoot = findUpwardGitRoot(parentDir);
        const QString candidate = gitRoot.isEmpty() ? parentDir : gitRoot;
        if (!candidate.isEmpty() && QDir(candidate).exists()) {
            if (!data.projects.contains(QDir::cleanPath(candidate))) {
                recordProjectVisit(data, candidate, stamp);
                stamp -= 120;
            }
        }
        if (data.projects.size() >= 8) {
            break;
        }
    }

    // 3. Also scan ~/Documents/repos or ~/Projects immediate git repos if still < 5
    if (data.projects.size() < 5) {
        const QStringList commonRoots = {
            QDir::homePath() + QStringLiteral("/Documents/repos"),
            QDir::homePath() + QStringLiteral("/Projects"),
            QDir::homePath() + QStringLiteral("/repos"),
        };
        for (const QString &base : commonRoots) {
            const QDir d(base);
            if (!d.exists()) {
                continue;
            }
            const QFileInfoList subdirs = d.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Time);
            for (const QFileInfo &sub : subdirs) {
                if (QDir(sub.absoluteFilePath()).exists(QStringLiteral(".git"))) {
                    const QString clean = QDir::cleanPath(sub.absoluteFilePath());
                    if (!data.projects.contains(clean)) {
                        recordProjectVisit(data, clean, sub.lastModified().toSecsSinceEpoch());
                    }
                    if (data.projects.size() >= 6) {
                        break;
                    }
                }
            }
        }
    }
}
