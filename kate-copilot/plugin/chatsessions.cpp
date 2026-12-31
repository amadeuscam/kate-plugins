#include "chatsessions.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <algorithm>

namespace KateCopilotSessions
{

namespace
{

QString defaultSessionsDir()
{
    QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (base.isEmpty()) {
        base = QDir::homePath() + QStringLiteral("/.local/share");
    }
    return QDir::cleanPath(base + QStringLiteral("/kate-copilot/sessions"));
}

SessionData parseSessionJson(const QJsonObject &obj, const QString &fallbackId)
{
    SessionData data;
    data.meta.id = obj.value(QStringLiteral("id")).toString(fallbackId);
    data.meta.title = obj.value(QStringLiteral("title")).toString();
    data.meta.summary = obj.value(QStringLiteral("summary")).toString();
    data.meta.workspace = obj.value(QStringLiteral("workspace")).toString();
    data.meta.model = obj.value(QStringLiteral("model")).toString();
    data.meta.provider = obj.value(QStringLiteral("provider")).toString();
    data.meta.createdAt = obj.value(QStringLiteral("created_at")).toVariant().toLongLong();
    data.meta.updatedAt = obj.value(QStringLiteral("updated_at")).toVariant().toLongLong();
    const QJsonArray filesArr = obj.value(QStringLiteral("files")).toArray();
    for (const QJsonValue &fv : filesArr) {
        const QString fn = fv.toString().trimmed();
        if (!fn.isEmpty() && !data.meta.files.contains(fn)) {
            data.meta.files.append(fn);
        }
    }

    const QJsonArray turnsArr = obj.value(QStringLiteral("turns")).toArray();
    data.turns.reserve(turnsArr.size());
    for (const QJsonValue &tv : turnsArr) {
        if (!tv.isObject()) {
            continue;
        }
        const QJsonObject to = tv.toObject();
        StoredTurn t;
        t.role = to.value(QStringLiteral("role")).toString();
        t.content = to.value(QStringLiteral("content")).toString();
        t.modelLabel = to.value(QStringLiteral("model")).toString();
        const QJsonArray ctxArr = to.value(QStringLiteral("context")).toArray();
        for (const QJsonValue &cv : ctxArr) {
            if (!cv.isObject()) {
                continue;
            }
            const QJsonObject co = cv.toObject();
            StoredContextBadge b;
            b.kind = co.value(QStringLiteral("kind")).toString();
            b.label = co.value(QStringLiteral("label")).toString();
            if (!b.kind.isEmpty() && !b.label.isEmpty()) {
                t.contextItems.append(b);
            }
        }
        const QJsonArray diffsArr = to.value(QStringLiteral("file_diffs")).toArray();
        for (const QJsonValue &dv : diffsArr) {
            if (!dv.isObject()) {
                continue;
            }
            const QJsonObject d = dv.toObject();
            StoredFileDiff fd;
            fd.path = d.value(QStringLiteral("path")).toString();
            fd.relPath = d.value(QStringLiteral("rel_path")).toString();
            fd.existedBefore = d.value(QStringLiteral("existed")).toBool(true);
            fd.startLine = d.value(QStringLiteral("start_line")).toInt(1);
            fd.endLine = d.value(QStringLiteral("end_line")).toInt(fd.startLine);
            fd.addedLines = d.value(QStringLiteral("added")).toInt();
            fd.removedLines = d.value(QStringLiteral("removed")).toInt();
            fd.originalText = d.value(QStringLiteral("original")).toString();
            fd.updatedText = d.value(QStringLiteral("updated")).toString();
            if (!fd.path.isEmpty() || !fd.relPath.isEmpty()) {
                t.fileDiffs.append(fd);
            }
        }
        if (!t.role.isEmpty()) {
            data.turns.append(t);
        }
    }

    int msgCount = 0;
    int totalAdd = 0;
    int totalRem = 0;
    for (const StoredTurn &t : std::as_const(data.turns)) {
        if (t.role == QStringLiteral("user") || t.role == QStringLiteral("assistant")) {
            ++msgCount;
        }
        for (const StoredFileDiff &fd : t.fileDiffs) {
            totalAdd += qMax(0, fd.addedLines);
            totalRem += qMax(0, fd.removedLines);
        }
    }
    data.meta.messageCount = obj.value(QStringLiteral("message_count")).toInt(msgCount);
    data.meta.totalAdded = totalAdd;
    data.meta.totalRemoved = totalRem;
    if (data.meta.title.trimmed().isEmpty()) {
        for (const StoredTurn &t : std::as_const(data.turns)) {
            if (t.role == QStringLiteral("user") && !t.content.trimmed().isEmpty()) {
                data.meta.title = SessionStore::deriveTitleFromPrompt(t.content);
                break;
            }
        }
    }
    if (data.meta.title.trimmed().isEmpty()) {
        data.meta.title = QStringLiteral("Untitled chat");
    }
    if (!data.turns.isEmpty()) {
        data.meta.summary = SessionStore::buildSummaryExcerpt(data.turns, 50);
    } else if (data.meta.summary.trimmed().isEmpty()) {
        data.meta.summary = SessionStore::buildSummaryExcerpt(data.turns, 50);
    }
    if (data.meta.files.isEmpty()) {
        data.meta.files = SessionStore::extractConsultedFiles(data.turns);
    }
    return data;
}

QJsonObject serializeSessionJson(const SessionData &session)
{
    QJsonObject obj;
    obj.insert(QStringLiteral("version"), 1);
    obj.insert(QStringLiteral("id"), session.meta.id);
    obj.insert(QStringLiteral("title"), session.meta.title);
    const QString summary = session.meta.summary.trimmed().isEmpty()
        ? SessionStore::buildSummaryExcerpt(session.turns, 50)
        : session.meta.summary.trimmed();
    if (!summary.isEmpty()) {
        obj.insert(QStringLiteral("summary"), summary);
    }
    const QStringList files = session.meta.files.isEmpty()
        ? SessionStore::extractConsultedFiles(session.turns)
        : session.meta.files;
    if (!files.isEmpty()) {
        QJsonArray filesArr;
        for (const QString &fn : files) {
            filesArr.append(fn);
        }
        obj.insert(QStringLiteral("files"), filesArr);
    }
    obj.insert(QStringLiteral("workspace"), session.meta.workspace);
    obj.insert(QStringLiteral("model"), session.meta.model);
    obj.insert(QStringLiteral("provider"), session.meta.provider);
    obj.insert(QStringLiteral("created_at"), session.meta.createdAt);
    obj.insert(QStringLiteral("updated_at"), session.meta.updatedAt);

    int msgCount = 0;
    QJsonArray turnsArr;
    for (const StoredTurn &t : session.turns) {
        if (t.role == QStringLiteral("user") || t.role == QStringLiteral("assistant")) {
            ++msgCount;
        }
        QJsonObject to;
        to.insert(QStringLiteral("role"), t.role);
        to.insert(QStringLiteral("content"), t.content);
        if (!t.modelLabel.isEmpty()) {
            to.insert(QStringLiteral("model"), t.modelLabel);
        }
        if (!t.contextItems.isEmpty()) {
            QJsonArray ctxArr;
            for (const StoredContextBadge &b : t.contextItems) {
                QJsonObject co;
                co.insert(QStringLiteral("kind"), b.kind);
                co.insert(QStringLiteral("label"), b.label);
                ctxArr.append(co);
            }
            to.insert(QStringLiteral("context"), ctxArr);
        }
        if (!t.fileDiffs.isEmpty()) {
            QJsonArray diffsArr;
            for (const StoredFileDiff &fd : t.fileDiffs) {
                QJsonObject d;
                d.insert(QStringLiteral("path"), fd.path);
                d.insert(QStringLiteral("rel_path"), fd.relPath);
                d.insert(QStringLiteral("existed"), fd.existedBefore);
                d.insert(QStringLiteral("start_line"), fd.startLine);
                d.insert(QStringLiteral("end_line"), fd.endLine);
                d.insert(QStringLiteral("added"), fd.addedLines);
                d.insert(QStringLiteral("removed"), fd.removedLines);
                // Keep session JSON lightweight (cap raw snapshot per edit at 160 KB)
                if (fd.originalText.size() + fd.updatedText.size() <= 160000) {
                    d.insert(QStringLiteral("original"), fd.originalText);
                    d.insert(QStringLiteral("updated"), fd.updatedText);
                }
                diffsArr.append(d);
            }
            to.insert(QStringLiteral("file_diffs"), diffsArr);
        }
        turnsArr.append(to);
    }
    obj.insert(QStringLiteral("message_count"), msgCount);
    obj.insert(QStringLiteral("turns"), turnsArr);
    return obj;
}

} // namespace

SessionStore::SessionStore(const QString &baseDir)
    : m_dir(baseDir.isEmpty() ? defaultSessionsDir() : QDir::cleanPath(baseDir))
{
}

QString SessionStore::sessionsDir() const
{
    return m_dir;
}

QString SessionStore::sanitizeId(const QString &id)
{
    QString clean;
    clean.reserve(id.size());
    for (QChar ch : id) {
        if (ch.isLetterOrNumber() || ch == QLatin1Char('-') || ch == QLatin1Char('_')) {
            clean.append(ch);
        }
    }
    return clean;
}

QString SessionStore::sessionFilePath(const QString &id) const
{
    const QString safe = sanitizeId(id);
    if (safe.isEmpty()) {
        return QString();
    }
    return m_dir + QLatin1Char('/') + safe + QStringLiteral(".json");
}

QString SessionStore::stateFilePath() const
{
    return m_dir + QStringLiteral("/_state.json");
}

QString SessionStore::normalizeWorkspaceKey(const QString &workspace)
{
    const QString trimmed = workspace.trimmed();
    if (trimmed.isEmpty()) {
        return QString();
    }
    const QString cleaned = QDir::cleanPath(trimmed);
    if (cleaned == QDir::cleanPath(QDir::homePath())) {
        return QString();
    }
    const QString canon = QFileInfo(cleaned).canonicalFilePath();
    return canon.isEmpty() ? cleaned : canon;
}

bool SessionStore::workspacesMatch(const QString &a, const QString &b)
{
    const QString na = normalizeWorkspaceKey(a);
    const QString nb = normalizeWorkspaceKey(b);
    if (na.isEmpty() || nb.isEmpty()) {
        return false;
    }
    if (na == nb) {
        return true;
    }
    // Match nested subprojects within the same repository (e.g. repo/subpkg <-> repo)
    if (na.startsWith(nb + QLatin1Char('/')) || nb.startsWith(na + QLatin1Char('/'))) {
        return true;
    }
    return false;
}

QVector<SessionSummary> SessionStore::listSessions(const QString &workspaceFilter) const
{
    QVector<SessionSummary> result;
    QDir dir(m_dir);
    if (!dir.exists()) {
        return result;
    }

    const QString normFilter = normalizeWorkspaceKey(workspaceFilter);
    const QFileInfoList files = dir.entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Time);
    for (const QFileInfo &fi : files) {
        if (fi.fileName().startsWith(QLatin1Char('_'))) {
            continue;
        }
        QFile f(fi.absoluteFilePath());
        if (!f.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
        if (!doc.isObject()) {
            continue;
        }
        SessionData parsed = parseSessionJson(doc.object(), fi.completeBaseName());
        if (parsed.meta.updatedAt <= 0) {
            parsed.meta.updatedAt = fi.lastModified().toSecsSinceEpoch();
        }
        if (parsed.meta.createdAt <= 0) {
            parsed.meta.createdAt = parsed.meta.updatedAt;
        }
        if (!normFilter.isEmpty() && !workspacesMatch(parsed.meta.workspace, normFilter)) {
            continue;
        }
        result.append(parsed.meta);
    }

    std::sort(result.begin(), result.end(), [](const SessionSummary &a, const SessionSummary &b) {
        if (a.updatedAt != b.updatedAt) {
            return a.updatedAt > b.updatedAt;
        }
        return a.id > b.id;
    });
    return result;
}

bool SessionStore::loadSession(const QString &id, SessionData &out) const
{
    const QString path = sessionFilePath(id);
    if (path.isEmpty()) {
        return false;
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) {
        return false;
    }
    out = parseSessionJson(doc.object(), sanitizeId(id));
    return true;
}

bool SessionStore::saveSession(const SessionData &session) const
{
    const QString path = sessionFilePath(session.meta.id);
    if (path.isEmpty()) {
        return false;
    }
    QDir().mkpath(m_dir);
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    const QByteArray payload = QJsonDocument(serializeSessionJson(session)).toJson(QJsonDocument::Compact);
    if (f.write(payload) != payload.size()) {
        f.cancelWriting();
        return false;
    }
    return f.commit();
}

bool SessionStore::renameSession(const QString &id, const QString &newTitle) const
{
    SessionData data;
    if (!loadSession(id, data)) {
        return false;
    }
    const QString clean = newTitle.trimmed();
    if (clean.isEmpty()) {
        return false;
    }
    data.meta.title = clean.left(90);
    data.meta.updatedAt = QDateTime::currentSecsSinceEpoch();
    return saveSession(data);
}

bool SessionStore::deleteSession(const QString &id) const
{
    const QString path = sessionFilePath(id);
    if (path.isEmpty()) {
        return false;
    }
    return QFile::remove(path);
}

QString SessionStore::lastActiveSessionId(const QString &workspace) const
{
    QFile f(stateFilePath());
    if (!f.open(QIODevice::ReadOnly)) {
        return QString();
    }
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) {
        return QString();
    }
    const QJsonObject obj = doc.object();
    const QString normWs = normalizeWorkspaceKey(workspace);
    if (!normWs.isEmpty()) {
        const QJsonObject byWs = obj.value(QStringLiteral("last_by_workspace")).toObject();
        const QString wsId = sanitizeId(byWs.value(normWs).toString());
        if (!wsId.isEmpty() && QFile::exists(sessionFilePath(wsId))) {
            return wsId;
        }
        return QString();
    }
    const QString globalId = sanitizeId(obj.value(QStringLiteral("last_session_id")).toString());
    return (!globalId.isEmpty() && QFile::exists(sessionFilePath(globalId))) ? globalId : QString();
}

