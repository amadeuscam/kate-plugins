#pragma once

#include <QColor>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QString>
#include <QTimer>

class GitStatusTracker : public QObject
{
    Q_OBJECT

public:
    enum class Status {
        None = 0,
        Modified,
        Added,
        Untracked,
        Deleted,
        Renamed,
        Conflict,
        DirModified,
        DirUntracked,
    };

    explicit GitStatusTracker(QObject *parent = nullptr);
    ~GitStatusTracker() override;

    void setRootPath(const QString &rootPath);
    QString rootPath() const { return m_rootPath; }
    QString gitTopLevel() const { return m_gitTopLevel; }

    void scheduleRefresh();
    void refreshNow();

    Status statusForPath(const QString &path) const;
    static QString badgeForStatus(Status status);
    static QColor colorForStatus(Status status, bool isDarkTheme);

    static QHash<QString, Status> parsePorcelainZ(const QByteArray &output, const QString &gitRoot);

Q_SIGNALS:
    void statusUpdated();

private:
    void resolveGitRootAndRun();
    void runGitStatus();

    QString m_rootPath;
    QString m_gitTopLevel;
    QHash<QString, Status> m_statuses;
    QPointer<QProcess> m_rootProc;
    QPointer<QProcess> m_statusProc;
    QTimer m_debounce;
};
