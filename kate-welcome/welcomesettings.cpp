#include "welcomesettings.h"

#include <QDir>
#include <QSettings>
#include <QtGlobal>

QString WelcomeSettings::configFilePath()
{
    const QString xdg = qEnvironmentVariable("XDG_CONFIG_HOME").trimmed();
    const QString base = xdg.isEmpty() ? (QDir::homePath() + QStringLiteral("/.config")) : xdg;
    return base + QStringLiteral("/kate-plugins/kate-welcome.conf");
}

WelcomeSettings WelcomeSettings::load()
{
    WelcomeSettings s;
    QSettings cfg(configFilePath(), QSettings::IniFormat);
    cfg.beginGroup(QStringLiteral("Welcome"));
    s.replaceDefaultWelcome = cfg.value(QStringLiteral("replaceDefaultWelcome"), s.replaceDefaultWelcome).toBool();
    s.trackCodingTime = cfg.value(QStringLiteral("trackCodingTime"), s.trackCodingTime).toBool();
    s.idleTimeoutMinutes = qBound(1, cfg.value(QStringLiteral("idleTimeoutMinutes"), s.idleTimeoutMinutes).toInt(), 15);
    s.topProjectsCount = qBound(3, cfg.value(QStringLiteral("topProjectsCount"), s.topProjectsCount).toInt(), 10);
    s.showEnvStatus = cfg.value(QStringLiteral("showEnvStatus"), s.showEnvStatus).toBool();
    s.showQuickNotes = cfg.value(QStringLiteral("showQuickNotes"), s.showQuickNotes).toBool();
    s.showNewsFeed = cfg.value(QStringLiteral("showNewsFeed"), s.showNewsFeed).toBool();
    s.hideTerminalOnStartup = cfg.value(QStringLiteral("hideTerminalOnStartup"), s.hideTerminalOnStartup).toBool();
    cfg.endGroup();
    return s;
}

void WelcomeSettings::save() const
{
    const QString path = configFilePath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSettings cfg(path, QSettings::IniFormat);
    cfg.beginGroup(QStringLiteral("Welcome"));
    cfg.setValue(QStringLiteral("replaceDefaultWelcome"), replaceDefaultWelcome);
    cfg.setValue(QStringLiteral("trackCodingTime"), trackCodingTime);
    cfg.setValue(QStringLiteral("idleTimeoutMinutes"), qBound(1, idleTimeoutMinutes, 15));
    cfg.setValue(QStringLiteral("topProjectsCount"), qBound(3, topProjectsCount, 10));
    cfg.setValue(QStringLiteral("showEnvStatus"), showEnvStatus);
    cfg.setValue(QStringLiteral("showQuickNotes"), showQuickNotes);
    cfg.setValue(QStringLiteral("showNewsFeed"), showNewsFeed);
    cfg.setValue(QStringLiteral("hideTerminalOnStartup"), hideTerminalOnStartup);
    cfg.endGroup();
    cfg.sync();
}