void SessionStore::setLastActiveSessionId(const QString &id, const QString &workspace) const
{
    QDir().mkpath(m_dir);
    QJsonObject obj;
    {
        QFile rf(stateFilePath());
        if (rf.open(QIODevice::ReadOnly)) {
            const QJsonDocument doc = QJsonDocument::fromJson(rf.readAll());
            if (doc.isObject()) {
                obj = doc.object();
            }
        }
    }

    const QString safeId = sanitizeId(id);
    const QString normWs = normalizeWorkspaceKey(workspace);
    if (!normWs.isEmpty()) {
        QJsonObject byWs = obj.value(QStringLiteral("last_by_workspace")).toObject();
        if (safeId.isEmpty()) {
            byWs.remove(normWs);
        } else {
            byWs.insert(normWs, safeId);
        }
        obj.insert(QStringLiteral("last_by_workspace"), byWs);
    }
    obj.insert(QStringLiteral("last_session_id"), safeId);

    QSaveFile wf(stateFilePath());
    if (!wf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return;
    }
    wf.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    wf.commit();
}

QString SessionStore::generateSessionId()
{
    const QString ts = QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    const quint32 rnd = QRandomGenerator::global()->bounded(0x10000u, 0xFFFFFu);
    return QStringLiteral("%1-%2").arg(ts, QString::number(rnd, 16));
}

