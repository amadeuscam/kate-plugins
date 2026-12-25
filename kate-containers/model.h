#pragma once

#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

struct PortInfo {
    QString ip;
    int privatePort = 0;
    int publicPort = 0;
    QString type;
};

struct ContainerInfo {
    QString id;
    QString name;
    QString image;
    QString state;
    QString status;
    QString command;
    QString project;
    QString service;
    QString workingDir;
    QString configFiles;
    qint64 created = 0;
    QList<PortInfo> ports;

    bool isRunning() const { return state == QLatin1String("running"); }
    bool isPaused() const { return state == QLatin1String("paused"); }
    bool isUnhealthy() const { return status.contains(QLatin1String("(unhealthy)")); }
    QString shortId() const { return id.left(12); }
};

struct ImageInfo {
    QString id;
    QStringList tags; // real tags only ("<none>:<none>" is filtered out)
    qint64 size = 0;
    qint64 created = 0;
    int containers = 0;

    bool dangling() const { return tags.isEmpty(); }
    QString shortId() const;
};

struct VolumeInfo {
    QString name;
    QString driver;
    QString mountpoint;
    QString createdAt;
};

struct NetworkInfo {
    QString id;
    QString name;
    QString driver;
    QString scope;
    bool builtin() const;
};

struct PodInfo {
    QString id;
    QString name;
    QString status;
    int containerCount = 0;
};

struct EngineSnapshot {
    QList<ContainerInfo> containers;
    QList<ImageInfo> images;
    QList<VolumeInfo> volumes;
    QList<NetworkInfo> networks;
    QList<PodInfo> pods;
    bool hasPods = false; // libpod pods endpoint is available (Podman only)
};

QList<ContainerInfo> parseContainers(const QJsonArray &array);
QList<ImageInfo> parseImages(const QJsonArray &array);
QList<VolumeInfo> parseVolumes(const QJsonObject &object);
QList<NetworkInfo> parseNetworks(const QJsonArray &array);
QList<PodInfo> parsePods(const QJsonArray &array);

QString humanSize(qint64 bytes);
QString humanAge(qint64 unixSeconds, qint64 nowUnixSeconds);
// "4317, 8080→80"; only published ports, deduplicated
QString portsSummary(const QList<PortInfo> &ports);
// "http://localhost:8080" for each published tcp port
QStringList publishedUrls(const QList<PortInfo> &ports);
