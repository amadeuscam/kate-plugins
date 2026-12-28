#include "settings.h"

#include <QSettings>

ContainersSettings ContainersSettings::load()
{
    ContainersSettings s;
    QSettings cfg(QStringLiteral("kate-plugins"), QStringLiteral("kate-containers"));
    s.backend = cfg.value(QStringLiteral("backend"), s.backend).toString();
    if (s.backend != QLatin1String("podman") && s.backend != QLatin1String("docker")) {
        s.backend = QStringLiteral("auto");
    }
    s.socketPath = cfg.value(QStringLiteral("socketPath"), s.socketPath).toString();
    s.tailLines = qBound(0, cfg.value(QStringLiteral("tailLines"), s.tailLines).toInt(), 100000);
    s.maxLogLines = qBound(1000, cfg.value(QStringLiteral("maxLogLines"), s.maxLogLines).toInt(), 500000);
    s.autoRefresh = cfg.value(QStringLiteral("autoRefresh"), s.autoRefresh).toBool();
    return s;
}

void ContainersSettings::save() const
{
    QSettings cfg(QStringLiteral("kate-plugins"), QStringLiteral("kate-containers"));
    cfg.setValue(QStringLiteral("backend"), backend);
    cfg.setValue(QStringLiteral("socketPath"), socketPath);
    cfg.setValue(QStringLiteral("tailLines"), tailLines);
    cfg.setValue(QStringLiteral("maxLogLines"), maxLogLines);
    cfg.setValue(QStringLiteral("autoRefresh"), autoRefresh);
}

QString ContainersSettings::rememberedComposeFile(const QString &project)
{
    if (project.isEmpty()) {
        return QString();
    }
    QSettings cfg(QStringLiteral("kate-plugins"), QStringLiteral("kate-containers"));
    return cfg.value(QStringLiteral("composeFiles/") + project).toString();
}

void ContainersSettings::setRememberedComposeFile(const QString &project, const QString &filePath)
{
    if (project.isEmpty()) {
        return;
    }
    QSettings cfg(QStringLiteral("kate-plugins"), QStringLiteral("kate-containers"));
    if (filePath.isEmpty()) {
        cfg.remove(QStringLiteral("composeFiles/") + project);
    } else {
        cfg.setValue(QStringLiteral("composeFiles/") + project, filePath);
    }
}
