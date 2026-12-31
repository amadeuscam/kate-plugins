#include "lsp_bridge_core.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QSocketNotifier>
#include <QStandardPaths>
#include <QTimer>

#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace LspBridge {

namespace {

bool pidAlive(qint64 pid)
{
    if (pid <= 0) {
        return false;
    }
    if (::kill(static_cast<pid_t>(pid), 0) == 0) {
        return true;
    }
    return errno == EPERM;
}

bool posLe(const QJsonObject &a, const QJsonObject &b)
{
    const int la = a.value(QStringLiteral("line")).toInt();
    const int lb = b.value(QStringLiteral("line")).toInt();
    if (la != lb) {
        return la < lb;
    }
    return a.value(QStringLiteral("character")).toInt() <= b.value(QStringLiteral("character")).toInt();
}

bool capabilityEnabled(const QJsonObject &caps, const QString &key)
{
    const QJsonValue v = caps.value(key);
    if (v.isUndefined() || v.isNull()) {
        return false;
    }
    if (v.isBool()) {
        return v.toBool();
    }
    return v.isObject() || v.isArray() || v.isString();
}

bool writeAllFd(int fd, const QByteArray &bytes)
{
    const char *ptr = bytes.constData();
    qsizetype left = bytes.size();
    while (left > 0) {
        const ssize_t n = ::write(fd, ptr, static_cast<size_t>(left));
        if (n > 0) {
            ptr += n;
            left -= n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            ::usleep(500);
            continue;
        } else {
            return false;
        }
    }
    return true;
}

QString diagCacheKey(int serverIdx, const QString &uri)
{
    return QString::number(serverIdx) + QLatin1Char('|') + uri;
}

QString codeActionOwnerKey(const QJsonObject &act)
{
    return act.value(QStringLiteral("title")).toString() + QLatin1Char('|') + act.value(QStringLiteral("kind")).toString();
}

QString extractHoverText(const QJsonValue &contents)
{
    if (contents.isString()) {
        return contents.toString().trimmed();
    }
    if (contents.isObject()) {
        const QJsonObject obj = contents.toObject();
        const QString val = obj.value(QStringLiteral("value")).toString().trimmed();
        const QString lang = obj.value(QStringLiteral("language")).toString().trimmed();
        if (!lang.isEmpty() && !val.isEmpty()) {
            return QStringLiteral("```%1\n%2\n```").arg(lang, val);
        }
        return val;
    }
    if (contents.isArray()) {
        QStringList parts;
        const QJsonArray arr = contents.toArray();
        for (const QJsonValue &item : arr) {
            const QString s = extractHoverText(item);
            if (!s.isEmpty()) {
                parts.append(s);
            }
        }
        return parts.join(QStringLiteral("\n\n"));
    }
    return {};
}

} // namespace

// ── LspFramer ────────────────────────────────────────────────────────────────

void LspFramer::append(const QByteArray &chunk)
{
    if (!chunk.isEmpty()) {
        m_buf.append(chunk);
    }
}

bool LspFramer::takeMessage(QByteArray &payloadOut)
{
    while (true) {
        int headerEnd = m_buf.indexOf("\r\n\r\n");
        int sepLen = 4;
        const int lfEnd = m_buf.indexOf("\n\n");
        if (lfEnd >= 0 && (headerEnd < 0 || lfEnd < headerEnd)) {
            headerEnd = lfEnd;
            sepLen = 2;
        }
        if (headerEnd < 0) {
            return false;
        }

        const QByteArray headers = m_buf.left(headerEnd);
        qsizetype contentLen = -1;
        const QList<QByteArray> lines = headers.split('\n');
        for (QByteArray line : lines) {
            line = line.trimmed();
            const int colon = line.indexOf(':');
            if (colon <= 0) {
                continue;
            }
            const QByteArray key = line.left(colon).trimmed().toLower();
            if (key == "content-length") {
                bool ok = false;
                const qsizetype parsed = line.mid(colon + 1).trimmed().toLongLong(&ok);
                if (ok && parsed >= 0) {
                    contentLen = parsed;
                }
            }
        }

        if (contentLen < 0 || contentLen > 64 * 1024 * 1024) {
            // Discard malformed header block and continue scanning
            m_buf.remove(0, headerEnd + sepLen);
            continue;
        }

        const qsizetype totalLen = headerEnd + sepLen + contentLen;
        if (m_buf.size() < totalLen) {
            return false;
        }

        payloadOut = m_buf.mid(headerEnd + sepLen, contentLen);
        m_buf.remove(0, totalLen);
        return true;
    }
}

QByteArray LspFramer::encode(const QByteArray &payload)
{
    QByteArray out;
    const QByteArray header = "Content-Length: " + QByteArray::number(payload.size()) + "\r\n\r\n";
    out.reserve(header.size() + payload.size());
    out.append(header);
    out.append(payload);
    return out;
}

