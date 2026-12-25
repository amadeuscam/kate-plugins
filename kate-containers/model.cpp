#include "model.h"

#include <QSet>

namespace
{
QString labelValue(const QJsonObject &labels, const QStringList &keys)
{
    for (const QString &k : keys) {
        const QString v = labels.value(k).toString();
        if (!v.isEmpty()) {
            return v;
        }
    }
    return QString();
}
} // namespace

QString ImageInfo::shortId() const
{
    QString s = id;
    if (s.startsWith(QLatin1String("sha256:"))) {
        s = s.mid(7);
    }
    return s.left(12);
}

bool NetworkInfo::builtin() const
{
    return name == QLatin1String("bridge") || name == QLatin1String("host") || name == QLatin1String("none")
        || name == QLatin1String("podman");
}

QList<ContainerInfo> parseContainers(const QJsonArray &array)
{
    QList<ContainerInfo> out;
    for (const QJsonValue &v : array) {
        const QJsonObject o = v.toObject();
        ContainerInfo c;
        c.id = o.value(QStringLiteral("Id")).toString();
        if (c.id.isEmpty()) {
            continue;
        }
        const QJsonArray names = o.value(QStringLiteral("Names")).toArray();
        if (!names.isEmpty()) {
            c.name = names.first().toString();
            if (c.name.startsWith(QLatin1Char('/'))) {
                c.name.remove(0, 1);
            }
        }
        if (c.name.isEmpty()) {
            c.name = c.shortId();
        }
        c.image = o.value(QStringLiteral("Image")).toString();
        c.state = o.value(QStringLiteral("State")).toString().toLower();
        c.status = o.value(QStringLiteral("Status")).toString();
        const QJsonValue cmd = o.value(QStringLiteral("Command"));
        c.command = cmd.isArray() ? [&]() {
            QStringList parts;
            for (const QJsonValue &p : cmd.toArray()) {
                parts << p.toString();
            }
            return parts.join(QLatin1Char(' '));
        }()
                                  : cmd.toString();
        c.created = static_cast<qint64>(o.value(QStringLiteral("Created")).toDouble());

        const QJsonObject labels = o.value(QStringLiteral("Labels")).toObject();
        c.project = labelValue(labels, {QStringLiteral("com.docker.compose.project"), QStringLiteral("io.podman.compose.project")});
        c.service = labelValue(labels, {QStringLiteral("com.docker.compose.service"), QStringLiteral("io.podman.compose.service")});
        c.workingDir = labelValue(labels, {QStringLiteral("com.docker.compose.project.working_dir")});
        c.configFiles = labelValue(labels, {QStringLiteral("com.docker.compose.project.config_files")});

        for (const QJsonValue &pv : o.value(QStringLiteral("Ports")).toArray()) {
            const QJsonObject po = pv.toObject();
            PortInfo p;
            p.ip = po.value(QStringLiteral("IP")).toString();
            p.privatePort = po.value(QStringLiteral("PrivatePort")).toInt();
            p.publicPort = po.value(QStringLiteral("PublicPort")).toInt();
            p.type = po.value(QStringLiteral("Type")).toString();
            c.ports.append(p);
        }
        out.append(c);
    }
    return out;
}

QList<ImageInfo> parseImages(const QJsonArray &array)
{
    QList<ImageInfo> out;
    for (const QJsonValue &v : array) {
        const QJsonObject o = v.toObject();
        ImageInfo im;
        im.id = o.value(QStringLiteral("Id")).toString();
        if (im.id.isEmpty()) {
            continue;
        }
        for (const QJsonValue &t : o.value(QStringLiteral("RepoTags")).toArray()) {
            const QString tag = t.toString();
            if (!tag.isEmpty() && tag != QLatin1String("<none>:<none>")) {
                im.tags.append(tag);
            }
        }
        im.size = static_cast<qint64>(o.value(QStringLiteral("Size")).toDouble());
        im.created = static_cast<qint64>(o.value(QStringLiteral("Created")).toDouble());
        im.containers = o.value(QStringLiteral("Containers")).toInt();
        out.append(im);
    }
    return out;
}

