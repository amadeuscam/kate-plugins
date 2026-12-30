#pragma once

#include <QHash>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QThreadPool>

struct ProjectGitBadge {
    bool isGitRepo = false;
    QString branch;
    int dirtyCount = 0;
};

struct LocalEnvStatus {
    bool copilotChecked = false;
    bool copilotOnline = false;
    QString copilotModel;
    QString copilotProvider;

    bool containersChecked = false;
    bool containersAvailable = false;
    QString containerEngine; // "Podman" or "Docker"
    int runningContainers = 0;
};

class EnvStatusCollector : public QObject {
    Q_OBJECT
public:
    explicit EnvStatusCollector(QObject *parent = nullptr);
    ~EnvStatusCollector() override;

    void refreshProjectBadges(const QStringList &projectPaths);
    void refreshLocalEnvStatus();

    static ProjectGitBadge probeGitBadge(const QString &dirPath);

Q_SIGNALS:
    void projectBadgesReady(const QHash<QString, ProjectGitBadge> &badges);
    void localEnvStatusReady(const LocalEnvStatus &status);

private:
    void probeCopilotLocalhost();
    void probeLocalContainersSocket();

    QThreadPool m_pool;
    QNetworkAccessManager m_nam;
    LocalEnvStatus m_status;
    quint64 m_badgeGen = 0;
    quint64 m_envGen = 0;
};
