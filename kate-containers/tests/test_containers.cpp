#include "ansi.h"
#include "composeutil.h"
#include "containerswidget.h"
#include "engine.h"
#include "logpanel.h"
#include "model.h"
#include "settings.h"

#include <KPluginFactory>
#include <KTextEditor/ConfigPage>
#include <KTextEditor/Plugin>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLineEdit>
#include <QLocalSocket>
#include <QPluginLoader>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest>

#include <memory>

namespace
{
QByteArray frame(int type, const QByteArray &payload)
{
    QByteArray f;
    f.append(char(type));
    f.append(char(0));
    f.append(char(0));
    f.append(char(0));
    const quint32 n = payload.size();
    f.append(char((n >> 24) & 0xff));
    f.append(char((n >> 16) & 0xff));
    f.append(char((n >> 8) & 0xff));
    f.append(char(n & 0xff));
    return f + payload;
}

ContainerEngine::Reply syncRequest(ContainerEngine &engine, const QByteArray &method, const QString &path, const QByteArray &body = QByteArray(), int timeoutMs = 15000)
{
    QEventLoop loop;
    ContainerEngine::Reply out;
    out.error = QStringLiteral("timeout");
    engine.request(method, path, body, [&](const ContainerEngine::Reply &r) {
        out = r;
        loop.quit();
    });
    QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
    loop.exec();
    return out;
}

QTreeWidgetItem *findItem(QTreeWidget *tree, int kind, const QString &id)
{
    QTreeWidgetItemIterator it(tree);
    while (*it) {
        if ((*it)->data(0, ContainersWidget::RoleKind).toInt() == kind && (*it)->data(0, ContainersWidget::RoleId).toString() == id) {
            return *it;
        }
        ++it;
    }
    return nullptr;
}

QTreeWidgetItem *findByText(QTreeWidget *tree, const QString &text)
{
    QTreeWidgetItemIterator it(tree);
    while (*it) {
        if ((*it)->text(0) == text) {
            return *it;
        }
        ++it;
    }
    return nullptr;
}

EngineSnapshot sampleSnapshot()
{
    const QByteArray containers = R"json([
      {"Id":"aaaaaaaaaaaa1111","Names":["/p1_db_1"],"Image":"docker.io/library/postgres:15","State":"running","Status":"Up 2 hours",
       "Created":1798137320,"Ports":[{"IP":"127.0.0.1","PrivatePort":5432,"PublicPort":5432,"Type":"tcp"}],
       "Labels":{"com.docker.compose.project":"p1","com.docker.compose.service":"db","com.docker.compose.project.working_dir":"/tmp/p1",
                 "com.docker.compose.project.config_files":"docker/docker-compose.yml"}},
      {"Id":"bbbbbbbbbbbb2222","Names":["/p1_web_1"],"Image":"localhost/p1_web:latest","State":"exited","Status":"Exited (0) 3 hours ago",
       "Created":1798137320,"Ports":[],"Labels":{"io.podman.compose.project":"p1","io.podman.compose.service":"web"}},
      {"Id":"cccccccccccc3333","Names":["/solo"],"Image":"nginx:alpine","State":"running","Status":"Up 5 minutes (unhealthy)",
       "Created":1798137320,"Ports":[{"IP":"0.0.0.0","PrivatePort":80,"PublicPort":8080,"Type":"tcp"},{"IP":"::","PrivatePort":80,"PublicPort":8080,"Type":"tcp"}],"Labels":{}}
    ])json";
    const QByteArray images = R"json([
      {"Id":"sha256:1111111111112222","RepoTags":["docker.io/library/postgres:15","docker.io/library/postgres:latest"],"Size":452000000,"Created":1798137320,"Containers":1},
      {"Id":"sha256:3333333333334444","RepoTags":["<none>:<none>"],"Size":1720000000,"Created":1798137320,"Containers":0},
      {"Id":"sha256:5555555555556666","RepoTags":null,"Size":44000000,"Created":1798137320,"Containers":0}
    ])json";
    const QByteArray volumes = R"json({"Volumes":[{"Name":"pgdata","Driver":"local","Mountpoint":"/x/pgdata","CreatedAt":"2026-12-24T10:00:00Z"}],"Warnings":[]})json";
    const QByteArray networks = R"json([{"Id":"n1","Name":"podman","Driver":"bridge","Scope":"local"},{"Id":"n2","Name":"p1_default","Driver":"bridge","Scope":"local"}])json";
    const QByteArray pods = R"json([{"Id":"pod1","Name":"mypod","Status":"Running","Containers":[{"Id":"x"},{"Id":"y"}]}])json";

    EngineSnapshot s;
    s.containers = parseContainers(QJsonDocument::fromJson(containers).array());
    s.images = parseImages(QJsonDocument::fromJson(images).array());
    s.volumes = parseVolumes(QJsonDocument::fromJson(volumes).object());
    s.networks = parseNetworks(QJsonDocument::fromJson(networks).array());
    s.pods = parsePods(QJsonDocument::fromJson(pods).array());
    s.hasPods = true;
    return s;
}
} // namespace

