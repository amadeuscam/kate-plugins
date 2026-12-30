#pragma once

#include <QDate>
#include <QHash>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

struct ProjectEntry {
    QString path;
    QString displayName;
    int visitCount = 1;
    qint64 lastOpenedSecs = 0;
    bool pinned = false;

    double frecencyScore(qint64 nowSecs) const;
};

struct RecentFileEntry {
    QString path;
    QString fileName;
    QString dirDisplay;
    qint64 lastOpenedSecs = 0;
    bool exists = true;
};

struct SavedSessionEntry {
    QString name;
    QString filePath;
    qint64 lastModifiedSecs = 0;
};

struct DailyActivity {
    QDate date;
    int seconds = 0;
};

struct LanguageActivity {
    QString language;
    int seconds = 0;
};

struct WelcomeStatsData {
    QHash<QString, ProjectEntry> projects;   // cleanPath -> entry
    QMap<QString, int> dailySeconds;         // "yyyy-MM-dd" -> active seconds
    QMap<QString, int> languageSeconds;      // "Python" -> active seconds (rolling 30d / total)
    QStringList hiddenRecentFiles;           // user-dismissed recent files
    QList<RecentFileEntry> trackedRecent;    // files opened while plugin active
    int totalTrackedSeconds = 0;
};

class WelcomeStorage {
public:
    static QString dataDirPath();
    static QString statsFilePath();
    static QString notesFilePath();

    static WelcomeStatsData loadStats(const QString &overridePath = {});
    static bool saveStats(const WelcomeStatsData &data, const QString &overridePath = {});

    static QString loadNotes(const QString &overridePath = {});
    static bool saveNotes(const QString &notes, const QString &overridePath = {});

    // Pure helpers (unit-tested directly)
    static QString compactPath(const QString &absPath);
    static QString formatDuration(int totalSeconds);
    static QString formatRelativeTime(qint64 unixSecs, qint64 nowSecs = 0);
    static QString normalizeLanguage(const QString &modeName, const QString &filePath);

    static QList<ProjectEntry> topProjects(const WelcomeStatsData &data, int maxCount, qint64 nowSecs = 0);
    static QList<DailyActivity> lastNDaysActivity(const WelcomeStatsData &data, int days = 7, const QDate &today = QDate::currentDate());
    static QList<LanguageActivity> topLanguages(const WelcomeStatsData &data, int maxCount = 6);

    static void recordProjectVisit(WelcomeStatsData &data, const QString &dirPath, qint64 nowSecs = 0);
    static void setProjectPinned(WelcomeStatsData &data, const QString &dirPath, bool pinned);
    static void removeProject(WelcomeStatsData &data, const QString &dirPath);
    static void recordRecentFile(WelcomeStatsData &data, const QString &filePath, qint64 nowSecs = 0);
    static void addActiveSeconds(WelcomeStatsData &data, int seconds, const QString &language, const QDate &today = QDate::currentDate());

    // Local Kate session & recent-files readers (100% local files on disk)
    static QList<RecentFileEntry> parseKateRecentFiles(const QString &sessionFilePath);
    static QList<RecentFileEntry> loadMergedRecentFiles(const WelcomeStatsData &data, int maxCount = 25);
    static QList<SavedSessionEntry> loadSavedSessions();
    static void bootstrapProjectsFromLocalConfig(WelcomeStatsData &data, qint64 nowSecs = 0);
};