QByteArray LspFramer::encodeJson(const QJsonObject &obj)
{
    return encode(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

// ── Pure LSP helpers ─────────────────────────────────────────────────────────

bool rangesOverlap(const QJsonObject &r1, const QJsonObject &r2)
{
    const QJsonObject s1 = r1.value(QStringLiteral("start")).toObject();
    const QJsonObject e1 = r1.value(QStringLiteral("end")).toObject();
    const QJsonObject s2 = r2.value(QStringLiteral("start")).toObject();
    const QJsonObject e2 = r2.value(QStringLiteral("end")).toObject();
    return posLe(s1, e2) && posLe(s2, e1);
}

bool linesOverlap(const QJsonObject &r1, const QJsonObject &r2)
{
    const int s1 = r1.value(QStringLiteral("start")).toObject().value(QStringLiteral("line")).toInt();
    const int e1 = r1.value(QStringLiteral("end")).toObject().value(QStringLiteral("line")).toInt();
    const int s2 = r2.value(QStringLiteral("start")).toObject().value(QStringLiteral("line")).toInt();
    const int e2 = r2.value(QStringLiteral("end")).toObject().value(QStringLiteral("line")).toInt();
    return s1 <= e2 && s2 <= e1;
}

QJsonArray matchingRawDiagnostics(const QJsonArray &cachedDiags, const QJsonObject &reqRange)
{
    if (cachedDiags.isEmpty() || reqRange.isEmpty()) {
        return {};
    }
    QJsonArray exact;
    QJsonArray sameLine;
    for (const QJsonValue &v : cachedDiags) {
        if (!v.isObject()) {
            continue;
        }
        const QJsonObject d = v.toObject();
        const QJsonValue rv = d.value(QStringLiteral("range"));
        if (!rv.isObject()) {
            continue;
        }
        const QJsonObject dr = rv.toObject();
        if (rangesOverlap(dr, reqRange)) {
            exact.append(d);
        } else if (linesOverlap(dr, reqRange)) {
            sameLine.append(d);
        }
    }
    return !exact.isEmpty() ? exact : sameLine;
}

QJsonObject enrichCodeActionParams(const QJsonObject &origParams,
                                   const QJsonArray &cachedDiags,
                                   bool *wantsSourceOut)
{
    const QJsonObject origCtx = origParams.value(QStringLiteral("context")).toObject();
    const QJsonArray reqOnly = origCtx.value(QStringLiteral("only")).toArray();

    bool wantsSource = false;
    for (const QJsonValue &v : reqOnly) {
        const QString k = v.toString();
        if (k == QLatin1String("source") || k.startsWith(QLatin1String("source."))) {
            wantsSource = true;
            break;
        }
    }
    if (wantsSourceOut) {
        *wantsSourceOut = wantsSource;
    }

    const QJsonValue rv = origParams.value(QStringLiteral("range"));
    if (!rv.isObject()) {
        return origParams;
    }

    const QJsonArray matched = matchingRawDiagnostics(cachedDiags, rv.toObject());
    QJsonObject newCtx = origCtx;
    // Always replace with this server's own full raw diagnostics (or empty array so another server's stripped diags don't leak).
    newCtx.insert(QStringLiteral("diagnostics"), matched);
    if (reqOnly.isEmpty()) {
        newCtx.insert(QStringLiteral("only"), QJsonArray{QStringLiteral("quickfix")});
    }

    QJsonObject out = origParams;
    out.insert(QStringLiteral("context"), newCtx);
    return out;
}

QJsonArray filterNonSourceCodeActions(const QJsonArray &actions, bool wantsSource)
{
    if (wantsSource) {
        return actions;
    }
    QJsonArray filtered;
    for (const QJsonValue &v : actions) {
        if (v.isObject()) {
            const QString kind = v.toObject().value(QStringLiteral("kind")).toString();
            if (kind.startsWith(QLatin1String("source."))) {
                continue;
            }
        }
        filtered.append(v);
    }
    return filtered;
}

QJsonObject mergeCapabilities(const QList<QJsonObject> &serverCaps)
{
    if (serverCaps.isEmpty()) {
        return {};
    }
    if (serverCaps.size() == 1) {
        return serverCaps.first();
    }

    // Start from primary server's capabilities and merge complementary capabilities from secondary servers.
    QJsonObject merged = serverCaps.first();

    // textDocumentSync: use incremental (2) only if every server supports incremental, else full (1).
    int syncChange = 2;
    bool openClose = false;
    bool includeSaveText = false;
    bool hasSave = false;
    for (const QJsonObject &c : serverCaps) {
        const QJsonValue ts = c.value(QStringLiteral("textDocumentSync"));
        if (ts.isDouble()) {
            const int mode = ts.toInt(1);
            openClose = true;
            if (mode < syncChange) {
                syncChange = mode;
            }
        } else if (ts.isObject()) {
            const QJsonObject tso = ts.toObject();
            if (tso.value(QStringLiteral("openClose")).toBool(false)) {
                openClose = true;
            }
            const int mode = tso.value(QStringLiteral("change")).toInt(1);
            if (mode < syncChange) {
                syncChange = mode;
            }
            const QJsonValue sv = tso.value(QStringLiteral("save"));
            if (sv.isBool() && sv.toBool()) {
                hasSave = true;
            } else if (sv.isObject()) {
                hasSave = true;
                if (sv.toObject().value(QStringLiteral("includeText")).toBool(false)) {
                    includeSaveText = true;
                }
            }
        }
    }
    QJsonObject syncObj;
    syncObj.insert(QStringLiteral("openClose"), openClose);
    syncObj.insert(QStringLiteral("change"), std::max(1, syncChange));
    if (hasSave) {
        QJsonObject saveObj;
        saveObj.insert(QStringLiteral("includeText"), includeSaveText);
        syncObj.insert(QStringLiteral("save"), saveObj);
    }
    merged.insert(QStringLiteral("textDocumentSync"), syncObj);

    // Merge codeActionProvider (union of codeActionKinds + resolveProvider if any supports it)
    bool hasCodeAction = false;
    bool codeActionResolve = false;
    QStringList codeActionKinds;
    for (const QJsonObject &c : serverCaps) {
        const QJsonValue ca = c.value(QStringLiteral("codeActionProvider"));
        if (ca.isBool() && ca.toBool()) {
            hasCodeAction = true;
        } else if (ca.isObject()) {
            hasCodeAction = true;
            const QJsonObject cao = ca.toObject();
            if (cao.value(QStringLiteral("resolveProvider")).toBool(false)) {
                codeActionResolve = true;
            }
            const QJsonArray kinds = cao.value(QStringLiteral("codeActionKinds")).toArray();
            for (const QJsonValue &kv : kinds) {
                const QString ks = kv.toString();
                if (!ks.isEmpty() && !codeActionKinds.contains(ks)) {
                    codeActionKinds.append(ks);
                }
            }
        }
    }
    if (hasCodeAction) {
        QJsonObject cao;
        if (!codeActionKinds.isEmpty()) {
            QJsonArray ka;
            for (const QString &k : codeActionKinds) {
                ka.append(k);
            }
            cao.insert(QStringLiteral("codeActionKinds"), ka);
        }
        cao.insert(QStringLiteral("resolveProvider"), codeActionResolve);
        merged.insert(QStringLiteral("codeActionProvider"), cao);
    }

    // Merge executeCommandProvider commands across all servers
    QStringList allCommands;
    for (const QJsonObject &c : serverCaps) {
        const QJsonObject eco = c.value(QStringLiteral("executeCommandProvider")).toObject();
        const QJsonArray cmds = eco.value(QStringLiteral("commands")).toArray();
        for (const QJsonValue &cv : cmds) {
            const QString s = cv.toString();
            if (!s.isEmpty() && !allCommands.contains(s)) {
                allCommands.append(s);
            }
        }
    }
    if (!allCommands.isEmpty()) {
        QJsonObject eco;
        QJsonArray ca;
        for (const QString &cmd : allCommands) {
            ca.append(cmd);
        }
        eco.insert(QStringLiteral("commands"), ca);
        merged.insert(QStringLiteral("executeCommandProvider"), eco);
    }

    // Fill in any capability missing from primary server (e.g. documentFormattingProvider from ruff)
    for (int i = 1; i < serverCaps.size(); ++i) {
        const QJsonObject &sec = serverCaps.at(i);
        for (auto it = sec.constBegin(); it != sec.constEnd(); ++it) {
            const QString key = it.key();
            if (key == QLatin1String("textDocumentSync")
                || key == QLatin1String("codeActionProvider")
                || key == QLatin1String("executeCommandProvider")
                || key == QLatin1String("positionEncoding")) {
                continue;
            }
            if (!capabilityEnabled(merged, key) && capabilityEnabled(sec, key)) {
                merged.insert(key, it.value());
            }
        }
    }

    return merged;
}

QJsonValue mergeHoverResponses(const QList<QJsonValue> &hovers)
{
    QList<QJsonObject> valid;
    for (const QJsonValue &v : hovers) {
        if (!v.isObject()) {
            continue;
        }
        const QJsonObject obj = v.toObject();
        if (!extractHoverText(obj.value(QStringLiteral("contents"))).isEmpty()) {
            valid.append(obj);
        }
    }
    if (valid.isEmpty()) {
        return QJsonValue(QJsonValue::Null);
    }
    if (valid.size() == 1) {
        return valid.first();
    }

    QStringList blocks;
    QJsonValue firstRange;
    for (const QJsonObject &h : valid) {
        const QString txt = extractHoverText(h.value(QStringLiteral("contents")));
        if (!txt.isEmpty() && !blocks.contains(txt)) {
            blocks.append(txt);
        }
        if (firstRange.isUndefined() && h.contains(QStringLiteral("range"))) {
            firstRange = h.value(QStringLiteral("range"));
        }
    }

    QJsonObject contents;
    contents.insert(QStringLiteral("kind"), QStringLiteral("markdown"));
    contents.insert(QStringLiteral("value"), blocks.join(QStringLiteral("\n\n---\n\n")));

    QJsonObject merged;
    merged.insert(QStringLiteral("contents"), contents);
    if (!firstRange.isUndefined() && !firstRange.isNull()) {
        merged.insert(QStringLiteral("range"), firstRange);
    }
    return merged;
}

QString resolveExecutable(const QString &program)
{
    if (program.contains(QLatin1Char('/'))) {
        return program;
    }
    const QString found = QStandardPaths::findExecutable(program);
    if (!found.isEmpty()) {
        return found;
    }
    const QStringList fallbackDirs = {
        QDir::homePath() + QStringLiteral("/.local/bin"),
        QDir::homePath() + QStringLiteral("/.cargo/bin"),
        QStringLiteral("/usr/local/bin"),
        QStringLiteral("/usr/bin"),
    };
    for (const QString &dir : fallbackDirs) {
        const QString cand = dir + QLatin1Char('/') + program;
        if (QFileInfo(cand).isExecutable()) {
            return cand;
        }
    }
    return program;
}

QString sigHelpSocketDir()
{
    QString base = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (base.isEmpty()) {
        base = QStringLiteral("/tmp");
    }
    return base + QStringLiteral("/kate-lsp-sighelp");
}

// ── LspBridgeApp ─────────────────────────────────────────────────────────────

LspBridgeApp::LspBridgeApp(const QList<ServerSpec> &specs,
                           bool quietServer,
                           QObject *parent)
    : QObject(parent)
    , m_specs(specs)
    , m_quietServer(quietServer)
{
}

LspBridgeApp::~LspBridgeApp()
{
    shutdownNow();
    qDeleteAll(m_servers);
    m_servers.clear();
}

bool LspBridgeApp::start()
{
    if (m_specs.isEmpty()) {
        return false;
    }

    // Spawn all backend servers
    for (int i = 0; i < m_specs.size(); ++i) {
        auto *srv = new BackendServer();
        srv->index = i;
        srv->spec = m_specs.at(i);
        srv->proc = new QProcess(this);
        if (m_quietServer) {
            srv->proc->setStandardErrorFile(QProcess::nullDevice());
        } else {
            srv->proc->setProcessChannelMode(QProcess::ForwardedErrorChannel);
        }

        const QString exe = resolveExecutable(srv->spec.program);
        connect(srv->proc, &QProcess::readyReadStandardOutput, this, [this, i]() {
            onServerStdout(i);
        });
        connect(srv->proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this, [this, i](int code, QProcess::ExitStatus) {
            onServerFinished(i, code);
        });

        srv->proc->start(exe, srv->spec.args, QIODevice::ReadWrite);
        if (!srv->proc->waitForStarted(5000)) {
            const QByteArray msg = QStringLiteral("kate-lsp-bridge: failed to start '%1': %2\n")
                                       .arg(exe, srv->proc->errorString())
                                       .toUtf8();
            writeAllFd(STDERR_FILENO, msg);
            delete srv;
            return false;
        }
        m_servers.append(srv);
    }

    // Start side-channel Unix socket for kate-signature-help & kate-semantic-colors
    startSideChannelSocket();

    // Watch STDIN_FILENO asynchronously in non-blocking mode
    const int flags = ::fcntl(STDIN_FILENO, F_GETFL, 0);
    if (flags >= 0) {
        ::fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);
    }
    m_stdinNotifier = new QSocketNotifier(STDIN_FILENO, QSocketNotifier::Read, this);
    connect(m_stdinNotifier, &QSocketNotifier::activated, this, &LspBridgeApp::onStdinReadable);
    return true;
}

void LspBridgeApp::shutdownNow()
{
    if (m_shuttingDown) {
        return;
    }
    m_shuttingDown = true;

    if (m_stdinNotifier) {
        m_stdinNotifier->setEnabled(false);
    }
    cleanupSideChannelSocket();

    for (BackendServer *srv : m_servers) {
        if (!srv || !srv->proc || srv->proc->state() == QProcess::NotRunning) {
            continue;
        }
        srv->proc->closeWriteChannel();
        if (!srv->proc->waitForFinished(1200)) {
            srv->proc->terminate();
            if (!srv->proc->waitForFinished(600)) {
                srv->proc->kill();
                srv->proc->waitForFinished(300);
            }
        }
    }
}

void LspBridgeApp::sendToClientRaw(const QByteArray &payload)
{
    writeAllFd(STDOUT_FILENO, LspFramer::encode(payload));
}

void LspBridgeApp::sendToClientJson(const QJsonObject &obj)
{
    writeAllFd(STDOUT_FILENO, LspFramer::encodeJson(obj));
}

void LspBridgeApp::sendToServerRaw(int serverIdx, const QByteArray &payload)
{
    if (serverIdx < 0 || serverIdx >= m_servers.size()) {
        return;
    }
    BackendServer *srv = m_servers.at(serverIdx);
    if (!srv || !srv->proc || srv->exited || srv->proc->state() != QProcess::Running) {
        return;
    }
    srv->proc->write(LspFramer::encode(payload));
}

void LspBridgeApp::sendToServerJson(int serverIdx, const QJsonObject &obj)
{
    if (serverIdx < 0 || serverIdx >= m_servers.size()) {
        return;
    }
    BackendServer *srv = m_servers.at(serverIdx);
    if (!srv || !srv->proc || srv->exited || srv->proc->state() != QProcess::Running) {
        return;
    }
    srv->proc->write(LspFramer::encodeJson(obj));
}

void LspBridgeApp::onStdinReadable()
{
    char buf[65536];
    bool eof = false;
    while (true) {
        const ssize_t n = ::read(STDIN_FILENO, buf, sizeof(buf));
        if (n > 0) {
            m_stdinFramer.append(QByteArray(buf, static_cast<qsizetype>(n)));
        } else if (n == 0) {
            eof = true;
            break;
        } else if (errno == EINTR) {
            continue;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            break;
        } else {
            eof = true;
            break;
        }
    }

    QByteArray payload;
    while (m_stdinFramer.takeMessage(payload)) {
        onClientMessage(payload);
    }

    if (eof) {
        shutdownNow();
        QCoreApplication::quit();
    }
}

void LspBridgeApp::onClientMessage(const QByteArray &payload)
{
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(payload, &err);
    const bool validObj = (err.error == QJsonParseError::NoError && doc.isObject());
    const QJsonObject msg = validObj ? doc.object() : QJsonObject{};

    // Track open URIs & shutdown in BOTH single-server and mux modes
    if (validObj) {
        const QString method = msg.value(QStringLiteral("method")).toString();
        if (method == QLatin1String("textDocument/didOpen")) {
            const QString uri = msg.value(QStringLiteral("params")).toObject()
                                    .value(QStringLiteral("textDocument")).toObject()
                                    .value(QStringLiteral("uri")).toString();
            if (!uri.isEmpty()) {
                m_openUris.insert(uri);
            }
        } else if (method == QLatin1String("textDocument/didClose")) {
            const QString uri = msg.value(QStringLiteral("params")).toObject()
                                    .value(QStringLiteral("textDocument")).toObject()
                                    .value(QStringLiteral("uri")).toString();
            if (!uri.isEmpty()) {
                m_openUris.remove(uri);
                for (int i = 0; i < m_servers.size(); ++i) {
                    m_rawDiags.remove(diagCacheKey(i, uri));
                }
            }
        } else if (method == QLatin1String("shutdown")) {
            cleanupSideChannelSocket();
        }
    }

    // Fast path: single-server transparent passthrough (verbatim raw bytes!)
    if (!isMuxMode()) {
        if (validObj && msg.value(QStringLiteral("method")).toString() == QLatin1String("initialize")) {
            m_hasSingleInitId = true;
            m_singleInitId = msg.value(QStringLiteral("id"));
        }
        sendToServerRaw(0, payload);
        return;
    }

    if (!validObj) {
        return;
    }
    handleMuxClientMessage(msg, payload);
}

void LspBridgeApp::handleMuxClientMessage(const QJsonObject &msg, const QByteArray &rawPayload)
{
    const bool hasMethod = msg.contains(QStringLiteral("method"));
    const bool hasId = msg.contains(QStringLiteral("id"));

    // 1. Client response to a Server -> Client request
    if (!hasMethod && hasId) {
        const QString idKey = msg.value(QStringLiteral("id")).toString();
        auto it = m_pendingServerReqs.find(idKey);
        if (it != m_pendingServerReqs.end()) {
            const PendingServerReq orig = it.value();
            m_pendingServerReqs.erase(it);
            QJsonObject fwd = msg;
            fwd.insert(QStringLiteral("id"), orig.origId);
            sendToServerJson(orig.serverIndex, fwd);
        }
        return;
    }

    const QString method = msg.value(QStringLiteral("method")).toString();
    const QJsonValue clientId = msg.value(QStringLiteral("id"));
    const QJsonObject params = msg.value(QStringLiteral("params")).toObject();

    // 2. Client notification (no id): broadcast verbatim to all servers
    if (!hasId) {
        for (int i = 0; i < m_servers.size(); ++i) {
            sendToServerRaw(i, rawPayload);
        }
        return;
    }

    // 3. Client request (has method + id)
    // 3a. Fan-out methods: initialize, shutdown, textDocument/codeAction, textDocument/diagnostic, textDocument/hover
    const bool isInit = (method == QLatin1String("initialize"));
    const bool isShutdown = (method == QLatin1String("shutdown"));
    const bool isCodeAction = (method == QLatin1String("textDocument/codeAction"));
    const bool isPullDiag = (method == QLatin1String("textDocument/diagnostic"));
    const bool isHover = (method == QLatin1String("textDocument/hover"));

    if (isInit || isShutdown || isCodeAction || isPullDiag || isHover) {
        QList<int> targets;
        if (isInit || isShutdown) {
            for (int i = 0; i < m_servers.size(); ++i) {
                if (!m_servers.at(i)->exited) {
                    targets.append(i);
                }
            }
        } else if (isCodeAction) {
            targets = serversWithCapability(QStringLiteral("codeActionProvider"));
        } else if (isPullDiag) {
            targets = serversWithCapability(QStringLiteral("diagnosticProvider"));
        } else if (isHover) {
            targets = serversWithCapability(QStringLiteral("hoverProvider"));
        }

        if (targets.isEmpty()) {
            QJsonObject resp;
            resp.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
            resp.insert(QStringLiteral("id"), clientId);
            if (isCodeAction) {
                resp.insert(QStringLiteral("result"), QJsonArray{});
            } else if (isPullDiag) {
                QJsonObject emptyDiag;
                emptyDiag.insert(QStringLiteral("kind"), QStringLiteral("full"));
                emptyDiag.insert(QStringLiteral("items"), QJsonArray{});
                resp.insert(QStringLiteral("result"), emptyDiag);
            } else {
                resp.insert(QStringLiteral("result"), QJsonValue(QJsonValue::Null));
            }
            sendToClientJson(resp);
            return;
        }

        const qint64 fKey = m_nextFanoutKey++;
        PendingFanout fan;
        fan.clientReqId = clientId;
        fan.method = method;
        fan.docUri = params.value(QStringLiteral("textDocument")).toObject().value(QStringLiteral("uri")).toString();
        fan.remaining = targets.size();

        bool wantsSource = false;
        QList<QPair<int, QJsonObject>> outgoing;
        outgoing.reserve(targets.size());
        for (int srvIdx : targets) {
            QJsonObject reqParams = params;
            if (isCodeAction && !fan.docUri.isEmpty()) {
                const QJsonArray cached = m_rawDiags.value(diagCacheKey(srvIdx, fan.docUri));
                reqParams = enrichCodeActionParams(params, cached, &wantsSource);
            }
            const qint64 muxId = m_nextMuxId++;
            QJsonObject req;
            req.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
            req.insert(QStringLiteral("id"), muxId);
            req.insert(QStringLiteral("method"), method);
            if (msg.contains(QStringLiteral("params"))) {
                req.insert(QStringLiteral("params"), reqParams);
            }
            m_muxReqToFanout.insert(muxId, qMakePair(fKey, srvIdx));
            outgoing.append(qMakePair(srvIdx, req));
        }
        fan.codeActionWantsSource = wantsSource;
        m_fanouts.insert(fKey, fan);

        for (const auto &pair : outgoing) {
            sendToServerJson(pair.first, pair.second);
        }
        return;
    }

    // 3b. Single-server routed request
    const int targetIdx = selectServerForMethod(method, params);
    if (targetIdx < 0 || targetIdx >= m_servers.size() || m_servers.at(targetIdx)->exited) {
        QJsonObject resp;
        resp.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
        resp.insert(QStringLiteral("id"), clientId);
        resp.insert(QStringLiteral("result"), QJsonValue(QJsonValue::Null));
        sendToClientJson(resp);
        return;
    }

    const qint64 muxId = m_nextMuxId++;
    PendingSingleRoute route;
    route.clientReqId = clientId;
    route.method = method;
    route.docUri = params.value(QStringLiteral("textDocument")).toObject().value(QStringLiteral("uri")).toString();
    route.serverIndex = targetIdx;
    m_singleRoutes.insert(muxId, route);

    QJsonObject fwd = msg;
    fwd.insert(QStringLiteral("id"), muxId);
    sendToServerJson(targetIdx, fwd);
}

QList<int> LspBridgeApp::serversWithCapability(const QString &capKey) const
{
    QList<int> out;
    for (int i = 0; i < m_servers.size(); ++i) {
        if (!m_servers.at(i)->exited && capabilityEnabled(m_servers.at(i)->caps, capKey)) {
            out.append(i);
        }
    }
    return out;
}

int LspBridgeApp::selectServerForMethod(const QString &method, const QJsonObject &params) const
{
    if (method == QLatin1String("workspace/executeCommand")) {
        const QString cmd = params.value(QStringLiteral("command")).toString();
        for (int i = 0; i < m_servers.size(); ++i) {
            if (!m_servers.at(i)->exited && m_servers.at(i)->commands.contains(cmd)) {
                return i;
            }
        }
        const auto cap = serversWithCapability(QStringLiteral("executeCommandProvider"));
        return cap.isEmpty() ? 0 : cap.first();
    }

    if (method == QLatin1String("codeAction/resolve")) {
        const QString ownerKey = codeActionOwnerKey(params);
        if (m_codeActionOwners.contains(ownerKey)) {
            return m_codeActionOwners.value(ownerKey);
        }
        for (int i = 0; i < m_servers.size(); ++i) {
            if (!m_servers.at(i)->exited
                && m_servers.at(i)->caps.value(QStringLiteral("codeActionProvider")).toObject().value(QStringLiteral("resolveProvider")).toBool(false)) {
                return i;
            }
        }
        return 0;
    }

    static const QHash<QString, QString> kMethodToCap = {
        {QStringLiteral("textDocument/formatting"), QStringLiteral("documentFormattingProvider")},
        {QStringLiteral("textDocument/rangeFormatting"), QStringLiteral("documentRangeFormattingProvider")},
        {QStringLiteral("textDocument/onTypeFormatting"), QStringLiteral("documentOnTypeFormattingProvider")},
        {QStringLiteral("textDocument/completion"), QStringLiteral("completionProvider")},
        {QStringLiteral("completionItem/resolve"), QStringLiteral("completionProvider")},
        {QStringLiteral("textDocument/signatureHelp"), QStringLiteral("signatureHelpProvider")},
        {QStringLiteral("textDocument/definition"), QStringLiteral("definitionProvider")},
        {QStringLiteral("textDocument/declaration"), QStringLiteral("declarationProvider")},
        {QStringLiteral("textDocument/typeDefinition"), QStringLiteral("typeDefinitionProvider")},
        {QStringLiteral("textDocument/implementation"), QStringLiteral("implementationProvider")},
        {QStringLiteral("textDocument/references"), QStringLiteral("referencesProvider")},
        {QStringLiteral("textDocument/documentSymbol"), QStringLiteral("documentSymbolProvider")},
        {QStringLiteral("workspace/symbol"), QStringLiteral("workspaceSymbolProvider")},
        {QStringLiteral("textDocument/rename"), QStringLiteral("renameProvider")},
        {QStringLiteral("textDocument/prepareRename"), QStringLiteral("renameProvider")},
        {QStringLiteral("textDocument/inlayHint"), QStringLiteral("inlayHintProvider")},
        {QStringLiteral("textDocument/documentHighlight"), QStringLiteral("documentHighlightProvider")},
        {QStringLiteral("textDocument/semanticTokens/full"), QStringLiteral("semanticTokensProvider")},
        {QStringLiteral("textDocument/semanticTokens/range"), QStringLiteral("semanticTokensProvider")},
        {QStringLiteral("textDocument/foldingRange"), QStringLiteral("foldingRangeProvider")},
        {QStringLiteral("textDocument/selectionRange"), QStringLiteral("selectionRangeProvider")},
        {QStringLiteral("textDocument/prepareCallHierarchy"), QStringLiteral("callHierarchyProvider")},
        {QStringLiteral("textDocument/prepareTypeHierarchy"), QStringLiteral("typeHierarchyProvider")},
    };

    const QString capKey = kMethodToCap.value(method);
    if (!capKey.isEmpty()) {
        const auto capable = serversWithCapability(capKey);
        if (!capable.isEmpty()) {
            return capable.first();
        }
    }
    return 0;
}

void LspBridgeApp::onServerStdout(int serverIdx)
{
    if (serverIdx < 0 || serverIdx >= m_servers.size()) {
        return;
    }
    BackendServer *srv = m_servers.at(serverIdx);
    const QByteArray chunk = srv->proc->readAllStandardOutput();
    if (chunk.isEmpty()) {
        return;
    }
    srv->framer.append(chunk);
    QByteArray payload;
    while (srv->framer.takeMessage(payload)) {
        onServerMessage(serverIdx, payload);
    }
}

void LspBridgeApp::onServerMessage(int serverIdx, const QByteArray &payload)
{
    BackendServer *srv = m_servers.at(serverIdx);

    // Fast path for single-server mode: only parse JSON when we need to intercept internal requests or initialize response
    if (!isMuxMode()) {
        if (m_pendingInternals.isEmpty() && !m_hasSingleInitId) {
            sendToClientRaw(payload);
            return;
        }

        QJsonParseError err;
        const QJsonDocument doc = QJsonDocument::fromJson(payload, &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject()) {
            sendToClientRaw(payload);
            return;
        }
        const QJsonObject msg = doc.object();
        const QJsonValue idVal = msg.value(QStringLiteral("id"));

        if (idVal.isString()) {
            const QString idStr = idVal.toString();
            auto it = m_pendingInternals.find(idStr);
            if (it != m_pendingInternals.end()) {
                const PendingInternal pi = it.value();
                m_pendingInternals.erase(it);
                const bool isErr = msg.contains(QStringLiteral("error"));
                QJsonObject resp;
                resp.insert(QStringLiteral("matched"), true);
                if (pi.kind == QLatin1String("semanticTokens")) {
                    resp.insert(QStringLiteral("supported"), true);
                    resp.insert(QStringLiteral("legend"), pi.legend);
                    resp.insert(QStringLiteral("positionEncoding"), pi.positionEncoding);
                    resp.insert(QStringLiteral("result"), isErr ? QJsonValue(QJsonValue::Null) : msg.value(QStringLiteral("result")));
                } else {
                    resp.insert(QStringLiteral("result"), isErr ? QJsonValue(QJsonValue::Null) : msg.value(QStringLiteral("result")));
                }
                replySideChannel(pi.client, resp);
                return;
            }
        }

        if (m_hasSingleInitId && !msg.contains(QStringLiteral("method")) && idVal == m_singleInitId) {
            m_hasSingleInitId = false;
            const QJsonObject caps = msg.value(QStringLiteral("result")).toObject().value(QStringLiteral("capabilities")).toObject();
            srv->caps = caps;
            const QString enc = caps.value(QStringLiteral("positionEncoding")).toString();
            if (!enc.isEmpty()) {
                srv->positionEncoding = enc;
            }
            srv->initialized = true;
        }

        sendToClientRaw(payload);
        return;
    }

    // Multiplexer mode
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(payload, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return;
    }
    const QJsonObject msg = doc.object();
    const bool hasMethod = msg.contains(QStringLiteral("method"));
    const bool hasId = msg.contains(QStringLiteral("id"));

    // 1. Response from backend server
    if (!hasMethod && hasId) {
        const QJsonValue idVal = msg.value(QStringLiteral("id"));

        // 1a. Side-channel internal request response?
        if (idVal.isString()) {
            const QString idStr = idVal.toString();
            auto it = m_pendingInternals.find(idStr);
            if (it != m_pendingInternals.end()) {
                const PendingInternal pi = it.value();
                m_pendingInternals.erase(it);
                const bool isErr = msg.contains(QStringLiteral("error"));
                QJsonObject resp;
                resp.insert(QStringLiteral("matched"), true);
                if (pi.kind == QLatin1String("semanticTokens")) {
                    resp.insert(QStringLiteral("supported"), true);
                    resp.insert(QStringLiteral("legend"), pi.legend);
                    resp.insert(QStringLiteral("positionEncoding"), pi.positionEncoding);
                    resp.insert(QStringLiteral("result"), isErr ? QJsonValue(QJsonValue::Null) : msg.value(QStringLiteral("result")));
                } else {
                    resp.insert(QStringLiteral("result"), isErr ? QJsonValue(QJsonValue::Null) : msg.value(QStringLiteral("result")));
                }
                replySideChannel(pi.client, resp);
                return;
            }
        }

        const qint64 muxId = idVal.toVariant().toLongLong();

        // 1b. Fan-out response?
        auto fit = m_muxReqToFanout.find(muxId);
        if (fit != m_muxReqToFanout.end()) {
            const qint64 fKey = fit.value().first;
            const int sIdx = fit.value().second;
            m_muxReqToFanout.erase(fit);

            auto fanIt = m_fanouts.find(fKey);
            if (fanIt != m_fanouts.end()) {
                const bool isErr = msg.contains(QStringLiteral("error"));
                const QJsonValue val = isErr ? msg.value(QStringLiteral("error")) : msg.value(QStringLiteral("result"));
                fanIt->responses.insert(sIdx, qMakePair(isErr, val));
                fanIt->remaining--;
                if (fanIt->remaining <= 0) {
                    finishFanout(fKey);
                }
            }
            return;
        }

        // 1c. Single-routed response?
        auto rit = m_singleRoutes.find(muxId);
        if (rit != m_singleRoutes.end()) {
            const PendingSingleRoute route = rit.value();
            m_singleRoutes.erase(rit);
            QJsonObject out = msg;
            out.insert(QStringLiteral("id"), route.clientReqId);
            sendToClientJson(out);
            return;
        }
        return;
    }

    // 2. Server -> Client request (has method + id)
    if (hasMethod && hasId) {
        const QString proxyId = QStringLiteral("__srv_%1_%2").arg(serverIdx).arg(m_nextServerReqSeq++);
        m_pendingServerReqs.insert(proxyId, {serverIdx, msg.value(QStringLiteral("id"))});
        QJsonObject fwd = msg;
        fwd.insert(QStringLiteral("id"), proxyId);
        sendToClientJson(fwd);
        return;
    }

    // 3. Server -> Client notification (has method, no id)
    const QString method = msg.value(QStringLiteral("method")).toString();
    if (method == QLatin1String("textDocument/publishDiagnostics")) {
        const QJsonObject params = msg.value(QStringLiteral("params")).toObject();
        const QString uri = params.value(QStringLiteral("uri")).toString();
        if (!uri.isEmpty()) {
            m_rawDiags.insert(diagCacheKey(serverIdx, uri), params.value(QStringLiteral("diagnostics")).toArray());
            publishMergedDiagnostics(uri, params.value(QStringLiteral("version")));
            return;
        }
    }

    sendToClientRaw(payload);
}

void LspBridgeApp::publishMergedDiagnostics(const QString &uri, const QJsonValue &version)
{
    QJsonArray merged;
    for (int i = 0; i < m_servers.size(); ++i) {
        const QJsonArray arr = m_rawDiags.value(diagCacheKey(i, uri));
        for (const QJsonValue &v : arr) {
            merged.append(v);
        }
    }
    QJsonObject params;
    params.insert(QStringLiteral("uri"), uri);
    if (!version.isUndefined() && !version.isNull()) {
        params.insert(QStringLiteral("version"), version);
    }
    params.insert(QStringLiteral("diagnostics"), merged);

    QJsonObject notif;
    notif.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
    notif.insert(QStringLiteral("method"), QStringLiteral("textDocument/publishDiagnostics"));
    notif.insert(QStringLiteral("params"), params);
    sendToClientJson(notif);
}

void LspBridgeApp::finishFanout(qint64 fanoutKey)
{
    auto it = m_fanouts.find(fanoutKey);
    if (it == m_fanouts.end()) {
        return;
    }
    const PendingFanout fan = it.value();
    m_fanouts.erase(it);

    QJsonObject out;
    out.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
    out.insert(QStringLiteral("id"), fan.clientReqId);

    if (fan.method == QLatin1String("initialize")) {
        QList<QJsonObject> capsList;
        for (int i = 0; i < m_servers.size(); ++i) {
            if (!fan.responses.contains(i)) {
                continue;
            }
            const auto &r = fan.responses.value(i);
            if (!r.first && r.second.isObject()) {
                const QJsonObject resObj = r.second.toObject();
                const QJsonObject caps = resObj.value(QStringLiteral("capabilities")).toObject();
                BackendServer *srv = m_servers.at(i);
                srv->caps = caps;
                const QString enc = caps.value(QStringLiteral("positionEncoding")).toString();
                if (!enc.isEmpty()) {
                    srv->positionEncoding = enc;
                }
                const QJsonArray cmds = caps.value(QStringLiteral("executeCommandProvider")).toObject().value(QStringLiteral("commands")).toArray();
                for (const QJsonValue &cv : cmds) {
                    const QString cs = cv.toString();
                    if (!cs.isEmpty()) {
                        srv->commands.insert(cs);
                    }
                }
                srv->initialized = true;
                capsList.append(caps);
            }
        }
        QJsonObject res;
        res.insert(QStringLiteral("capabilities"), mergeCapabilities(capsList));
        QJsonObject info;
        info.insert(QStringLiteral("name"), QStringLiteral("kate-lsp-bridge"));
        info.insert(QStringLiteral("version"), QStringLiteral("2.0"));
        res.insert(QStringLiteral("serverInfo"), info);
        out.insert(QStringLiteral("result"), res);
        sendToClientJson(out);
        return;
    }

    if (fan.method == QLatin1String("shutdown")) {
        out.insert(QStringLiteral("result"), QJsonValue(QJsonValue::Null));
        sendToClientJson(out);
        return;
    }

    if (fan.method == QLatin1String("textDocument/diagnostic")) {
        QJsonArray mergedItems;
        for (int i = 0; i < m_servers.size(); ++i) {
            if (!fan.responses.contains(i)) {
                continue;
            }
            const auto &r = fan.responses.value(i);
            if (!r.first && r.second.isObject()) {
                const QJsonArray items = r.second.toObject().value(QStringLiteral("items")).toArray();
                if (!fan.docUri.isEmpty()) {
                    m_rawDiags.insert(diagCacheKey(i, fan.docUri), items);
                }
                for (const QJsonValue &v : items) {
                    mergedItems.append(v);
                }
            }
        }
        QJsonObject res;
        res.insert(QStringLiteral("kind"), QStringLiteral("full"));
        res.insert(QStringLiteral("items"), mergedItems);
        out.insert(QStringLiteral("result"), res);
        sendToClientJson(out);
        return;
    }

    if (fan.method == QLatin1String("textDocument/codeAction")) {
        QJsonArray mergedActions;
        for (int i = 0; i < m_servers.size(); ++i) {
            if (!fan.responses.contains(i)) {
                continue;
            }
            const auto &r = fan.responses.value(i);
            if (!r.first && r.second.isArray()) {
                const QJsonArray arr = r.second.toArray();
                for (const QJsonValue &v : arr) {
                    if (v.isObject()) {
                        m_codeActionOwners.insert(codeActionOwnerKey(v.toObject()), i);
                    }
                    mergedActions.append(v);
                }
            }
        }
        out.insert(QStringLiteral("result"), filterNonSourceCodeActions(mergedActions, fan.codeActionWantsSource));
        sendToClientJson(out);
        return;
    }

    if (fan.method == QLatin1String("textDocument/hover")) {
        QList<QJsonValue> hovers;
        for (int i = 0; i < m_servers.size(); ++i) {
            if (!fan.responses.contains(i)) {
                continue;
            }
            const auto &r = fan.responses.value(i);
            if (!r.first) {
                hovers.append(r.second);
            }
        }
        out.insert(QStringLiteral("result"), mergeHoverResponses(hovers));
        sendToClientJson(out);
        return;
    }

    out.insert(QStringLiteral("result"), QJsonValue(QJsonValue::Null));
    sendToClientJson(out);
}

void LspBridgeApp::onServerFinished(int serverIdx, int exitCode)
{
    Q_UNUSED(exitCode);
    if (serverIdx < 0 || serverIdx >= m_servers.size()) {
        return;
    }
    m_servers.at(serverIdx)->exited = true;

    // Resolve any pending fan-outs waiting on this server so Kate never hangs
    const QList<qint64> muxKeys = m_muxReqToFanout.keys();
    for (qint64 mk : muxKeys) {
        const auto pair = m_muxReqToFanout.value(mk);
        if (pair.second == serverIdx) {
            m_muxReqToFanout.remove(mk);
            auto fit = m_fanouts.find(pair.first);
            if (fit != m_fanouts.end()) {
                fit->remaining--;
                if (fit->remaining <= 0) {
                    finishFanout(pair.first);
                }
            }
        }
    }

    // If all servers (or the sole server in single-server mode) exited, quit cleanly
    bool anyAlive = false;
    for (const BackendServer *s : m_servers) {
        if (!s->exited) {
            anyAlive = true;
            break;
        }
    }
    if (!anyAlive && !m_shuttingDown) {
        cleanupSideChannelSocket();
        QCoreApplication::quit();
    }
}

// ── Side-channel Unix domain socket ──────────────────────────────────────────

void LspBridgeApp::startSideChannelSocket()
{
    const QString dirPath = sigHelpSocketDir();
    QDir dir(dirPath);
    if (!dir.exists()) {
        dir.mkpath(QStringLiteral("."));
    }
    ::chmod(QFile::encodeName(dirPath).constData(), 0700);

    // Clean stale sockets left by dead bridge processes
    const QFileInfoList stale = dir.entryInfoList({QStringLiteral("*.sock")}, QDir::System | QDir::Files | QDir::NoDotAndDotDot);
    for (const QFileInfo &fi : stale) {
        bool ok = false;
        const qint64 pid = fi.baseName().toLongLong(&ok);
        if (ok && !pidAlive(pid)) {
            QFile::remove(fi.absoluteFilePath());
        }
    }

    m_socketPath = dirPath + QStringLiteral("/%1.sock").arg(QCoreApplication::applicationPid());
    QFile::remove(m_socketPath);

    m_localServer = new QLocalServer(this);
    m_localServer->setSocketOptions(QLocalServer::UserAccessOption);
    if (!m_localServer->listen(m_socketPath)) {
        delete m_localServer;
        m_localServer = nullptr;
        m_socketPath.clear();
        return;
    }
    ::chmod(QFile::encodeName(m_socketPath).constData(), 0600);
    connect(m_localServer, &QLocalServer::newConnection, this, &LspBridgeApp::onSideChannelConnection);
}

void LspBridgeApp::cleanupSideChannelSocket()
{
    if (m_localServer) {
        m_localServer->close();
        m_localServer->deleteLater();
        m_localServer = nullptr;
    }
    if (!m_socketPath.isEmpty()) {
        QFile::remove(m_socketPath);
        m_socketPath.clear();
    }
}

void LspBridgeApp::onSideChannelConnection()
{
    while (m_localServer && m_localServer->hasPendingConnections()) {
        QLocalSocket *client = m_localServer->nextPendingConnection();
        if (!client) {
            continue;
        }
        auto *buf = new QByteArray();
        auto *timeout = new QTimer(client);
        timeout->setSingleShot(true);
        timeout->setInterval(4500);
        connect(timeout, &QTimer::timeout, client, [client]() {
            if (client->state() == QLocalSocket::ConnectedState) {
                client->write("{\"matched\":false,\"result\":null}\n");
                client->flush();
                client->disconnectFromServer();
            }
        });
        timeout->start();

        connect(client, &QLocalSocket::readyRead, this, [this, client, buf]() {
            buf->append(client->readAll());
            const int nl = buf->indexOf('\n');
            if (nl < 0) {
                return;
            }
            const QByteArray line = buf->left(nl);
            buf->clear();
            client->disconnect(this);
            handleSideChannelRequest(client, line);
        });
        connect(client, &QLocalSocket::disconnected, client, [client, buf]() {
            delete buf;
            client->deleteLater();
        });
    }
}

void LspBridgeApp::replySideChannel(QLocalSocket *client, const QJsonObject &obj)
{
    if (!client) {
        return;
    }
    if (client->state() == QLocalSocket::ConnectedState) {
        QByteArray out = QJsonDocument(obj).toJson(QJsonDocument::Compact);
        out.append('\n');
        client->write(out);
        client->flush();
        client->disconnectFromServer();
    }
}

void LspBridgeApp::handleSideChannelRequest(QLocalSocket *client, const QByteArray &lineBytes)
{
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(lineBytes, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        QJsonObject fail;
        fail.insert(QStringLiteral("matched"), false);
        fail.insert(QStringLiteral("result"), QJsonValue(QJsonValue::Null));
        replySideChannel(client, fail);
        return;
    }

    const QJsonObject req = doc.object();
    const QString method = req.value(QStringLiteral("method")).toString(QStringLiteral("signatureHelp"));
    const QString uri = req.value(QStringLiteral("uri")).toString();

    if (uri.isEmpty() || !m_openUris.contains(uri)) {
        QJsonObject miss;
        miss.insert(QStringLiteral("matched"), false);
        miss.insert(QStringLiteral("result"), QJsonValue(QJsonValue::Null));
        replySideChannel(client, miss);
        return;
    }

    if (method == QLatin1String("semanticTokens")) {
        int targetIdx = -1;
        QJsonObject legend;
        QString posEnc = QStringLiteral("utf-16");
        for (int i = 0; i < m_servers.size(); ++i) {
            const BackendServer *s = m_servers.at(i);
            if (s->exited) {
                continue;
            }
            const QJsonObject sem = s->caps.value(QStringLiteral("semanticTokensProvider")).toObject();
            const QJsonValue fullVal = sem.value(QStringLiteral("full"));
            const bool supportsFull = (fullVal.isBool() && fullVal.toBool()) || fullVal.isObject();
            if (supportsFull && sem.value(QStringLiteral("legend")).isObject()) {
                targetIdx = i;
                legend = sem.value(QStringLiteral("legend")).toObject();
                posEnc = s->positionEncoding;
                break;
            }
        }
        if (targetIdx < 0) {
            QJsonObject unsupported;
            unsupported.insert(QStringLiteral("matched"), true);
            unsupported.insert(QStringLiteral("supported"), false);
            unsupported.insert(QStringLiteral("legend"), QJsonValue(QJsonValue::Null));
            unsupported.insert(QStringLiteral("positionEncoding"), posEnc);
            unsupported.insert(QStringLiteral("result"), QJsonValue(QJsonValue::Null));
            replySideChannel(client, unsupported);
            return;
        }

        const QString reqId = QStringLiteral("__kate_semtok_%1").arg(m_nextInternalId++);
        PendingInternal pi;
        pi.client = client;
        pi.kind = QStringLiteral("semanticTokens");
        pi.legend = legend;
        pi.positionEncoding = posEnc;
        pi.serverIndex = targetIdx;
        m_pendingInternals.insert(reqId, pi);

        QJsonObject td;
        td.insert(QStringLiteral("uri"), uri);
        QJsonObject params;
        params.insert(QStringLiteral("textDocument"), td);
        QJsonObject lspReq;
        lspReq.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
        lspReq.insert(QStringLiteral("id"), reqId);
        lspReq.insert(QStringLiteral("method"), QStringLiteral("textDocument/semanticTokens/full"));
        lspReq.insert(QStringLiteral("params"), params);
        sendToServerJson(targetIdx, lspReq);

        QTimer::singleShot(4000, this, [this, reqId]() {
            auto it = m_pendingInternals.find(reqId);
            if (it != m_pendingInternals.end()) {
                const PendingInternal timedOut = it.value();
                m_pendingInternals.erase(it);
                QJsonObject resp;
                resp.insert(QStringLiteral("matched"), true);
                resp.insert(QStringLiteral("supported"), true);
                resp.insert(QStringLiteral("legend"), timedOut.legend);
                resp.insert(QStringLiteral("positionEncoding"), timedOut.positionEncoding);
                resp.insert(QStringLiteral("result"), QJsonValue(QJsonValue::Null));
                replySideChannel(timedOut.client, resp);
            }
        });
        return;
    }

    // Default: signatureHelp
    int targetIdx = -1;
    if (!isMuxMode()) {
        targetIdx = 0;
    } else {
        const auto capable = serversWithCapability(QStringLiteral("signatureHelpProvider"));
        if (!capable.isEmpty()) {
            targetIdx = capable.first();
        }
    }
    if (targetIdx < 0) {
        QJsonObject resp;
        resp.insert(QStringLiteral("matched"), true);
        resp.insert(QStringLiteral("result"), QJsonValue(QJsonValue::Null));
        replySideChannel(client, resp);
        return;
    }

    const QString reqId = QStringLiteral("__kate_sighelp_%1").arg(m_nextInternalId++);
    PendingInternal pi;
    pi.client = client;
    pi.kind = QStringLiteral("signatureHelp");
    pi.serverIndex = targetIdx;
    m_pendingInternals.insert(reqId, pi);

    QJsonObject td;
    td.insert(QStringLiteral("uri"), uri);
    QJsonObject pos;
    pos.insert(QStringLiteral("line"), req.value(QStringLiteral("line")).toInt());
    pos.insert(QStringLiteral("character"), req.value(QStringLiteral("character")).toInt());
    QJsonObject params;
    params.insert(QStringLiteral("textDocument"), td);
    params.insert(QStringLiteral("position"), pos);
    QJsonObject lspReq;
    lspReq.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
    lspReq.insert(QStringLiteral("id"), reqId);
    lspReq.insert(QStringLiteral("method"), QStringLiteral("textDocument/signatureHelp"));
    lspReq.insert(QStringLiteral("params"), params);
    sendToServerJson(targetIdx, lspReq);

    QTimer::singleShot(2000, this, [this, reqId]() {
        auto it = m_pendingInternals.find(reqId);
        if (it != m_pendingInternals.end()) {
            const PendingInternal timedOut = it.value();
            m_pendingInternals.erase(it);
            QJsonObject resp;
            resp.insert(QStringLiteral("matched"), true);
            resp.insert(QStringLiteral("result"), QJsonValue(QJsonValue::Null));
            replySideChannel(timedOut.client, resp);
        }
    });
}

} // namespace LspBridge
