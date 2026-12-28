#pragma once

#include <QString>

struct ContainersSettings {
    QString backend = QStringLiteral("auto"); // auto | podman | docker
    QString socketPath;                       // empty = autodetect
    int tailLines = 500;
    int maxLogLines = 20000;
    bool autoRefresh = true;

    static ContainersSettings defaults() { return ContainersSettings{}; }
    static ContainersSettings load();
    void save() const;

    static QString rememberedComposeFile(const QString &project);
    static void setRememberedComposeFile(const QString &project, const QString &filePath);
    bool operator==(const ContainersSettings &o) const
    {
        return backend == o.backend && socketPath == o.socketPath && tailLines == o.tailLines && maxLogLines == o.maxLogLines
            && autoRefresh == o.autoRefresh;
    }
    bool operator!=(const ContainersSettings &o) const { return !(*this == o); }
};