QString SessionStore::deriveTitleFromPrompt(const QString &prompt)
{
    static const QRegularExpression wsRe(QStringLiteral("\\s+"));
    QString firstLine;
    const QStringList lines = prompt.split(QLatin1Char('\n'));
    for (const QString &l : lines) {
        const QString t = l.trimmed();
        if (!t.isEmpty()) {
            firstLine = t;
            break;
        }
    }
    firstLine.replace(wsRe, QStringLiteral(" "));
    if (firstLine.isEmpty()) {
        return QStringLiteral("New chat");
    }
    if (firstLine.size() > 54) {
        return firstLine.left(53).trimmed() + QStringLiteral("…");
    }
    return firstLine;
}

QString SessionStore::buildSummaryExcerpt(const QVector<StoredTurn> &turns, int maxWords)
{
    if (turns.isEmpty() || maxWords <= 0) {
        return QString();
    }

    static const QRegularExpression thinkRe(QStringLiteral("<think>[\\s\\S]*?(?:</think>|$)"));
    static const QRegularExpression fenceRe(QStringLiteral("```[\\s\\S]*?(?:```|$)"));
    static const QRegularExpression toolLineRe(QStringLiteral("(?m)^\\s*>\\s*(?:(?:Read|Search|Find|List|Explore|Edit|Write|Patch|Agent|Repo)[^\\n]*|[^\\w\\s][^\\n]*(?:Read|Search|Find|List|Explore|Edit|Write)[^\\n]*)$"));
    static const QRegularExpression mdLinkRe(QStringLiteral("\\[([^\\]]+)\\]\\([^)]+\\)"));
    static const QRegularExpression tableSepRe(QStringLiteral("(?m)^\\s*\\|?[\\s:\\-|]+\\|\\s*$"));
    static const QRegularExpression mdNoiseRe(QStringLiteral("[`*_#>~|]+"));
    static const QRegularExpression wsRe(QStringLiteral("\\s+"));

    auto cleanText = [&](QString txt) -> QString {
        txt.remove(thinkRe);
        txt.remove(toolLineRe);
        txt.replace(fenceRe, QStringLiteral(" "));
        txt.remove(tableSepRe);
        txt.replace(mdLinkRe, QStringLiteral("\\1"));
        txt.replace(mdNoiseRe, QStringLiteral(" "));
        txt.replace(wsRe, QStringLiteral(" "));
        return txt.trimmed();
    };

    // Prefer the first substantive assistant response as a real summary of what was answered
    QString raw;
    for (const StoredTurn &t : turns) {
        if (t.role == QStringLiteral("assistant")) {
            const QString cleaned = cleanText(t.content);
            if (!cleaned.isEmpty()) {
                raw = cleaned;
                break;
            }
        }
    }
    // Fallback: user prompt if no assistant reply yet
    if (raw.isEmpty()) {
        for (const StoredTurn &t : turns) {
            if (t.role == QStringLiteral("user")) {
                const QString cleaned = cleanText(t.content);
                if (!cleaned.isEmpty()) {
                    raw = cleaned;
                    break;
                }
            }
        }
    }
    if (raw.isEmpty()) {
        return QString();
    }

    const QStringList words = raw.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (words.size() <= maxWords) {
        return words.join(QLatin1Char(' '));
    }
    return words.mid(0, maxWords).join(QLatin1Char(' ')) + QStringLiteral("…");
}

