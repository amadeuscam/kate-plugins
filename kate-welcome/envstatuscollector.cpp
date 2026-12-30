#include "envstatuscollector.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QTimer>
#include <QUrl>
#include <QtConcurrent/QtConcurrentRun>
#include <unistd.h>

EnvStatusCollector::EnvStatusCollector(QObject *parent)
    : QObject(parent)
{
    m_pool.setMaxThreadCount(2);
}

EnvStatusCollector::~EnvStatusCollector()
{
    ++m_badgeGen;
    ++m_envGen;
    m_pool.waitForDone(1500);
}

ProjectGitBadge EnvStatusCollector::probeGitBadge(const QString &dirPath)
{
    ProjectGitBadge badge;
    if (dirPath.isEmpty() || !QDir(dirPath).exists()) {
        return badge;
    }

    // Fast check: look for .git in dir or ancestors (up to 4 levels) before spawning git
    QDir probe(dirPath);
    bool hasGit = false;
    for (int i = 0; i < 4; ++i) {
        if (probe.exists(QStringLiteral(".git"))) {
            hasGit = true;
            break;
        }
        if (!probe.cdUp()) {
            break;
        }
    }
    if (!hasGit) {
        return badge;
    }

    QProcess p;
    p.setWorkingDirectory(dirPath);
    p.start(QStringLiteral("git"),
            {QStringLiteral("--no-optional-locks"),
             QStringLiteral("status"),
             QStringLiteral("--porcelain=v2"),
             QStringLiteral("--branch"),
             QStringLiteral("--untracked-files=normal")});
    if (!p.waitForStarted(1500) || !p.waitForFinished(3500) || p.exitCode() != 0) {
        return badge;
    }

    badge.isGitRepo = true;
    const QList<QByteArray> lines = p.readAllStandardOutput().split('\n');
    for (const QByteArray &raw : lines) {
        if (raw.startsWith("# branch.head ")) {
            badge.branch = QString::fromUtf8(raw.mid(14)).trimmed();
            if (badge.branch == QLatin1String("(detached)")) {
                badge.branch = QStringLiteral("HEAD");
            }
        } else if (!raw.isEmpty() && !raw.startsWith('#')) {
            badge.dirtyCount += 1;
        }
    }
    return badge;
}

void EnvStatusCollector::refreshProjectBadges(const QStringList &projectPaths)
{
    const quint64 gen = ++m_badgeGen;
    QPointer<EnvStatusCollector> self(this);
    (void)QtConcurrent::run(&m_pool, [self, projectPaths, gen]() {
        QHash<QString, ProjectGitBadge> result;
        for (const QString &path : projectPaths) {
            if (!self || gen != self->m_badgeGen) {
                return;
            }
            result.insert(path, probeGitBadge(path));
        }
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, result, gen]() {
                if (self && gen == self->m_badgeGen) {
                    Q_EMIT self->projectBadgesReady(result);
                }
            },
            Qt::QueuedConnection);
    });
}

void EnvStatusCollector::refreshLocalEnvStatus()
{
    ++m_envGen;
    probeCopilotLocalhost();
    probeLocalContainersSocket();
}