class TestContainers : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_cfgDir;

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_cfgDir.isValid());
        // never touch the user's real settings from tests
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, m_cfgDir.path());
    }

    // ------------------------------------------------------------ HTTP parser

    void testHttpContentLength()
    {
        HttpResponseParser p;
        int status = 0;
        QByteArray body;
        bool complete = false;
        p.onHeaders = [&](int s, const HttpResponseParser::Headers &) {
            status = s;
        };
        p.onBody = [&](const QByteArray &d) {
            body += d;
        };
        p.onComplete = [&]() {
            complete = true;
        };
        const QByteArray resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 11\r\n\r\n{\"a\":\"bcd\"}";
        for (char c : resp) {
            p.feed(QByteArray(1, c));
        }
        QVERIFY(complete);
        QVERIFY(p.isComplete());
        QCOMPARE(status, 200);
        QCOMPARE(body, QByteArray("{\"a\":\"bcd\"}"));
    }

    void testHttpChunkedByteWise()
    {
        HttpResponseParser p;
        QByteArray body;
        bool complete = false;
        HttpResponseParser::Headers hdrs;
        p.onHeaders = [&](int, const HttpResponseParser::Headers &h) {
            hdrs = h;
        };
        p.onBody = [&](const QByteArray &d) {
            body += d;
        };
        p.onComplete = [&]() {
            complete = true;
        };
        const QByteArray resp = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nX-Test: yes\r\n\r\n"
                                "5\r\nhello\r\n7;ext=1\r\n, world\r\n0\r\nTrailer: x\r\n\r\n";
        for (char c : resp) {
            QVERIFY(!complete);
            p.feed(QByteArray(1, c));
        }
        QVERIFY(complete);
        QCOMPARE(body, QByteArray("hello, world"));
        QCOMPARE(hdrs.value("x-test"), QByteArray("yes"));
    }

    void testHttpUntilCloseNoContentAndContinue()
    {
        {
            HttpResponseParser p;
            QByteArray body;
            bool complete = false;
            p.onBody = [&](const QByteArray &d) {
                body += d;
            };
            p.onComplete = [&]() {
                complete = true;
            };
            p.feed("HTTP/1.0 200 OK\r\n\r\nabc");
            p.feed("def");
            QVERIFY(!complete);
            p.connectionClosed();
            QVERIFY(complete);
            QCOMPARE(body, QByteArray("abcdef"));
        }
        {
            HttpResponseParser p;
            bool complete = false;
            p.onComplete = [&]() {
                complete = true;
            };
            p.feed("HTTP/1.1 204 No Content\r\nServer: x\r\n\r\n");
            QVERIFY(complete);
            QCOMPARE(p.status(), 204);
        }
        {
            HttpResponseParser p;
            int status = 0;
            bool complete = false;
            p.onHeaders = [&](int s, const HttpResponseParser::Headers &) {
                status = s;
            };
            p.onComplete = [&]() {
                complete = true;
            };
            p.feed("HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 201 Created\r\nContent-Length: 0\r\n\r\n");
            QVERIFY(complete);
            QCOMPARE(status, 201);
        }
        {
            HttpResponseParser p;
            p.feed("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nabc");
            p.connectionClosed();
            QVERIFY(p.hasError());
        }
        {
            HttpResponseParser p;
            p.feed("garbage\r\n\r\n");
            QVERIFY(p.hasError());
        }
    }

    // ------------------------------------------------------------ log demux / ANSI

    void testLogDemuxer()
    {
        const QByteArray stream = frame(1, "hello\n") + frame(2, "oops\n") + frame(1, QByteArray(300, 'x'));
        LogDemuxer d;
        QList<LogDemuxer::Frame> frames;
        for (char c : stream) {
            frames += d.feed(QByteArray(1, c));
        }
        QCOMPARE(frames.size(), 3);
        QCOMPARE(frames[0].stream, 1);
        QCOMPARE(frames[0].data, QByteArray("hello\n"));
        QCOMPARE(frames[1].stream, 2);
        QCOMPARE(frames[1].data, QByteArray("oops\n"));
        QCOMPARE(frames[2].data.size(), 300);

        LogDemuxer raw; // TTY container: no framing
        const auto rf = raw.feed("plain tty output\r\n");
        QCOMPARE(rf.size(), 1);
        QCOMPARE(rf[0].stream, 0);
        QCOMPARE(rf[0].data, QByteArray("plain tty output\r\n"));
        QVERIFY(raw.feed("more").first().data == "more");

        LogDemuxer partial; // header cut short then end of stream
        QVERIFY(partial.feed(QByteArray("\x01\x00\x00", 3)).isEmpty());
        QCOMPARE(partial.flush().size(), 1);
    }

    void testAnsiParser()
    {
        AnsiParser a;
        auto spans = a.parse(QStringLiteral("\x1b[31mred\x1b[0m plain"));
        QCOMPARE(spans.size(), 2);
        QCOMPARE(spans[0].text, QStringLiteral("red"));
        QCOMPARE(spans[0].format.foreground().color(), AnsiParser::paletteColor(1));
        QCOMPARE(spans[1].text, QStringLiteral(" plain"));
        QCOMPARE(spans[1].format.foreground().style(), Qt::NoBrush);

        // sequence split across chunks
        AnsiParser b;
        spans = b.parse(QStringLiteral("a\x1b[3"));
        QCOMPARE(spans.size(), 1);
        QCOMPARE(spans[0].text, QStringLiteral("a"));
        spans = b.parse(QStringLiteral("2mgreen"));
        QCOMPARE(spans.size(), 1);
        QCOMPARE(spans[0].text, QStringLiteral("green"));
        QCOMPARE(spans[0].format.foreground().color(), AnsiParser::paletteColor(2));

        // 256 / truecolor / bold / background; unknown CSI + OSC dropped
        AnsiParser c;
        spans = c.parse(QStringLiteral("\x1b[1;38;5;196mX\x1b[0m\x1b[38;2;10;20;30;48;5;21mY\x1b[2K\x1b]0;title\x07Z\x1b[0m"));
        QCOMPARE(spans.size(), 2); // "Y" and "Z" share a format, so they merge into one span
        QCOMPARE(spans[0].format.fontWeight(), int(QFont::Bold));
        QCOMPARE(spans[0].format.foreground().color(), AnsiParser::paletteColor(196));
        QCOMPARE(spans[1].format.foreground().color(), QColor(10, 20, 30));
        QCOMPARE(spans[1].format.background().color(), AnsiParser::paletteColor(21));
        QCOMPARE(spans[1].text, QStringLiteral("YZ")); // CSI 2K and the OSC title sequence were dropped
        QCOMPARE(AnsiParser::paletteColor(16), QColor(0, 0, 0));
        QCOMPARE(AnsiParser::paletteColor(231), QColor(255, 255, 255));
    }

    // ------------------------------------------------------------ compose / ports / model

    void testFileNameDetection()
    {
        for (const char *n : {"Dockerfile", "dockerfile", "Containerfile", "Dockerfile.prod", "api.Dockerfile", "web.containerfile"}) {
            QVERIFY2(isDockerfileName(QString::fromLatin1(n)), n);
        }
        for (const char *n : {"docker.txt", "main.py", "README.md", "Dockerfiles", "mydockerfile"}) {
            QVERIFY2(!isDockerfileName(QString::fromLatin1(n)), n);
        }
        for (const char *n : {"compose.yaml", "compose.yml", "docker-compose.yml", "docker-compose.override.yml", "podman-compose.yaml", "compose.prod.yaml", "Docker-Compose.YML"}) {
            QVERIFY2(isComposeFileName(QString::fromLatin1(n)), n);
        }
        for (const char *n : {"docker-compose.yml.bak", "my-compose.yml", "compose.txt", "composer.yaml", "values.yaml"}) {
            QVERIFY2(!isComposeFileName(QString::fromLatin1(n)), n);
        }
    }

    void testComposeCommandResolution()
    {
        auto has = [](QSet<QString> s) {
            return [s](const QString &p) {
                return s.contains(p);
            };
        };
        ComposeCommand c = resolveComposeCommand(Backend::Podman, has({QStringLiteral("podman"), QStringLiteral("podman-compose")}));
        QCOMPARE(c.program, QStringLiteral("podman-compose"));
        QVERIFY(c.baseArgs.isEmpty());
        c = resolveComposeCommand(Backend::Podman, has({QStringLiteral("podman")}));
        QCOMPARE(c.program, QStringLiteral("podman"));
        QCOMPARE(c.baseArgs, QStringList{QStringLiteral("compose")});
        QVERIFY(!resolveComposeCommand(Backend::Podman, has({})).valid());
        c = resolveComposeCommand(Backend::Docker, has({QStringLiteral("docker"), QStringLiteral("docker-compose")}));
        QCOMPARE(c.display(), QStringLiteral("docker compose"));
        c = resolveComposeCommand(Backend::Docker, has({QStringLiteral("docker-compose")}));
        QCOMPARE(c.program, QStringLiteral("docker-compose"));

        c = resolveComposeCommand(Backend::Docker, has({QStringLiteral("docker")}));
        QCOMPARE(composeArguments(c, QStringLiteral("proj"), {QStringLiteral("/a/c.yml"), QStringLiteral("/a/o.yml")}, {QStringLiteral("up"), QStringLiteral("-d")}),
                 (QStringList{QStringLiteral("compose"), QStringLiteral("-p"), QStringLiteral("proj"), QStringLiteral("-f"), QStringLiteral("/a/c.yml"), QStringLiteral("-f"),
                              QStringLiteral("/a/o.yml"), QStringLiteral("up"), QStringLiteral("-d")}));

        QCOMPARE(resolveComposeFiles(QStringLiteral("docker/docker-compose.yml, /abs/o.yml"), QStringLiteral("/work/p")),
                 (QStringList{QStringLiteral("/work/p/docker/docker-compose.yml"), QStringLiteral("/abs/o.yml")}));
        // podman-compose quirk: working_dir is dirname(file) while config_files keeps the subdir prefix
        QCOMPARE(resolveComposeFiles(QStringLiteral("docker/docker-compose.yml"), QStringLiteral("/work/p/docker")),
                 (QStringList{QStringLiteral("/work/p/docker/docker-compose.yml")}));
        {
            QTemporaryDir tmp;
            QVERIFY(tmp.isValid());
            QVERIFY(QDir(tmp.path()).mkpath(QStringLiteral("deploy/docker")));
            const QString realFile = tmp.path() + QStringLiteral("/deploy/docker/docker-compose.yml");
            QFile f(realFile);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.close();
            QCOMPARE(resolveComposeFiles(QStringLiteral("deploy/docker/docker-compose.yml"), tmp.path() + QStringLiteral("/deploy/docker")),
                     (QStringList{realFile}));
            QCOMPARE(resolveComposeFiles(QStringLiteral("docker/docker-compose.yml"), tmp.path() + QStringLiteral("/deploy/docker")),
                     (QStringList{realFile}));
            // Launched from sibling dir with ../other/docker-compose.yml -> basename exists in working_dir
            QCOMPARE(resolveComposeFiles(QStringLiteral("../other/docker-compose.yml"), tmp.path() + QStringLiteral("/deploy/docker")),
                     (QStringList{realFile}));
            QCOMPARE(findComposeFileInDir(tmp.path() + QStringLiteral("/deploy/docker")), realFile);
            QVERIFY(allComposeFilesExist({realFile}));
            QVERIFY(!allComposeFilesExist({realFile, tmp.path() + QStringLiteral("/nope.yml")}));
            QVERIFY(findComposeFileInDir(tmp.path()).isEmpty());

            // compose.yaml takes precedence over docker-compose.yml
            const QString composeYaml = tmp.path() + QStringLiteral("/deploy/docker/compose.yaml");
            QFile f2(composeYaml);
            QVERIFY(f2.open(QIODevice::WriteOnly));
            f2.close();
            QCOMPARE(findComposeFileInDir(tmp.path() + QStringLiteral("/deploy/docker")), composeYaml);

            // Widget-level project compose resolution: stale label skipped, missing label auto-detected, remembered cache wins
            LogPanel lp;
            ContainersWidget cw(nullptr, &lp);
            ContainersSettings cs;
            cs.socketPath = QStringLiteral("/nonexistent/test.sock");
            cw.applySettings(cs);

            EngineSnapshot snap;
            ContainerInfo stale;
            stale.id = QStringLiteral("c1");
            stale.name = QStringLiteral("old");
            stale.project = QStringLiteral("demo");
            stale.workingDir = QStringLiteral("/does/not/exist");
            stale.configFiles = QStringLiteral("docker-compose.yml");

            ContainerInfo validNoLabel;
            validNoLabel.id = QStringLiteral("c2");
            validNoLabel.name = QStringLiteral("live");
            validNoLabel.project = QStringLiteral("demo");
            validNoLabel.workingDir = tmp.path() + QStringLiteral("/deploy/docker");
            // empty configFiles -> should auto-detect compose.yaml in workingDir
            snap.containers = {stale, validNoLabel};
            cw.applySnapshot(snap);

            auto res = cw.resolveProjectCompose(QStringLiteral("demo"), false);
            QVERIFY(res.valid());
            QCOMPARE(res.files, QStringList{composeYaml});
            QCOMPARE(res.workDir, tmp.path() + QStringLiteral("/deploy/docker"));

            // Remembered override takes precedence
            ContainersSettings::setRememberedComposeFile(QStringLiteral("demo"), realFile);
            res = cw.resolveProjectCompose(QStringLiteral("demo"), false);
            QVERIFY(res.valid());
            QCOMPARE(res.files, QStringList{realFile});
            ContainersSettings::setRememberedComposeFile(QStringLiteral("demo"), QString());
        }
        QCOMPARE(shellQuote(QStringLiteral("it's")), QStringLiteral("'it'\\''s'"));
    }

    void testPortSpecAndCreateBody()
    {
        PortSpec p = parsePortSpec(QStringLiteral("8080:80"));
        QVERIFY(p.valid);
        QCOMPARE(p.hostPort, QStringLiteral("8080"));
        QCOMPARE(p.containerPort, 80);
        QCOMPARE(p.proto, QStringLiteral("tcp"));
        p = parsePortSpec(QStringLiteral("127.0.0.1:9000:9001/udp"));
        QVERIFY(p.valid);
        QCOMPARE(p.hostIp, QStringLiteral("127.0.0.1"));
        QCOMPARE(p.hostPort, QStringLiteral("9000"));
        QCOMPARE(p.containerPort, 9001);
        QCOMPARE(p.proto, QStringLiteral("udp"));
        p = parsePortSpec(QStringLiteral("80"));
        QVERIFY(p.valid);
        QVERIFY(p.hostPort.isEmpty());
        for (const char *bad : {"", "abc", "0:80", "70000", "1:2:3:4", "80/xyz", "8080:"}) {
            QVERIFY2(!parsePortSpec(QString::fromLatin1(bad)).valid, bad);
        }

        RunOptions o;
        o.image = QStringLiteral(" redis:7-alpine ");
        o.env = {QStringLiteral("A=1"), QStringLiteral("  "), QStringLiteral("B=x=y")};
        o.ports = {QStringLiteral("6379:6379"), QStringLiteral("8080:80")};
        o.command = QStringLiteral("redis-server --save \"\" --appendonly no");
        o.autoRemove = true;
        QString err;
        const QJsonObject body = buildCreateBody(o, &err);
        QVERIFY2(!body.isEmpty(), qPrintable(err));
        QCOMPARE(body.value(QStringLiteral("Image")).toString(), QStringLiteral("redis:7-alpine"));
        QCOMPARE(body.value(QStringLiteral("Env")).toArray().size(), 2);
        QVERIFY(body.value(QStringLiteral("ExposedPorts")).toObject().contains(QStringLiteral("6379/tcp")));
        const QJsonObject host = body.value(QStringLiteral("HostConfig")).toObject();
        QCOMPARE(host.value(QStringLiteral("PortBindings")).toObject().value(QStringLiteral("8080/tcp")).toArray().size(), 0); // keyed by container port
        QCOMPARE(host.value(QStringLiteral("PortBindings")).toObject().value(QStringLiteral("80/tcp")).toArray().first().toObject().value(QStringLiteral("HostPort")).toString(),
                 QStringLiteral("8080"));
        QVERIFY(host.value(QStringLiteral("AutoRemove")).toBool());
        const QJsonArray cmd = body.value(QStringLiteral("Cmd")).toArray();
        QCOMPARE(cmd.size(), 4); // QProcess::splitCommand drops empty quoted arguments
        QCOMPARE(cmd[0].toString(), QStringLiteral("redis-server"));
        QCOMPARE(cmd[2].toString(), QStringLiteral("--appendonly"));

        RunOptions bad;
        QVERIFY(buildCreateBody(bad, &err).isEmpty());
        bad.image = QStringLiteral("x");
        bad.env = {QStringLiteral("NOEQUALS")};
        QVERIFY(buildCreateBody(bad, &err).isEmpty());
        QVERIFY(err.contains(QStringLiteral("NOEQUALS")));
        bad.env.clear();
        bad.ports = {QStringLiteral("nope")};
        QVERIFY(buildCreateBody(bad, &err).isEmpty());
    }

    void testModelParsing()
    {
        const EngineSnapshot s = sampleSnapshot();
        QCOMPARE(s.containers.size(), 3);
        const ContainerInfo db = s.containers[0];
        QCOMPARE(db.name, QStringLiteral("p1_db_1"));
        QCOMPARE(db.project, QStringLiteral("p1"));
        QCOMPARE(db.service, QStringLiteral("db"));
        QCOMPARE(db.workingDir, QStringLiteral("/tmp/p1"));
        QVERIFY(db.isRunning());
        QCOMPARE(portsSummary(db.ports), QStringLiteral("5432"));
        QCOMPARE(s.containers[1].project, QStringLiteral("p1")); // podman-compose label fallback
        QVERIFY(!s.containers[1].isRunning());
        QVERIFY(s.containers[2].isUnhealthy());
        QCOMPARE(portsSummary(s.containers[2].ports), QStringLiteral("8080→80")); // IPv4 + IPv6 deduplicated
        QCOMPARE(publishedUrls(s.containers[2].ports), QStringList{QStringLiteral("http://localhost:8080")});

        QCOMPARE(s.images.size(), 3);
        QCOMPARE(s.images[0].tags.size(), 2);
        QVERIFY(s.images[1].dangling()); // "<none>:<none>" filtered out
        QVERIFY(s.images[2].dangling()); // null RepoTags
        QCOMPARE(s.images[0].shortId(), QStringLiteral("111111111111"));
        QCOMPARE(s.volumes.size(), 1);
        QCOMPARE(s.networks.size(), 2);
        QVERIFY(s.networks[0].builtin());
        QVERIFY(!s.networks[1].builtin());
        QCOMPARE(s.pods[0].containerCount, 2);

        QCOMPARE(humanSize(512), QStringLiteral("512 B"));
        QCOMPARE(humanSize(1720000000), QStringLiteral("1.72 GB"));
        QCOMPARE(humanSize(303000000), QStringLiteral("303 MB"));
        QCOMPARE(humanSize(44000000), QStringLiteral("44.0 MB"));
        QCOMPARE(humanAge(1000, 1030), QStringLiteral("hace unos segundos"));
        QCOMPARE(humanAge(1000, 1000 + 2 * 3600), QStringLiteral("hace 2 h"));
        QCOMPARE(humanAge(0, 5000), QString());
    }

    void testEndpointResolution()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QDir(dir.path()).mkpath(QStringLiteral("podman"));
        QFile pod(dir.path() + QStringLiteral("/podman/podman.sock"));
        QVERIFY(pod.open(QIODevice::WriteOnly));
        pod.close();
        QFile dock(dir.path() + QStringLiteral("/docker.sock"));
        QVERIFY(dock.open(QIODevice::WriteOnly));
        dock.close();

        QHash<QString, QString> env{{QStringLiteral("XDG_RUNTIME_DIR"), dir.path()}};
        EngineEndpoint ep = resolveEndpoint(Backend::Auto, QString(), env);
        QCOMPARE(ep.backend, Backend::Podman);
        QVERIFY(ep.available);
        QCOMPARE(ep.socketPath, dir.path() + QStringLiteral("/podman/podman.sock"));

        ep = resolveEndpoint(Backend::Docker, QString(), env);
        QCOMPARE(ep.backend, Backend::Docker);
        QCOMPARE(ep.socketPath, dir.path() + QStringLiteral("/docker.sock"));
        QVERIFY(ep.available);

        env.insert(QStringLiteral("DOCKER_HOST"), QStringLiteral("unix://") + dir.path() + QStringLiteral("/docker.sock"));
        QFile::remove(dir.path() + QStringLiteral("/podman/podman.sock"));
        ep = resolveEndpoint(Backend::Auto, QString(), env); // podman socket gone -> docker via DOCKER_HOST
        QCOMPARE(ep.backend, Backend::Docker);
        QVERIFY(ep.available);

        ep = resolveEndpoint(Backend::Auto, QStringLiteral("unix://") + dir.path() + QStringLiteral("/custom-podman.sock"), env);
        QCOMPARE(ep.backend, Backend::Podman); // inferred from the file name
        QVERIFY(!ep.available);

        QFile::remove(dir.path() + QStringLiteral("/docker.sock"));
        env.remove(QStringLiteral("DOCKER_HOST"));
        ep = resolveEndpoint(Backend::Auto, QString(), env);
        QVERIFY(!ep.available);
        QCOMPARE(ep.backend, Backend::Podman);
        QCOMPARE(ep.socketPath, dir.path() + QStringLiteral("/podman/podman.sock"));

        QCOMPARE(backendFromId(QStringLiteral("Docker")), Backend::Docker);
        QCOMPARE(backendFromId(QStringLiteral("whatever")), Backend::Auto);
    }

    void testSettingsRoundTrip()
    {
        ContainersSettings s;
        s.backend = QStringLiteral("docker");
        s.socketPath = QStringLiteral("/tmp/x.sock");
        s.tailLines = 123;
        s.maxLogLines = 4321;
        s.autoRefresh = false;
        s.save();
        const ContainersSettings l = ContainersSettings::load();
        QVERIFY(l == s);
        QSettings cfg(QStringLiteral("kate-plugins"), QStringLiteral("kate-containers"));
        cfg.setValue(QStringLiteral("backend"), QStringLiteral("garbage"));
        cfg.setValue(QStringLiteral("tailLines"), 99999999);
        QCOMPARE(ContainersSettings::load().backend, QStringLiteral("auto"));
        QCOMPARE(ContainersSettings::load().tailLines, 100000);
        ContainersSettings::defaults().save();
    }

    // ------------------------------------------------------------ engine against a fake unix-socket server

    void testEngineFakeServer()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.path() + QStringLiteral("/engine.sock");
        QLocalServer server;
        QVERIFY(server.listen(path));

        QStringList requests;
        QList<QLocalSocket *> clients;
        connect(&server, &QLocalServer::newConnection, this, [&]() {
            while (QLocalSocket *c = server.nextPendingConnection()) {
                clients << c;
                auto buf = std::make_shared<QByteArray>();
                connect(c, &QLocalSocket::readyRead, c, [&, c, buf]() {
                    buf->append(c->readAll());
                    const int end = buf->indexOf("\r\n\r\n");
                    if (end < 0) {
                        return;
                    }
                    const QString head = QString::fromLatin1(buf->left(end));
                    requests << head;
                    const QString line = head.section(QLatin1Char('\n'), 0, 0).trimmed();
                    auto writeSlices = [c](const QByteArray &data) {
                        for (int i = 0; i < data.size(); i += 7) {
                            c->write(data.mid(i, 7));
                            c->flush();
                            QTest::qWait(1);
                        }
                    };
                    if (line.startsWith(QLatin1String("GET /v1.41/containers/json"))) {
                        const QByteArray json = R"json([{"Id":"abc123","Names":["/web"],"State":"running"}])json";
                        QByteArray resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nTransfer-Encoding: chunked\r\n\r\n";
                        resp += QByteArray::number(20, 16) + "\r\n" + json.left(20) + "\r\n";
                        resp += QByteArray::number(json.size() - 20, 16) + "\r\n" + json.mid(20) + "\r\n0\r\n\r\n";
                        writeSlices(resp);
                        c->disconnectFromServer();
                    } else if (line.startsWith(QLatin1String("GET /v1.41/nope"))) {
                        const QByteArray b = R"json({"message":"no such container: nope"})json";
                        writeSlices("HTTP/1.1 404 Not Found\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(b.size()) + "\r\n\r\n" + b);
                        c->disconnectFromServer();
                    } else if (line.startsWith(QLatin1String("POST /v1.41/containers/x/start"))) {
                        writeSlices("HTTP/1.1 204 No Content\r\n\r\n");
                        c->disconnectFromServer();
                    } else if (line.startsWith(QLatin1String("POST /v1.41/containers/create"))) {
                        const int bodyStart = end + 4;
                        const int need = head.section(QStringLiteral("Content-Length: "), 1, 1).section(QLatin1Char('\r'), 0, 0).toInt();
                        if (buf->size() - bodyStart < need) {
                            requests.removeLast(); // wait for the body
                            return;
                        }
                        requests << QString::fromUtf8(buf->mid(bodyStart));
                        writeSlices("HTTP/1.1 201 Created\r\nContent-Length: 13\r\n\r\n{\"Id\":\"new1\"}");
                        c->disconnectFromServer();
                    } else if (line.startsWith(QLatin1String("GET /v1.41/events"))) {
                        c->write("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n");
                        for (const QByteArray &ev : {QByteArray("{\"Type\":\"container\",\"Action\":\"start\"}\n"), QByteArray("{\"Type\":\"image\",\"Action\":\"pull\"}\n")}) {
                            c->write(QByteArray::number(ev.size(), 16) + "\r\n" + ev + "\r\n");
                            c->flush();
                            QTest::qWait(30);
                        }
                        // stream stays open until the client goes away
                    }
                });
            }
        });

        ContainerEngine engine;
        engine.setEndpoint({Backend::Podman, path, true});

        // chunked JSON, split over many tiny socket writes
        auto r = syncRequest(engine, "GET", ContainerEngine::compat(QStringLiteral("/containers/json?all=1")));
        QVERIFY2(r.ok(), qPrintable(r.message()));
        QCOMPARE(r.json().array().size(), 1);
        QCOMPARE(parseContainers(r.json().array()).first().name, QStringLiteral("web"));
        QVERIFY(requests.first().contains(QStringLiteral("Host: d")));
        QVERIFY(requests.first().startsWith(QStringLiteral("GET /v1.41/containers/json?all=1 HTTP/1.1")));

        // HTTP error surfaces the engine's message
        r = syncRequest(engine, "GET", ContainerEngine::compat(QStringLiteral("/nope")));
        QVERIFY(!r.ok());
        QCOMPARE(r.status, 404);
        QVERIFY(r.error.isEmpty());
        QCOMPARE(r.message(), QStringLiteral("no such container: nope"));

        // 204 + POST content-length
        r = syncRequest(engine, "POST", ContainerEngine::compat(QStringLiteral("/containers/x/start")));
        QVERIFY(r.ok());
        QCOMPARE(r.status, 204);
        QVERIFY(requests.last().contains(QStringLiteral("Content-Length: 0")));

        // JSON body POST
        QJsonObject createReq;
        createReq.insert(QStringLiteral("Image"), QStringLiteral("alpine"));
        r = syncRequest(engine, "POST", ContainerEngine::compat(QStringLiteral("/containers/create?name=t")), QJsonDocument(createReq).toJson(QJsonDocument::Compact));
        QVERIFY2(r.ok(), qPrintable(r.message()));
        QCOMPARE(r.json().object().value(QStringLiteral("Id")).toString(), QStringLiteral("new1"));
        QVERIFY(requests.last().contains(QStringLiteral("\"Image\":\"alpine\"")));

        // streaming: events arrive before the connection closes
        QByteArray evData;
        ApiRequest *ev = engine.stream("GET", ContainerEngine::compat(QStringLiteral("/events")));
        connect(ev, &ApiRequest::dataReceived, this, [&](const QByteArray &d) {
            evData += d;
        });
        QTRY_VERIFY_WITH_TIMEOUT(evData.contains("\"image\""), 3000);
        QVERIFY(evData.contains("\"container\""));
        QPointer<ApiRequest> guard(ev);
        ev->abort();
        QTRY_VERIFY(guard.isNull());

        // connection errors
        server.close();
        ContainerEngine dead;
        dead.setEndpoint({Backend::Podman, dir.path() + QStringLiteral("/missing.sock"), false});
        r = syncRequest(dead, "GET", ContainerEngine::compat(QStringLiteral("/version")));
        QVERIFY(!r.ok());
        QVERIFY(!r.error.isEmpty());
        QVERIFY(r.error != QLatin1String("timeout"));
    }

    // ------------------------------------------------------------ widgets

    void testLogViewAndPanel()
    {
        LogView v;
        v.appendText(QStringLiteral("progress 10%\rprogress 50%\rprogress 100%\r\ndone\n"));
        QVERIFY2(v.plainText().startsWith(QStringLiteral("progress 100%\ndone")), qPrintable(v.plainText()));
        QVERIFY(!v.plainText().contains(QStringLiteral("10%")));

        v.clear();
        // UTF-8 character split across two chunks must not be corrupted
        const QByteArray bytes = QStringLiteral("ñandú ✓\n").toUtf8();
        v.appendBytes(bytes.left(1));
        v.appendBytes(bytes.mid(1, 3));
        v.appendBytes(bytes.mid(4));
        QVERIFY2(v.plainText().startsWith(QStringLiteral("ñandú ✓")), qPrintable(v.plainText()));

        v.clear();
        v.setMaxLines(1000);
        QString many;
        for (int i = 0; i < 5000; ++i) {
            many += QStringLiteral("line %1\n").arg(i);
        }
        v.appendText(many);
        QVERIFY(v.edit()->document()->blockCount() <= 1001);
        QVERIFY(v.plainText().contains(QStringLiteral("line 4999")));
        QVERIFY(!v.plainText().contains(QStringLiteral("line 0\n")));
        v.findText(QStringLiteral("line 4500"), false);
        QCOMPARE(v.edit()->textCursor().selectedText(), QStringLiteral("line 4500"));

        LogPanel panel;
        int code = -99;
        panel.runProcess(QStringLiteral("t"), QStringLiteral("sh"), {QStringLiteral("-c"), QStringLiteral("printf 'hi\\033[31mred\\033[0m\\n'; exit 3")}, QString(), [&](int c) {
            code = c;
        });
        QTRY_COMPARE_WITH_TIMEOUT(code, 3, 5000);
        QCOMPARE(panel.tabCount(), 1);
        QVERIFY(panel.tabTitle(0).startsWith(QStringLiteral("✗")));
        QVERIFY2(panel.viewAt(0)->plainText().contains(QStringLiteral("hired")), qPrintable(panel.viewAt(0)->plainText()));
        QVERIFY(!panel.viewAt(0)->plainText().contains(QLatin1Char('\x1b')));
        QVERIFY(panel.viewAt(0)->plainText().contains(QStringLiteral("código 3")));

        int code2 = -99;
        panel.runProcess(QStringLiteral("ok"), QStringLiteral("sh"), {QStringLiteral("-c"), QStringLiteral("exit 0")}, QString(), [&](int c) {
            code2 = c;
        });
        QTRY_COMPARE_WITH_TIMEOUT(code2, 0, 5000);
        QVERIFY(panel.tabTitle(1).startsWith(QStringLiteral("✓")));

        int code3 = -99;
        panel.runProcess(QStringLiteral("missing"), QStringLiteral("definitely-not-a-real-program-xyz"), {}, QString(), [&](int c) {
            code3 = c;
        });
        QTRY_COMPARE_WITH_TIMEOUT(code3, -1, 5000);
    }

    void testWidgetSnapshotTree()
    {
        LogPanel panel;
        ContainersWidget w(nullptr, &panel);
        ContainersSettings s;
        s.socketPath = QStringLiteral("/nonexistent/for-tests.sock"); // keep the widget isolated from the real engine
        w.applySettings(s);
        QVERIFY(!w.isConnected());

        w.applySnapshot(sampleSnapshot());
        QTreeWidget *t = w.tree();
        QCOMPARE(t->topLevelItemCount(), 5);
        QCOMPARE(t->topLevelItem(0)->text(0), QStringLiteral("Contenedores (3)"));
        QCOMPARE(t->topLevelItem(1)->text(0), QStringLiteral("Imágenes (4)")); // 2 tags + 2 dangling
        QCOMPARE(t->topLevelItem(2)->text(0), QStringLiteral("Volúmenes (1)"));
        QCOMPARE(t->topLevelItem(3)->text(0), QStringLiteral("Redes (2)"));
        QCOMPARE(t->topLevelItem(4)->text(0), QStringLiteral("Pods (1)"));

        QTreeWidgetItem *containers = t->topLevelItem(0);
        QCOMPARE(containers->childCount(), 2); // project "p1" + standalone "solo"
        QTreeWidgetItem *project = containers->child(0);
        QCOMPARE(project->text(0), QStringLiteral("p1"));
        QCOMPARE(project->text(1), QStringLiteral("1/2"));
        QCOMPARE(project->childCount(), 2);
        QCOMPARE(containers->child(1)->text(0), QStringLiteral("solo"));
        QCOMPARE(containers->child(1)->text(1), QStringLiteral("8080→80"));
        QCOMPARE(findByText(t, QStringLiteral("p1_web_1"))->text(1), QStringLiteral("exited"));
        QVERIFY(findByText(t, QStringLiteral("docker.io/library/postgres:latest")) != nullptr);
        QVERIFY(findByText(t, QStringLiteral("<none> (333333333333)")) != nullptr);
        QVERIFY(!t->topLevelItem(1)->isExpanded()); // images collapsed by default
        QVERIFY(containers->isExpanded());

        // selection & collapse state survive a refresh
        findByText(t, QStringLiteral("solo"))->setSelected(true);
        project->setExpanded(false);
        w.applySnapshot(sampleSnapshot());
        QVERIFY(findByText(t, QStringLiteral("solo"))->isSelected());
        QVERIFY(!findByText(t, QStringLiteral("p1"))->isExpanded());

        // filter
        auto *filter = w.findChild<QLineEdit *>();
        QVERIFY(filter);
        filter->setText(QStringLiteral("web"));
        QVERIFY(!findByText(t, QStringLiteral("p1_web_1"))->isHidden());
        QVERIFY(findByText(t, QStringLiteral("solo"))->isHidden());
        QVERIFY(findByText(t, QStringLiteral("p1_db_1"))->isHidden());
        QVERIFY(t->topLevelItem(2)->isHidden()); // volumes: nothing matches
        filter->clear();
        QVERIFY(!findByText(t, QStringLiteral("solo"))->isHidden());

        // snapshot without pods hides the section (Docker)
        EngineSnapshot noPods = sampleSnapshot();
        noPods.hasPods = false;
        noPods.pods.clear();
        w.applySnapshot(noPods);
        QCOMPARE(t->topLevelItemCount(), 4);
    }

    void testPluginLoadsAndConfigPage()
    {
        QPluginLoader loader(QStringLiteral(PLUGIN_PATH));
        QVERIFY2(loader.metaData().value(QStringLiteral("MetaData")).isObject(), qPrintable(loader.errorString()));
        const auto kplugin = loader.metaData().value(QStringLiteral("MetaData")).toObject().value(QStringLiteral("KPlugin")).toObject();
        QCOMPARE(kplugin.value(QStringLiteral("Name")).toString(), QStringLiteral("Containers (Podman / Docker)"));

        QObject *rawFactory = loader.instance();
        QVERIFY2(rawFactory != nullptr, qPrintable(loader.errorString()));
        auto *factory = qobject_cast<KPluginFactory *>(rawFactory);
        QVERIFY(factory != nullptr);
        std::unique_ptr<KTextEditor::Plugin> plugin(factory->create<KTextEditor::Plugin>(nullptr, QVariantList()));
        QVERIFY(plugin != nullptr);
        QCOMPARE(plugin->configPages(), 1);
        std::unique_ptr<KTextEditor::ConfigPage> page(plugin->configPage(0, nullptr));
        QVERIFY(page != nullptr);
        QCOMPARE(page->name(), QStringLiteral("Contenedores"));
        QSignalSpy changedSpy(page.get(), &KTextEditor::ConfigPage::changed);
        page->defaults();
        QVERIFY(changedSpy.count() >= 1);
        page->apply();
        QCOMPARE(ContainersSettings::load().backend, QStringLiteral("auto"));
        page->reset();
    }

    void testCustomSvgIconsLoadAndRender()
    {
        const QStringList icons = {
            QStringLiteral("containers"),       QStringLiteral("compose"),
            QStringLiteral("container-running"), QStringLiteral("container-stopped"),
            QStringLiteral("container-paused"),  QStringLiteral("container-unhealthy"),
            QStringLiteral("container-starting"), QStringLiteral("images"),
            QStringLiteral("image-dangling"),   QStringLiteral("volumes"),
            QStringLiteral("networks"),         QStringLiteral("pods"),
            QStringLiteral("pod-running"),      QStringLiteral("pod-stopped"),
            QStringLiteral("logs"),             QStringLiteral("action-run"),
            QStringLiteral("action-pull"),      QStringLiteral("action-prune"),
            QStringLiteral("action-refresh"),   QStringLiteral("action-settings"),
            QStringLiteral("action-shell"),
        };
        for (const QString &name : icons) {
            const QIcon ic(QStringLiteral(":/icons/%1.svg").arg(name));
            QVERIFY2(!ic.isNull(), qPrintable(name));
            const QImage img = ic.pixmap(24, 24).toImage();
            QVERIFY2(!img.isNull() && img.width() == 24 && img.height() == 24, qPrintable(name));
            int nonTransparent = 0;
            for (int y = 0; y < img.height(); ++y) {
                for (int x = 0; x < img.width(); ++x) {
                    if (img.pixelColor(x, y).alpha() > 20) {
                        ++nonTransparent;
                    }
                }
            }
            QVERIFY2(nonTransparent > 25, qPrintable(QStringLiteral("%1 rendered too few pixels: %2").arg(name).arg(nonTransparent)));
        }
    }

    // ------------------------------------------------------------ real engine (skipped when unavailable)

    void testRealEngineLifecycle()
    {
        const EngineEndpoint ep = resolveEndpoint(Backend::Auto, QString());
        if (!ep.available) {
            QSKIP("No container engine socket available");
        }
        ContainerEngine engine;
        engine.setEndpoint(ep);

        auto ver = syncRequest(engine, "GET", ContainerEngine::compat(QStringLiteral("/version")));
        if (!ver.ok()) {
            QSKIP(qPrintable(QStringLiteral("Engine not reachable: %1").arg(ver.message())));
        }
        QVERIFY(!ver.json().object().value(QStringLiteral("Version")).toString().isEmpty());

        // read-only listings parse cleanly
        auto imgR = syncRequest(engine, "GET", ContainerEngine::compat(QStringLiteral("/images/json")));
        QVERIFY2(imgR.ok(), qPrintable(imgR.message()));
        const QList<ImageInfo> images = parseImages(imgR.json().array());
        QVERIFY(syncRequest(engine, "GET", ContainerEngine::compat(QStringLiteral("/containers/json?all=1"))).ok());
        QVERIFY(syncRequest(engine, "GET", ContainerEngine::compat(QStringLiteral("/volumes"))).ok());
        QVERIFY(syncRequest(engine, "GET", ContainerEngine::compat(QStringLiteral("/networks"))).ok());
        if (engine.isPodman()) {
            QVERIFY(syncRequest(engine, "GET", ContainerEngine::libpod(QStringLiteral("/pods/json"))).ok());
        }

        QString image;
        for (const auto &im : images) {
            for (const QString &t : im.tags) {
                if (t.contains(QStringLiteral("alpine")) && im.size < 120000000) {
                    image = t;
                    break;
                }
            }
            if (!image.isEmpty()) {
                break;
            }
        }
        if (image.isEmpty()) {
            QSKIP("No small local alpine image available for the lifecycle test");
        }

        const QString name = QStringLiteral("kate-containers-test-%1").arg(QCoreApplication::applicationPid());
        QString id;
        auto cleanup = qScopeGuard([&]() {
            syncRequest(engine, "DELETE", ContainerEngine::compat(QStringLiteral("/containers/%1?force=1&v=1").arg(name)), QByteArray(), 20000);
        });

        // events stream is opened first so we can observe our own container
        QByteArray events;
        ApiRequest *ev = engine.stream("GET", ContainerEngine::compat(QStringLiteral("/events")));
        connect(ev, &ApiRequest::dataReceived, this, [&](const QByteArray &d) {
            events += d;
        });

        RunOptions opts;
        opts.image = image;
        opts.command = QStringLiteral("sh -c \"echo hello-kate; echo oops >&2; sleep 120\"");
        opts.env = {QStringLiteral("KATE_TEST=1")};
        opts.ports = {QStringLiteral("127.0.0.1::8099")};
        QString err;
        const QJsonObject createBody = buildCreateBody(opts, &err);
        QVERIFY2(!createBody.isEmpty(), qPrintable(err));
        auto created = syncRequest(engine, "POST", ContainerEngine::compat(QStringLiteral("/containers/create?name=%1").arg(name)), QJsonDocument(createBody).toJson(QJsonDocument::Compact));
        QVERIFY2(created.ok(), qPrintable(created.message()));
        id = created.json().object().value(QStringLiteral("Id")).toString();
        QVERIFY(!id.isEmpty());
        auto started = syncRequest(engine, "POST", ContainerEngine::compat(QStringLiteral("/containers/%1/start").arg(id)));
        QVERIFY2(started.ok(), qPrintable(started.message()));
        QTRY_VERIFY_WITH_TIMEOUT(events.contains(name.toUtf8()), 8000);

        // live logs through the REST stream: stdout + stderr, demuxed
        LogView logView;
        ContainerLogSession session(&engine, id, name, 100, &logView, this);
        session.start(false);
        QTRY_VERIFY_WITH_TIMEOUT(logView.plainText().contains(QStringLiteral("hello-kate")) && logView.plainText().contains(QStringLiteral("oops")), 10000);
        QVERIFY(!logView.plainText().contains(QStringLiteral("\x01")));

        // the full widget, against the real engine
        LogPanel panel;
        ContainersWidget widget(nullptr, &panel);
        widget.resize(360, 520);
        widget.show();
        QTRY_VERIFY_WITH_TIMEOUT(widget.isConnected(), 8000);
        QTRY_VERIFY_WITH_TIMEOUT(findItem(widget.tree(), ContainersWidget::KindContainer, id) != nullptr, 8000);
        QTreeWidgetItem *item = findItem(widget.tree(), ContainersWidget::KindContainer, id);
        QCOMPARE(item->text(0), name);
        QVERIFY2(item->text(1).contains(QStringLiteral("8099")) || !item->text(1).isEmpty(), qPrintable(item->text(1)));
        QVERIFY(!widget.grab().isNull());

        // lifecycle via the API, tree follows through engine events (no manual refresh)
        QVERIFY(syncRequest(engine, "POST", ContainerEngine::compat(QStringLiteral("/containers/%1/pause").arg(id))).ok());
        auto stateOf = [&]() {
            auto r = syncRequest(engine, "GET", ContainerEngine::compat(QStringLiteral("/containers/json?all=1")));
            for (const auto &c : parseContainers(r.json().array())) {
                if (c.id == id) {
                    return c.state;
                }
            }
            return QString();
        };
        QCOMPARE(stateOf(), QStringLiteral("paused"));
        QVERIFY(syncRequest(engine, "POST", ContainerEngine::compat(QStringLiteral("/containers/%1/unpause").arg(id))).ok());
        QCOMPARE(stateOf(), QStringLiteral("running"));
        auto stopped = syncRequest(engine, "POST", ContainerEngine::compat(QStringLiteral("/containers/%1/stop?t=1").arg(id)), QByteArray(), 30000);
        QVERIFY2(stopped.ok(), qPrintable(stopped.message()));
        QCOMPARE(stateOf(), QStringLiteral("exited"));
        QTRY_VERIFY_WITH_TIMEOUT(findItem(widget.tree(), ContainersWidget::KindContainer, id) && findItem(widget.tree(), ContainersWidget::KindContainer, id)->text(1) == QStringLiteral("exited"), 8000);

        // the log stream ends cleanly once the container is gone
        QTRY_VERIFY_WITH_TIMEOUT(logView.plainText().contains(QStringLiteral("stream finalizado")), 8000);

        auto removed = syncRequest(engine, "DELETE", ContainerEngine::compat(QStringLiteral("/containers/%1?force=1").arg(id)));
        QVERIFY2(removed.ok(), qPrintable(removed.message()));
        QTRY_VERIFY_WITH_TIMEOUT(findItem(widget.tree(), ContainersWidget::KindContainer, id) == nullptr, 8000);
        QPointer<ApiRequest> guard(ev);
        if (guard) {
            ev->abort();
        }
    }
};

QTEST_MAIN(TestContainers)
#include "test_containers.moc"
