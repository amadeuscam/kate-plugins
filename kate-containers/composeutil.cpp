#include "composeutil.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QProcess>
#include <QRegularExpression>

bool isDockerfileName(const QString &fileName)
{
    const QString n = fileName.toLower();
    return n == QLatin1String("dockerfile") || n == QLatin1String("containerfile") || n.startsWith(QLatin1String("dockerfile."))
        || n.startsWith(QLatin1String("containerfile.")) || n.endsWith(QLatin1String(".dockerfile")) || n.endsWith(QLatin1String(".containerfile"));
}

bool isComposeFileName(const QString &fileName)
{
    static const QRegularExpression re(QStringLiteral("^(docker-|podman-)?compose(\\.[A-Za-z0-9_-]+)*\\.ya?ml$"),
                                       QRegularExpression::CaseInsensitiveOption);
    return re.match(fileName).hasMatch();
}

ComposeCommand resolveComposeCommand(Backend backend, const std::function<bool(const QString &)> &hasProgram)
{
    ComposeCommand c;
    if (backend == Backend::Docker) {
        if (hasProgram(QStringLiteral("docker"))) {
            c.program = QStringLiteral("docker");
            c.baseArgs = {QStringLiteral("compose")};
        } else if (hasProgram(QStringLiteral("docker-compose"))) {
            c.program = QStringLiteral("docker-compose");
        }
        return c;
    }
    if (hasProgram(QStringLiteral("podman-compose"))) {
        c.program = QStringLiteral("podman-compose");
    } else if (hasProgram(QStringLiteral("podman"))) {
        c.program = QStringLiteral("podman");
        c.baseArgs = {QStringLiteral("compose")};
    }
    return c;
}

QStringList composeArguments(const ComposeCommand &cmd, const QString &project, const QStringList &files, const QStringList &verb)
{
    QStringList args = cmd.baseArgs;
    if (!project.isEmpty()) {
        args << QStringLiteral("-p") << project;
    }
    for (const QString &f : files) {
        args << QStringLiteral("-f") << f;
    }
    args << verb;
    return args;
}

QStringList resolveComposeFiles(const QString &label, const QString &workingDir)
{
    QStringList out;
    const QString cleanWork = workingDir.isEmpty() ? QString() : QDir::cleanPath(workingDir);
    for (const QString &part : label.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const QString f = part.trimmed();
        if (f.isEmpty()) {
            continue;
        }
        if (QDir::isAbsolutePath(f) || cleanWork.isEmpty()) {
            out << QDir::cleanPath(f);
            continue;
        }
        const QString direct = QDir::cleanPath(QDir(cleanWork).absoluteFilePath(f));
        if (QFileInfo::exists(direct)) {
            out << direct;
            continue;
        }
        // podman-compose stores dirname(composeFile) in working_dir while keeping the CLI-relative
        // path in config_files (e.g. working_dir=.../proj/docker, config_files=docker/docker-compose.yml
        // or ../docker/docker-compose.yml).
        QString resolved;
        QDir ancestor(cleanWork);
        while (ancestor.cdUp()) {
            const QString cand = QDir::cleanPath(ancestor.absoluteFilePath(f));
            if (QFileInfo::exists(cand)) {
                resolved = cand;
                break;
            }
        }
        if (resolved.isEmpty()) {
            const QFileInfo relInfo(f);
            const QString inWorkDir = QDir::cleanPath(QDir(cleanWork).absoluteFilePath(relInfo.fileName()));
            if (QFileInfo::exists(inWorkDir)) {
                resolved = inWorkDir;
            } else {
                const QString relDir = QDir::cleanPath(relInfo.path());
                if (!relDir.isEmpty() && relDir != QLatin1String(".")
                    && (cleanWork == relDir || cleanWork.endsWith(QLatin1Char('/') + relDir))) {
                    resolved = inWorkDir;
                }
            }
        }
        out << (resolved.isEmpty() ? direct : resolved);
    }
    return out;
}

QString findComposeFileInDir(const QString &dir)
{
    if (dir.isEmpty()) {
        return QString();
    }
    const QDir d(QDir::cleanPath(dir));
    if (!d.exists()) {
        return QString();
    }
    static const QStringList candidates = {
        QStringLiteral("compose.yaml"),
        QStringLiteral("compose.yml"),
        QStringLiteral("docker-compose.yml"),
        QStringLiteral("docker-compose.yaml"),
        QStringLiteral("podman-compose.yml"),
        QStringLiteral("podman-compose.yaml"),
    };
    for (const QString &name : candidates) {
        const QString full = d.absoluteFilePath(name);
        if (QFileInfo(full).isFile()) {
            return QDir::cleanPath(full);
        }
    }
    return QString();
}

bool allComposeFilesExist(const QStringList &files)
{
    if (files.isEmpty()) {
        return false;
    }
    for (const QString &f : files) {
        if (!QFileInfo(f).isFile()) {
            return false;
        }
    }
    return true;
}

