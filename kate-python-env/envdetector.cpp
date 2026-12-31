#include "envdetector.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QTextStream>

QString PythonEnv::displayLabel() const
{
    QString base = name.isEmpty() ? QFileInfo(pythonPath).fileName() : name;
    if (!version.isEmpty()) {
        return QStringLiteral("%1 (%2)").arg(base, version);
    }
    return base;
}

namespace EnvDetector
{

namespace
{
QString findPythonInEnvDir(const QString &envDir)
{
    for (const QString &rel : {QStringLiteral("bin/python"), QStringLiteral("bin/python3")}) {
        const QString cand = QDir(envDir).filePath(rel);
        QFileInfo fi(cand);
        if (fi.exists() && fi.isExecutable() && !fi.isDir()) {
            return normalizePath(cand);
        }
    }
    return QString();
}

QString extractShortVersion(const QString &raw)
{
    static const QRegularExpression re(QStringLiteral(R"((\d+\.\d+(?:\.\d+)?))"));
    const auto m = re.match(raw);
    return m.hasMatch() ? m.captured(1) : QString();
}

QString detectVersionFromLibDir(const QString &venvDir)
{
    if (venvDir.isEmpty()) {
        return QString();
    }
    for (const QString &libName : {QStringLiteral("lib"), QStringLiteral("lib64")}) {
        QDir libDir(QDir(venvDir).filePath(libName));
        if (!libDir.exists()) {
            continue;
        }
        const QStringList entries = libDir.entryList({QStringLiteral("python3.*")}, QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QString &entry : entries) {
            const QString ver = extractShortVersion(entry);
            if (!ver.isEmpty()) {
                return ver;
            }
        }
    }
    return QString();
}

QString shellQuote(const QString &value)
{
    QString escaped = value;
    escaped.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
    return QStringLiteral("'%1'").arg(escaped);
}
} // namespace

QString normalizePath(const QString &path)
{
    if (path.isEmpty()) {
        return QString();
    }
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

bool parsePyvenvCfg(const QString &cfgPath, QString *versionOut, QString *kindOut)
{
    QFile f(cfgPath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return false;
    }

    QString version;
    QString kind = QStringLiteral("venv");
    QTextStream in(&f);
    while (!in.atEnd()) {
        const QString line = in.readLine().trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) {
            continue;
        }
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq <= 0) {
            continue;
        }
        const QString key = line.left(eq).trimmed().toLower();
        const QString val = line.mid(eq + 1).trimmed();
        if (key == QLatin1String("uv")) {
            kind = QStringLiteral("uv");
        } else if (key == QLatin1String("virtualenv")) {
            if (kind == QLatin1String("venv")) {
                kind = QStringLiteral("virtualenv");
            }
        } else if ((key == QLatin1String("version_info") || key == QLatin1String("version")) && version.isEmpty()) {
            version = extractShortVersion(val);
        }
    }

    if (versionOut) {
        *versionOut = version;
    }
    if (kindOut) {
        *kindOut = kind;
    }
    return true;
}

QString detectVersionFast(const QString &pythonPath, const QString &venvDir)
{
    if (!venvDir.isEmpty()) {
        QString ver;
        const QString cfg = QDir(venvDir).filePath(QStringLiteral("pyvenv.cfg"));
        if (parsePyvenvCfg(cfg, &ver, nullptr) && !ver.isEmpty()) {
            return ver;
        }
        ver = detectVersionFromLibDir(venvDir);
        if (!ver.isEmpty()) {
            return ver;
        }
    }
    // Try symlink target name (e.g. /usr/bin/python3 -> python3.14)
    QFileInfo fi(pythonPath);
    if (fi.isSymLink()) {
        const QString ver = extractShortVersion(QFileInfo(fi.symLinkTarget()).fileName());
        if (!ver.isEmpty()) {
            return ver;
        }
    }
    return extractShortVersion(fi.fileName());
}

