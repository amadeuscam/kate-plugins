#pragma once

#include "engine.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>

bool isDockerfileName(const QString &fileName);
bool isComposeFileName(const QString &fileName);

struct ComposeCommand {
    QString program;
    QStringList baseArgs;
    bool valid() const { return !program.isEmpty(); }
    QString display() const { return (QStringList{program} + baseArgs).join(QLatin1Char(' ')); }
};

// podman: `podman-compose` if installed, otherwise `podman compose`; docker: `docker compose`, else `docker-compose`.
ComposeCommand resolveComposeCommand(Backend backend, const std::function<bool(const QString &)> &hasProgram);

// Args after the program: base + (-p project) + (-f file)... + verb args.
QStringList composeArguments(const ComposeCommand &cmd, const QString &project, const QStringList &files, const QStringList &verb);

// `config_files` label (comma separated, possibly relative) -> absolute paths.
QStringList resolveComposeFiles(const QString &configFilesLabel, const QString &workingDir);

// Looks for standard compose filenames (compose.yaml, docker-compose.yml, ...) inside `dir`.
QString findComposeFileInDir(const QString &dir);

// True when `files` is non-empty and every entry exists as a file on disk.
bool allComposeFilesExist(const QStringList &files);

QString shellQuote(const QString &s);

struct PortSpec {
    QString hostIp;
    QString hostPort; // empty = random
    int containerPort = 0;
    QString proto = QStringLiteral("tcp");
    bool valid = false;
    QString error;
};
// "8080:80", "127.0.0.1:8080:80/udp", "80"
PortSpec parsePortSpec(const QString &text);

struct RunOptions {
    QString image;
    QStringList env; // KEY=VALUE
    QStringList ports; // see parsePortSpec
    QString command;   // optional override, shell-like splitting
    bool autoRemove = false;
};
// Body for POST /containers/create. On failure returns an empty object and sets *error.
QJsonObject buildCreateBody(const RunOptions &opts, QString *error);