QList<VolumeInfo> parseVolumes(const QJsonObject &object)
{
    QList<VolumeInfo> out;
    for (const QJsonValue &v : object.value(QStringLiteral("Volumes")).toArray()) {
        const QJsonObject o = v.toObject();
        VolumeInfo vi;
        vi.name = o.value(QStringLiteral("Name")).toString();
        if (vi.name.isEmpty()) {
            continue;
        }
        vi.driver = o.value(QStringLiteral("Driver")).toString();
        vi.mountpoint = o.value(QStringLiteral("Mountpoint")).toString();
        vi.createdAt = o.value(QStringLiteral("CreatedAt")).toString();
        out.append(vi);
    }
    return out;
}

QList<NetworkInfo> parseNetworks(const QJsonArray &array)
{
    QList<NetworkInfo> out;
    for (const QJsonValue &v : array) {
        const QJsonObject o = v.toObject();
        NetworkInfo n;
        n.id = o.value(QStringLiteral("Id")).toString();
        if (n.id.isEmpty()) {
            n.id = o.value(QStringLiteral("ID")).toString();
        }
        n.name = o.value(QStringLiteral("Name")).toString();
        if (n.id.isEmpty() && n.name.isEmpty()) {
            continue;
        }
        n.driver = o.value(QStringLiteral("Driver")).toString();
        n.scope = o.value(QStringLiteral("Scope")).toString();
        out.append(n);
    }
    return out;
}

QList<PodInfo> parsePods(const QJsonArray &array)
{
    QList<PodInfo> out;
    for (const QJsonValue &v : array) {
        const QJsonObject o = v.toObject();
        PodInfo p;
        p.id = o.value(QStringLiteral("Id")).toString();
        if (p.id.isEmpty()) {
            continue;
        }
        p.name = o.value(QStringLiteral("Name")).toString();
        p.status = o.value(QStringLiteral("Status")).toString();
        p.containerCount = o.value(QStringLiteral("Containers")).toArray().size();
        out.append(p);
    }
    return out;
}

QString humanSize(qint64 bytes)
{
    static const char *units[] = {"B", "kB", "MB", "GB", "TB"};
    double v = static_cast<double>(bytes);
    int i = 0;
    while (v >= 1000.0 && i < 4) {
        v /= 1000.0;
        ++i;
    }
    if (i == 0) {
        return QStringLiteral("%1 B").arg(bytes);
    }
    const int decimals = v < 10.0 ? 2 : (v < 100.0 ? 1 : 0);
    return QStringLiteral("%1 %2").arg(v, 0, 'f', decimals).arg(QLatin1String(units[i]));
}

QString humanAge(qint64 unixSeconds, qint64 nowUnixSeconds)
{
    if (unixSeconds <= 0) {
        return QString();
    }
    const qint64 d = qMax<qint64>(0, nowUnixSeconds - unixSeconds);
    if (d < 60) {
        return QStringLiteral("hace unos segundos");
    }
    if (d < 3600) {
        return QStringLiteral("hace %1 min").arg(d / 60);
    }
    if (d < 86400) {
        return QStringLiteral("hace %1 h").arg(d / 3600);
    }
    if (d < 86400 * 30) {
        return QStringLiteral("hace %1 d").arg(d / 86400);
    }
    if (d < 86400 * 365) {
        return QStringLiteral("hace %1 meses").arg(d / (86400 * 30));
    }
    return QStringLiteral("hace %1 años").arg(d / (86400 * 365));
}

QString portsSummary(const QList<PortInfo> &ports)
{
    QStringList parts;
    QSet<QString> seen;
    for (const PortInfo &p : ports) {
        if (p.publicPort <= 0) {
            continue;
        }
        const QString s = (p.publicPort == p.privatePort) ? QString::number(p.publicPort)
                                                           : QStringLiteral("%1→%2").arg(p.publicPort).arg(p.privatePort);
        const QString key = s + QLatin1Char('/') + p.type;
        if (seen.contains(key)) {
            continue;
        }
        seen.insert(key);
        parts << (p.type == QLatin1String("udp") ? s + QStringLiteral("/udp") : s);
    }
    return parts.join(QStringLiteral(", "));
}

QStringList publishedUrls(const QList<PortInfo> &ports)
{
    QStringList urls;
    for (const PortInfo &p : ports) {
        if (p.publicPort <= 0 || (!p.type.isEmpty() && p.type != QLatin1String("tcp"))) {
            continue;
        }
        const QString url = QStringLiteral("http://localhost:%1").arg(p.publicPort);
        if (!urls.contains(url)) {
            urls << url;
        }
    }
    return urls;
}