void EnvStatusCollector::probeCopilotLocalhost()
{
    // Strictly localhost only (reads local Kate Copilot backend /health)
    QString host = QStringLiteral("127.0.0.1");
    int port = 17432;

    const QString xdg = qEnvironmentVariable("XDG_CONFIG_HOME").trimmed();
    const QString cfgPath = (xdg.isEmpty() ? (QDir::homePath() + QStringLiteral("/.config")) : xdg)
        + QStringLiteral("/kate-copilot/config.json");
    QFile cfgFile(cfgPath);
    if (cfgFile.exists() && cfgFile.open(QIODevice::ReadOnly)) {
        const QJsonObject srv = QJsonDocument::fromJson(cfgFile.readAll()).object().value(QStringLiteral("server")).toObject();
        const QString h = srv.value(QStringLiteral("host")).toString().trimmed();
        if (h == QLatin1String("127.0.0.1") || h == QLatin1String("localhost") || h == QLatin1String("::1")) {
            host = h;
        }
        if (srv.value(QStringLiteral("port")).toInt() > 0) {
            port = srv.value(QStringLiteral("port")).toInt();
        }
    }

    const quint64 gen = m_envGen;
    QNetworkRequest req(QUrl(QStringLiteral("http://%1:%2/health").arg(host).arg(port)));
    req.setTransferTimeout(1800);
    QNetworkReply *reply = m_nam.get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, gen]() {
        const bool ok = (reply->error() == QNetworkReply::NoError);
        const QByteArray body = reply->readAll();
        reply->deleteLater();
        if (gen != m_envGen) {
            return;
        }
        m_status.copilotChecked = true;
        m_status.copilotOnline = false;
        m_status.copilotModel.clear();
        m_status.copilotProvider.clear();
        if (ok) {
            const QJsonObject obj = QJsonDocument::fromJson(body).object();
            if (obj.value(QStringLiteral("status")).toString() == QLatin1String("ok")) {
                m_status.copilotOnline = true;
                const QJsonObject chat = obj.value(QStringLiteral("chat")).toObject();
                m_status.copilotModel = chat.value(QStringLiteral("model")).toString();
                m_status.copilotProvider = chat.value(QStringLiteral("provider")).toString();
            }
        }
        Q_EMIT localEnvStatusReady(m_status);
    });
}

void EnvStatusCollector::probeLocalContainersSocket()
{
    const quint64 gen = m_envGen;
    QPointer<EnvStatusCollector> self(this);

    (void)QtConcurrent::run(&m_pool, [self, gen]() {
        bool available = false;
        QString engine;
        int running = 0;

        const QString uid = QString::number(static_cast<unsigned long>(::getuid()));
        const QList<QPair<QString, QString>> candidates = {
            {QStringLiteral("/run/user/%1/podman/podman.sock").arg(uid), QStringLiteral("Podman")},
            {QStringLiteral("/run/podman/podman.sock"), QStringLiteral("Podman")},
            {QStringLiteral("/run/docker.sock"), QStringLiteral("Docker")},
            {QStringLiteral("/var/run/docker.sock"), QStringLiteral("Docker")},
        };

        QString sockPath;
        for (const auto &c : candidates) {
            if (QFileInfo::exists(c.first)) {
                sockPath = c.first;
                engine = c.second;
                break;
            }
        }

        if (!sockPath.isEmpty()) {
            QLocalSocket sock;
            sock.connectToServer(sockPath);
            if (sock.waitForConnected(800)) {
                const QByteArray httpReq = "GET /containers/json HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
                sock.write(httpReq);
                sock.flush();
                QByteArray resp;
                while (sock.waitForReadyRead(800)) {
                    resp.append(sock.readAll());
                    if (resp.size() > 512 * 1024) {
                        break;
                    }
                }
                const int bodyIdx = resp.indexOf("\r\n\r\n");
                if (bodyIdx > 0 && resp.startsWith("HTTP/1.")) {
                    QByteArray body = resp.mid(bodyIdx + 4);
                    // Handle chunked transfer encoding if present
                    const int arrStart = body.indexOf('[');
                    const int arrEnd = body.lastIndexOf(']');
                    if (arrStart >= 0 && arrEnd >= arrStart) {
                        const QJsonDocument doc = QJsonDocument::fromJson(body.mid(arrStart, arrEnd - arrStart + 1));
                        if (doc.isArray()) {
                            available = true;
                            running = doc.array().size();
                        }
                    }
                }
                sock.disconnectFromServer();
            }
        }

        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, gen, available, engine, running]() {
                if (!self || gen != self->m_envGen) {
                    return;
                }
                self->m_status.containersChecked = true;
                self->m_status.containersAvailable = available;
                self->m_status.containerEngine = engine;
                self->m_status.runningContainers = running;
                Q_EMIT self->localEnvStatusReady(self->m_status);
            },
            Qt::QueuedConnection);
    });
}