QString detectVersionExact(const QString &pythonPath)
{
    if (pythonPath.isEmpty()) {
        return QString();
    }

    const QFileInfo fi(pythonPath);
    const QString cacheKey = fi.canonicalFilePath().isEmpty() ? pythonPath : fi.canonicalFilePath();
    const qint64 mtime = fi.exists() ? fi.lastModified().toMSecsSinceEpoch() : 0;

    static QMutex s_cacheMutex;
    static QHash<QString, QPair<qint64, QString>> s_versionCache;
    {
        QMutexLocker lock(&s_cacheMutex);
        const auto it = s_versionCache.constFind(cacheKey);
        if (it != s_versionCache.constEnd() && it.value().first == mtime) {
            return it.value().second;
        }
    }

    QProcess proc;
    proc.start(pythonPath, {QStringLiteral("--version")});
    if (!proc.waitForFinished(1500)) {
        proc.kill();
        return QString();
    }
    const QString out = QString::fromUtf8(proc.readAllStandardOutput() + proc.readAllStandardError());
    const QString ver = extractShortVersion(out);
    if (!ver.isEmpty()) {
        QMutexLocker lock(&s_cacheMutex);
        s_versionCache.insert(cacheKey, qMakePair(mtime, ver));
    }
    return ver;
}

QString activationCommand(const PythonEnv &env)
{
    if (env.kind == QLatin1String("conda") && !env.venvDir.isEmpty()) {
        return QStringLiteral("conda activate %1").arg(shellQuote(env.venvDir));
    }
    if (!env.venvDir.isEmpty()) {
        const QString activate = QDir(env.venvDir).filePath(QStringLiteral("bin/activate"));
        if (QFileInfo::exists(activate)) {
            return QStringLiteral("source %1").arg(shellQuote(activate));
        }
    }
    return QString();
}

PythonEnv inspectInterpreter(const QString &pythonPath, const QString &projectRoot, const QString &fallbackKind)
{
    PythonEnv env;
    const QString cleanPy = normalizePath(pythonPath);
    env.pythonPath = cleanPy;
    env.kind = fallbackKind;

    QFileInfo pyInfo(cleanPy);
    QDir binDir = pyInfo.absoluteDir();
    if (binDir.dirName() == QLatin1String("bin") || binDir.dirName() == QLatin1String("Scripts")) {
        QDir parent = binDir;
        if (parent.cdUp()) {
            const QString candVenv = normalizePath(parent.absolutePath());
            const QString cfg = QDir(candVenv).filePath(QStringLiteral("pyvenv.cfg"));
            const QString condaMeta = QDir(candVenv).filePath(QStringLiteral("conda-meta"));
            if (QFileInfo::exists(cfg)) {
                env.venvDir = candVenv;
                QString ver, kind;
                parsePyvenvCfg(cfg, &ver, &kind);
                env.version = ver;
                env.kind = kind;
                env.name = QFileInfo(candVenv).fileName();
            } else if (QFileInfo(condaMeta).isDir()) {
                env.venvDir = candVenv;
                env.kind = QStringLiteral("conda");
                env.name = QFileInfo(candVenv).fileName();
            }
        }
    }

    if (env.version.isEmpty()) {
        env.version = detectVersionFast(cleanPy, env.venvDir);
    }
    if (env.name.isEmpty()) {
        env.name = (env.kind == QLatin1String("system")) ? QStringLiteral("System Python") : pyInfo.fileName();
    }
    if (!projectRoot.isEmpty() && !env.venvDir.isEmpty()) {
        const QString cleanRoot = normalizePath(projectRoot);
        const QString prefix = cleanRoot.endsWith(QLatin1Char('/')) ? cleanRoot : (cleanRoot + QLatin1Char('/'));
        if (env.venvDir.startsWith(prefix)) {
            env.isProjectLocal = true;
            const QString rel = QDir(cleanRoot).relativeFilePath(env.venvDir);
            if (!rel.isEmpty() && !rel.startsWith(QLatin1String(".."))) {
                env.name = rel;
            }
        }
    }
    return env;
}

