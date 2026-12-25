#pragma once

#include <QList>
#include <QString>
#include <QStringList>

struct PythonEnv {
    QString name;        // e.g. ".venv", "my-conda-env", "System Python"
    QString pythonPath;  // e.g. "/path/to/.venv/bin/python"
    QString venvDir;     // e.g. "/path/to/.venv" (empty for system python)
    QString version;     // e.g. "3.13.2"
    QString kind;        // "uv" | "venv" | "conda" | "pyenv" | "system" | "custom"
    bool isProjectLocal = false;

    QString displayLabel() const;
};

namespace EnvDetector
{

QString normalizePath(const QString &path);
bool parsePyvenvCfg(const QString &cfgPath, QString *versionOut = nullptr, QString *kindOut = nullptr);
QString detectVersionFast(const QString &pythonPath, const QString &venvDir = QString());
QString detectVersionExact(const QString &pythonPath);
QString activationCommand(const PythonEnv &env);
QList<PythonEnv> discoverEnvironments(const QString &projectRoot, const QStringList &customPaths = {});
PythonEnv inspectInterpreter(const QString &pythonPath, const QString &projectRoot = QString(), const QString &fallbackKind = QStringLiteral("custom"));

} // namespace EnvDetector