QString shellQuote(const QString &s)
{
    QString q = s;
    q.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
    return QLatin1Char('\'') + q + QLatin1Char('\'');
}

PortSpec parsePortSpec(const QString &text)
{
    PortSpec spec;
    QString t = text.trimmed();
    if (t.isEmpty()) {
        spec.error = QStringLiteral("puerto vacío");
        return spec;
    }
    const int slash = t.indexOf(QLatin1Char('/'));
    if (slash >= 0) {
        spec.proto = t.mid(slash + 1).toLower();
        t = t.left(slash);
        if (spec.proto != QLatin1String("tcp") && spec.proto != QLatin1String("udp") && spec.proto != QLatin1String("sctp")) {
            spec.error = QStringLiteral("protocolo desconocido en \"%1\"").arg(text.trimmed());
            return spec;
        }
    }
    const QStringList parts = t.split(QLatin1Char(':'));
    auto validPort = [](const QString &p, int *out) {
        bool ok = false;
        const int v = p.toInt(&ok);
        if (!ok || v < 1 || v > 65535) {
            return false;
        }
        if (out) {
            *out = v;
        }
        return true;
    };
    int container = 0;
    if (parts.size() == 1) {
        if (!validPort(parts[0], &container)) {
            spec.error = QStringLiteral("puerto inválido \"%1\"").arg(text.trimmed());
            return spec;
        }
    } else if (parts.size() == 2) {
        if ((!parts[0].isEmpty() && !validPort(parts[0], nullptr)) || !validPort(parts[1], &container)) {
            spec.error = QStringLiteral("puerto inválido \"%1\"").arg(text.trimmed());
            return spec;
        }
        spec.hostPort = parts[0];
    } else if (parts.size() == 3) {
        if ((!parts[1].isEmpty() && !validPort(parts[1], nullptr)) || !validPort(parts[2], &container)) {
            spec.error = QStringLiteral("puerto inválido \"%1\"").arg(text.trimmed());
            return spec;
        }
        spec.hostIp = parts[0];
        spec.hostPort = parts[1];
    } else {
        spec.error = QStringLiteral("formato de puerto no soportado \"%1\"").arg(text.trimmed());
        return spec;
    }
    spec.containerPort = container;
    spec.valid = true;
    return spec;
}

QJsonObject buildCreateBody(const RunOptions &opts, QString *error)
{
    if (opts.image.trimmed().isEmpty()) {
        if (error) {
            *error = QStringLiteral("Indica una imagen.");
        }
        return {};
    }
    QJsonObject body;
    body.insert(QStringLiteral("Image"), opts.image.trimmed());

    QJsonArray env;
    for (const QString &e : opts.env) {
        const QString t = e.trimmed();
        if (t.isEmpty()) {
            continue;
        }
        if (!t.contains(QLatin1Char('=')) || t.startsWith(QLatin1Char('='))) {
            if (error) {
                *error = QStringLiteral("Variable de entorno inválida \"%1\" (usa CLAVE=valor).").arg(t);
            }
            return {};
        }
        env.append(t);
    }
    if (!env.isEmpty()) {
        body.insert(QStringLiteral("Env"), env);
    }

    QJsonObject exposed;
    QJsonObject bindings;
    for (const QString &p : opts.ports) {
        if (p.trimmed().isEmpty()) {
            continue;
        }
        const PortSpec spec = parsePortSpec(p);
        if (!spec.valid) {
            if (error) {
                *error = QStringLiteral("Puerto inválido: %1").arg(spec.error);
            }
            return {};
        }
        const QString key = QStringLiteral("%1/%2").arg(spec.containerPort).arg(spec.proto);
        exposed.insert(key, QJsonObject());
        QJsonArray arr = bindings.value(key).toArray();
        QJsonObject b;
        b.insert(QStringLiteral("HostIp"), spec.hostIp);
        b.insert(QStringLiteral("HostPort"), spec.hostPort);
        arr.append(b);
        bindings.insert(key, arr);
    }
    if (!exposed.isEmpty()) {
        body.insert(QStringLiteral("ExposedPorts"), exposed);
    }

    QJsonObject host;
    if (!bindings.isEmpty()) {
        host.insert(QStringLiteral("PortBindings"), bindings);
    }
    if (opts.autoRemove) {
        host.insert(QStringLiteral("AutoRemove"), true);
    }
    if (!host.isEmpty()) {
        body.insert(QStringLiteral("HostConfig"), host);
    }

    if (!opts.command.trimmed().isEmpty()) {
        QJsonArray cmd;
        for (const QString &a : QProcess::splitCommand(opts.command)) {
            cmd.append(a);
        }
        body.insert(QStringLiteral("Cmd"), cmd);
    }
    return body;
}