QList<PythonEnv> discoverEnvironments(const QString &projectRoot, const QStringList &customPaths)
{
    QList<PythonEnv> result;
    QSet<QString> seen;

    auto addCandidate = [&](const QString &pyPath, const QString &kindHint, bool projectLocal, const QString &customName = QString()) {
        const QString clean = normalizePath(pyPath);
        if (clean.isEmpty()) {
            return;
        }
        QFileInfo fi(clean);
        if (!fi.exists() || !fi.isExecutable() || fi.isDir()) {
            return;
        }
        const QString key = (kindHint == QLatin1String("system"))
            ? normalizePath(fi.canonicalFilePath().isEmpty() ? clean : fi.canonicalFilePath())
            : clean;
        if (seen.contains(key)) {
            return;
        }
        seen.insert(key);

        PythonEnv env = inspectInterpreter(clean, projectRoot, kindHint);
        if (projectLocal) {
            env.isProjectLocal = true;
        }
        if (!customName.isEmpty()) {
            env.name = customName;
        }
        if (env.version.isEmpty()) {
            env.version = detectVersionExact(clean);
        }
        result.append(env);
    };

    // 1. Project-local virtual environments
    const QString cleanRoot = normalizePath(projectRoot);
    if (!cleanRoot.isEmpty() && QFileInfo(cleanRoot).isDir()) {
        const QDir rootDir(cleanRoot);
        for (const QString &name : {QStringLiteral(".venv"), QStringLiteral("venv"), QStringLiteral("env"), QStringLiteral(".env")}) {
            const QString envDir = rootDir.filePath(name);
            if (QFileInfo(envDir).isDir()) {
                const QString py = findPythonInEnvDir(envDir);
                if (!py.isEmpty()) {
                    addCandidate(py, QStringLiteral("venv"), true);
                }
            }
        }
        // Check 1-level child folders for nested .venv (common in monorepos like backend/.venv)
        const QFileInfoList subdirs = rootDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QFileInfo &sub : subdirs) {
            const QString subName = sub.fileName();
            if (subName == QLatin1String("node_modules") || subName == QLatin1String("build") || subName == QLatin1String("target")) {
                continue;
            }
            for (const QString &vname : {QStringLiteral(".venv"), QStringLiteral("venv")}) {
                const QString envDir = QDir(sub.absoluteFilePath()).filePath(vname);
                if (QFileInfo(envDir).isDir()) {
                    const QString py = findPythonInEnvDir(envDir);
                    if (!py.isEmpty()) {
                        addCandidate(py, QStringLiteral("venv"), true);
                    }
                }
            }
        }
    }

    // 2. Custom user-saved interpreters
    for (const QString &customPy : customPaths) {
        addCandidate(customPy, QStringLiteral("custom"), false);
    }

    // 3. Conda / Mamba / Micromamba environments
    const QString home = QDir::homePath();
    const QStringList condaRoots = {
        home + QStringLiteral("/.conda/envs"),
        home + QStringLiteral("/miniconda3/envs"),
        home + QStringLiteral("/anaconda3/envs"),
        home + QStringLiteral("/miniforge3/envs"),
        home + QStringLiteral("/mambaforge/envs"),
        home + QStringLiteral("/micromamba/envs"),
        QStringLiteral("/opt/conda/envs"),
    };
    for (const QString &envsDir : condaRoots) {
        QDir d(envsDir);
        if (!d.exists()) {
            continue;
        }
        const QFileInfoList entries = d.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QFileInfo &entry : entries) {
            const QString py = findPythonInEnvDir(entry.absoluteFilePath());
            if (!py.isEmpty()) {
                addCandidate(py, QStringLiteral("conda"), false, QStringLiteral("conda:%1").arg(entry.fileName()));
            }
        }
    }

    // 4. Pyenv versions
    QDir pyenvDir(home + QStringLiteral("/.pyenv/versions"));
    if (pyenvDir.exists()) {
        const QFileInfoList entries = pyenvDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QFileInfo &entry : entries) {
            const QString py = findPythonInEnvDir(entry.absoluteFilePath());
            if (!py.isEmpty()) {
                addCandidate(py, QStringLiteral("pyenv"), false, QStringLiteral("pyenv:%1").arg(entry.fileName()));
            }
        }
    }

    // 5. System Python interpreters
    const QString pathPy = QStandardPaths::findExecutable(QStringLiteral("python3"));
    if (!pathPy.isEmpty()) {
        addCandidate(pathPy, QStringLiteral("system"), false, QStringLiteral("System Python"));
    }
    for (const QString &sysPy : {QStringLiteral("/usr/bin/python3"), QStringLiteral("/usr/local/bin/python3")}) {
        addCandidate(sysPy, QStringLiteral("system"), false, QStringLiteral("System Python"));
    }

    return result;
}

} // namespace EnvDetector
