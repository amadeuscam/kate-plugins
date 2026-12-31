#pragma once

#include <QDateTime>
#include <QString>
#include <QVector>

namespace KateCopilotSessions
{

struct StoredContextBadge {
    QString kind; // "file", "selection", "agent"
    QString label;
};

struct StoredFileDiff {
    QString path;
    QString relPath;
    bool existedBefore = true;
    int startLine = 1;
    int endLine = 1;
    int addedLines = 0;
    int removedLines = 0;
    QString originalText;
    QString updatedText;
};

struct StoredTurn {
    QString role; // "user", "assistant", "error"
    QString content;
    QString modelLabel;
    QVector<StoredContextBadge> contextItems;
    QVector<StoredFileDiff> fileDiffs;
};

struct SessionSummary {
    QString id;
    QString title;
    QString summary;
    QStringList files;
    QString workspace;
    QString model;
    QString provider;
    qint64 createdAt = 0; // epoch secs
    qint64 updatedAt = 0; // epoch secs
    int messageCount = 0;
    int totalAdded = 0;
    int totalRemoved = 0;
};

struct SessionData {
    SessionSummary meta;
    QVector<StoredTurn> turns;
};

class SessionStore
{
public:
    explicit SessionStore(const QString &baseDir = QString());

    QString sessionsDir() const;

    QVector<SessionSummary> listSessions(const QString &workspaceFilter = QString()) const;
    bool loadSession(const QString &id, SessionData &out) const;
    bool saveSession(const SessionData &session) const;
    bool renameSession(const QString &id, const QString &newTitle) const;
    bool deleteSession(const QString &id) const;

    QString lastActiveSessionId(const QString &workspace = QString()) const;
    void setLastActiveSessionId(const QString &id, const QString &workspace = QString()) const;

    static QString normalizeWorkspaceKey(const QString &workspace);
    static bool workspacesMatch(const QString &a, const QString &b);
    static QString generateSessionId();
    static QString deriveTitleFromPrompt(const QString &prompt);
    static QString buildSummaryExcerpt(const QVector<StoredTurn> &turns, int maxWords = 50);
    static QStringList extractConsultedFiles(const QVector<StoredTurn> &turns);
    static QString formatRelativeTime(qint64 epochSecs);

private:
    QString sessionFilePath(const QString &id) const;
    QString stateFilePath() const;
    static QString sanitizeId(const QString &id);

    QString m_dir;
};

} // namespace KateCopilotSessions