QStringList SessionStore::extractConsultedFiles(const QVector<StoredTurn> &turns)
{
    QStringList files;
    for (const StoredTurn &t : turns) {
        for (const StoredContextBadge &b : t.contextItems) {
            QString name;
            if (b.kind == QStringLiteral("file")) {
                name = b.label.trimmed();
            } else if (b.kind == QStringLiteral("selection")) {
                const int sep = b.label.indexOf(QStringLiteral(" · "));
                name = (sep > 0) ? b.label.left(sep).trimmed() : b.label.trimmed();
            }
            if (!name.isEmpty() && !files.contains(name)) {
                files.append(name);
                if (files.size() >= 6) {
                    return files;
                }
            }
        }
        for (const StoredFileDiff &fd : t.fileDiffs) {
            const QString fname = QFileInfo(fd.relPath.isEmpty() ? fd.path : fd.relPath).fileName();
            if (!fname.isEmpty() && !files.contains(fname)) {
                files.append(fname);
                if (files.size() >= 6) {
                    return files;
                }
            }
        }
    }
    return files;
}

QString SessionStore::formatRelativeTime(qint64 epochSecs)
{
    if (epochSecs <= 0) {
        return QString();
    }
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    const qint64 diff = qMax<qint64>(0, now - epochSecs);
    if (diff < 60) {
        return QStringLiteral("Just now");
    }
    if (diff < 3600) {
        return QStringLiteral("%1m ago").arg(diff / 60);
    }
    if (diff < 86400) {
        return QStringLiteral("%1h ago").arg(diff / 3600);
    }
    if (diff < 2 * 86400) {
        return QStringLiteral("Yesterday");
    }
    if (diff < 7 * 86400) {
        return QStringLiteral("%1d ago").arg(diff / 86400);
    }
    return QDateTime::fromSecsSinceEpoch(epochSecs).toString(QStringLiteral("MMM d"));
}

} // namespace KateCopilotSessions
