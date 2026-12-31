#include "copilotclient.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <csignal>

namespace
{
constexpr auto kExpectedBackendVersion = "0.3.6";
}

CopilotClient::CopilotClient(QObject *parent)
    : QObject(parent)
{
    m_config = CopilotConfig::load();
}

CopilotClient::~CopilotClient()
{
    cancelCompletion();
    cancelChatStream();
    cancelInlineEditStream();
    if (m_process && m_process->state() != QProcess::NotRunning) {
        m_process->terminate();
        if (!m_process->waitForFinished(1500)) {
            m_process->kill();
        }
    }
}

void CopilotClient::setConfig(const CopilotConfig &config)
{
    const bool endpointChanged = (m_config.serverHost != config.serverHost || m_config.serverPort != config.serverPort);
    m_config = config;
    if (endpointChanged) {
        m_online = false;
        m_startRequested = false;
        if (m_process && m_process->state() != QProcess::NotRunning) {
            m_process->terminate();
            m_process->waitForFinished(1000);
        }
        checkHealthAndAutoStart();
    } else if (m_online) {
        pushConfigToBackend();
    } else if (config.completionEnabled) {
        ensureStarted();
    }
}

void CopilotClient::ensureStarted()
{
    if (m_online || m_startRequested) {
        return;
    }
    m_startRequested = true;
    checkHealthAndAutoStart();
}

QString CopilotClient::findBackendScript() const
{
    const QStringList candidates = {
        QStandardPaths::locate(QStandardPaths::GenericDataLocation, QStringLiteral("kate-copilot/backend/server.py")),
        QDir::homePath() + QStringLiteral("/.local/share/kate-copilot/backend/server.py"),
#ifdef KATE_COPILOT_BACKEND_SCRIPT
        QStringLiteral(KATE_COPILOT_BACKEND_SCRIPT),
#endif
    };
    for (const QString &path : candidates) {
        if (!path.isEmpty() && QFileInfo::exists(path)) {
            return path;
        }
    }
    return QString();
}

void CopilotClient::checkHealthAndAutoStart()
{
    m_startRequested = true;
    QUrl url(m_config.baseUrl() + QStringLiteral("/health"));
    QNetworkRequest req(url);
    req.setTransferTimeout(2500);
    QNetworkReply *reply = m_nam.get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        const QByteArray body = reply->readAll();
        const auto netErr = reply->error();
        const QString errStr = reply->errorString();
        reply->deleteLater();
        if (netErr == QNetworkReply::NoError) {
            const QJsonObject obj = QJsonDocument::fromJson(body).object();
            const QString ver = obj.value(QStringLiteral("version")).toString();
            const qint64 remotePid = static_cast<qint64>(obj.value(QStringLiteral("pid")).toInteger(0));
            const qint64 remoteParentPid = static_cast<qint64>(obj.value(QStringLiteral("parent_pid")).toInteger(0));
            const bool parentDead = remoteParentPid > 0
                && remoteParentPid != QCoreApplication::applicationPid()
                && ::kill(static_cast<pid_t>(remoteParentPid), 0) != 0;
            if (m_config.autoStart && (ver != QLatin1String(kExpectedBackendVersion) || parentDead) && remotePid > 0 && m_startRetries < 6) {
                // Outdated or dying backend from a previous Kate instance is still occupying the port: restart it.
                m_online = false;
                Q_EMIT backendStatusChanged(false, QStringLiteral("Restarting local backend..."));
                ::kill(static_cast<pid_t>(remotePid), SIGTERM);
                scheduleHealthRetry();
                return;
            }
            m_online = true;
            m_startRetries = 0;
            Q_EMIT backendStatusChanged(true, QStringLiteral("Backend connected v%1 (%2)").arg(ver, m_config.baseUrl()));
            return;
        }
        m_online = false;
        if (m_config.autoStart && (!m_process || m_process->state() == QProcess::NotRunning)) {
            startBackendProcess();
        } else if (m_process && m_process->state() != QProcess::NotRunning && m_startRetries < 10) {
            scheduleHealthRetry();
        } else {
            m_startRequested = false;
            Q_EMIT backendStatusChanged(false, QStringLiteral("Backend disconnected: %1").arg(errStr));
        }
    });
}

void CopilotClient::startBackendProcess()
{
    const QString script = findBackendScript();
    if (script.isEmpty()) {
        Q_EMIT backendStatusChanged(false, QStringLiteral("Could not find backend/server.py"));
        return;
    }
    if (!m_process) {
        m_process = new QProcess(this);
        m_process->setProcessChannelMode(QProcess::MergedChannels);
    }
    m_startRetries = 0;
    Q_EMIT backendStatusChanged(false, QStringLiteral("Starting local backend..."));
    m_process->start(QStringLiteral("python3"),
                     {script,
                      QStringLiteral("--host"),
                      m_config.serverHost,
                      QStringLiteral("--port"),
                      QString::number(m_config.serverPort),
                      QStringLiteral("--parent-pid"),
                      QString::number(QCoreApplication::applicationPid())});
    scheduleHealthRetry();
}

void CopilotClient::scheduleHealthRetry()
{
    ++m_startRetries;
    QTimer::singleShot(350, this, &CopilotClient::checkHealthAndAutoStart);
}

void CopilotClient::cancelCompletion()
{
    if (QNetworkReply *reply = m_completionReply.data()) {
        m_completionReply = nullptr;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
}

int CopilotClient::requestCompletion(const CompletionPayload &comp)
{
    cancelCompletion();
    const int reqId = m_nextCompletionId++;

    QJsonObject payload;
    payload.insert(QStringLiteral("prefix"), comp.prefix);
    payload.insert(QStringLiteral("suffix"), comp.suffix);
    payload.insert(QStringLiteral("full_text"), comp.fullText);
    payload.insert(QStringLiteral("header_text"), comp.headerText);
    payload.insert(QStringLiteral("language"), comp.language);
    payload.insert(QStringLiteral("filename"), comp.filename);
    payload.insert(QStringLiteral("file_path"), comp.filePath);
    payload.insert(QStringLiteral("workspace_dir"), comp.workspaceDir);
    payload.insert(QStringLiteral("cursor_line"), comp.cursorLine);
    payload.insert(QStringLiteral("cursor_col"), comp.cursorCol);
    payload.insert(QStringLiteral("tab_size"), comp.tabSize);
    payload.insert(QStringLiteral("insert_spaces"), comp.insertSpaces);
    payload.insert(QStringLiteral("trigger_kind"), comp.triggerKind);
    payload.insert(QStringLiteral("extra_files"), comp.extraFiles);
    payload.insert(QStringLiteral("provider"), m_config.completionProvider);
    payload.insert(QStringLiteral("model"), m_config.completionModel);
    payload.insert(QStringLiteral("max_tokens"), m_config.completionMaxTokens);
    payload.insert(QStringLiteral("temperature"), m_config.completionTemperature);

    QNetworkRequest req(QUrl(m_config.baseUrl() + QStringLiteral("/complete")));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setTransferTimeout(25000);

    QNetworkReply *reply = m_nam.post(req, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    m_completionReply = reply;

    connect(reply, &QNetworkReply::finished, this, [this, reply, reqId]() {
        const bool isCurrent = (m_completionReply == reply);
        if (isCurrent) {
            m_completionReply = nullptr;
        }
        const QByteArray body = reply->readAll();
        const auto netErr = reply->error();
        const QString errStr = reply->errorString();
        reply->deleteLater();

        if (!isCurrent || netErr == QNetworkReply::OperationCanceledError) {
            return;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(body);
        const QJsonObject obj = doc.object();
        if (netErr != QNetworkReply::NoError) {
            const QString msg = obj.value(QStringLiteral("error")).toString(errStr);
            Q_EMIT completionError(reqId, msg);
            return;
        }
        m_online = true;
        QStringList items;
        QList<CompletionItem> richItems;
        const QJsonArray richArr = obj.value(QStringLiteral("completion_items")).toArray();
        for (const QJsonValue &val : richArr) {
            if (!val.isObject()) {
                continue;
            }
            const QJsonObject itemObj = val.toObject();
            const QString s = itemObj.value(QStringLiteral("text")).toString();
            if (s.isEmpty()) {
                continue;
            }
            CompletionItem ci;
            ci.text = s;
            const QJsonValue rsVal = itemObj.value(QStringLiteral("replace_start"));
            const QJsonValue reVal = itemObj.value(QStringLiteral("replace_end"));
            if (rsVal.isObject() && reVal.isObject()) {
                const QJsonObject rs = rsVal.toObject();
                const QJsonObject re = reVal.toObject();
                ci.replaceStartLine = rs.value(QStringLiteral("line")).toInt(-1);
                ci.replaceStartCol = rs.value(QStringLiteral("character")).toInt(-1);
                ci.replaceEndLine = re.value(QStringLiteral("line")).toInt(-1);
                ci.replaceEndCol = re.value(QStringLiteral("character")).toInt(-1);
            }
            items.append(s);
            richItems.append(ci);
        }
        if (items.isEmpty()) {
            const QJsonArray arr = obj.value(QStringLiteral("completions")).toArray();
            for (const QJsonValue &val : arr) {
                const QString s = val.toString();
                if (!s.isEmpty()) {
                    items.append(s);
                    CompletionItem ci;
                    ci.text = s;
                    richItems.append(ci);
                }
            }
        }
        if (items.isEmpty()) {
            const QString single = obj.value(QStringLiteral("completion")).toString();
            if (!single.isEmpty()) {
                items.append(single);
                CompletionItem ci;
                ci.text = single;
                richItems.append(ci);
            }
        }
        Q_EMIT completionsReady(reqId, items);
        Q_EMIT completionItemsReady(reqId, richItems);
    });

    return reqId;
}

void CopilotClient::cancelChatStream()
{
    if (QNetworkReply *reply = m_chatReply.data()) {
        m_chatReply = nullptr;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    m_sseBuffer.clear();
}

void CopilotClient::startChatStream(const QJsonArray &messages, const QJsonObject &context)
{
    cancelChatStream();

    QJsonObject payload;
    payload.insert(QStringLiteral("messages"), messages);
    payload.insert(QStringLiteral("context"), context);
    payload.insert(QStringLiteral("provider"), m_config.chatProvider);
    payload.insert(QStringLiteral("model"), m_config.chatModel);
    payload.insert(QStringLiteral("max_tokens"), m_config.chatMaxTokens);
    payload.insert(QStringLiteral("temperature"), m_config.chatTemperature);
    if (!m_config.chatReasoningEffort.isEmpty()) {
        payload.insert(QStringLiteral("reasoning_effort"), m_config.chatReasoningEffort);
    }
    payload.insert(QStringLiteral("system_prompt"), m_config.systemPrompt);
    payload.insert(QStringLiteral("stream"), true);

    QNetworkRequest req(QUrl(m_config.baseUrl() + QStringLiteral("/chat")));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setRawHeader("Accept", "text/event-stream");
    req.setTransferTimeout(180000);

    QNetworkReply *reply = m_nam.post(req, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    m_chatReply = reply;
    m_sseBuffer.clear();

    connect(reply, &QNetworkReply::readyRead, this, [this, reply]() {
        if (m_chatReply != reply) {
            return;
        }
        m_sseBuffer.append(reply->readAll());
        processSseBuffer();
    });

    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        const bool isCurrent = (m_chatReply == reply);
        if (isCurrent) {
            m_sseBuffer.append(reply->readAll());
            processSseBuffer();
            m_chatReply = nullptr;
        }
        const auto netErr = reply->error();
        const QString errStr = reply->errorString();
        reply->deleteLater();

        if (!isCurrent) {
            return;
        }
        if (netErr == QNetworkReply::OperationCanceledError) {
            Q_EMIT chatFinished();
            return;
        }
        if (netErr != QNetworkReply::NoError) {
            if (netErr == QNetworkReply::ConnectionRefusedError && m_config.autoStart) {
                m_online = false;
                checkHealthAndAutoStart();
            }
            QString msg = errStr;
            const QJsonDocument doc = QJsonDocument::fromJson(m_sseBuffer);
            if (doc.isObject() && doc.object().contains(QStringLiteral("error"))) {
                msg = doc.object().value(QStringLiteral("error")).toString();
            }
            m_sseBuffer.clear();
            Q_EMIT chatError(msg);
            return;
        }
        m_sseBuffer.clear();
        Q_EMIT chatFinished();
    });
}

void CopilotClient::processSseBuffer()
{
    while (true) {
        const int nlIdx = m_sseBuffer.indexOf('\n');
        if (nlIdx < 0) {
            break;
        }
        QByteArray line = m_sseBuffer.left(nlIdx);
        m_sseBuffer.remove(0, nlIdx + 1);
        line = line.trimmed();
        if (!line.startsWith("data:")) {
            continue;
        }
        const QByteArray jsonBytes = line.mid(5).trimmed();
        if (jsonBytes.isEmpty()) {
            continue;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(jsonBytes);
        if (!doc.isObject()) {
            continue;
        }
        const QJsonObject obj = doc.object();
        if (obj.contains(QStringLiteral("error"))) {
            Q_EMIT chatError(obj.value(QStringLiteral("error")).toString());
            return;
        }
        if (obj.contains(QStringLiteral("agent_edit")) && obj.value(QStringLiteral("agent_edit")).isObject()) {
            const QJsonObject eo = obj.value(QStringLiteral("agent_edit")).toObject();
            AgentFileEdit edit;
            edit.path = eo.value(QStringLiteral("path")).toString();
            edit.relPath = eo.value(QStringLiteral("rel_path")).toString();
            edit.existedBefore = eo.value(QStringLiteral("existed")).toBool(true);
            edit.originalText = eo.value(QStringLiteral("original")).toString();
            edit.updatedText = eo.value(QStringLiteral("updated")).toString();
            edit.addedLines = eo.value(QStringLiteral("added")).toInt();
            edit.removedLines = eo.value(QStringLiteral("removed")).toInt();
            edit.startLine = eo.value(QStringLiteral("start_line")).toInt(1);
            edit.endLine = eo.value(QStringLiteral("end_line")).toInt(edit.startLine);
            if (!edit.path.isEmpty()) {
                Q_EMIT agentEditReceived(edit);
            }
            continue;
        }
        const QString delta = obj.value(QStringLiteral("delta")).toString();
        if (!delta.isEmpty()) {
            Q_EMIT chatDelta(delta);
        }
    }
}

void CopilotClient::cancelInlineEditStream()
{
    if (QNetworkReply *reply = m_editReply.data()) {
        m_editReply = nullptr;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    m_editSseBuffer.clear();
    m_editCleanedCode.clear();
    m_editHasCleaned = false;
}

void CopilotClient::startInlineEditStream(const InlineEditPayload &edit)
{
    cancelInlineEditStream();

    QJsonObject payload;
    payload.insert(QStringLiteral("instruction"), edit.instruction);
    payload.insert(QStringLiteral("selected_text"), edit.selectedText);
    payload.insert(QStringLiteral("prefix"), edit.prefix);
    payload.insert(QStringLiteral("suffix"), edit.suffix);
    payload.insert(QStringLiteral("language"), edit.language);
    payload.insert(QStringLiteral("filename"), edit.filename);
    payload.insert(QStringLiteral("file_path"), edit.filePath);
    payload.insert(QStringLiteral("workspace_dir"), edit.workspaceDir);
    payload.insert(QStringLiteral("start_line"), edit.startLine);
    payload.insert(QStringLiteral("end_line"), edit.endLine);
    payload.insert(QStringLiteral("provider"), m_config.chatProvider);
    payload.insert(QStringLiteral("model"), m_config.chatModel);
    payload.insert(QStringLiteral("max_tokens"), m_config.chatMaxTokens);
    payload.insert(QStringLiteral("temperature"), 0.2);
    payload.insert(QStringLiteral("stream"), true);

    QNetworkRequest req(QUrl(m_config.baseUrl() + QStringLiteral("/edit")));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setRawHeader("Accept", "text/event-stream");
    req.setTransferTimeout(180000);

    QNetworkReply *reply = m_nam.post(req, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    m_editReply = reply;
    m_editSseBuffer.clear();
    m_editCleanedCode.clear();
    m_editHasCleaned = false;

    connect(reply, &QNetworkReply::readyRead, this, [this, reply]() {
        if (m_editReply != reply) {
            return;
        }
        m_editSseBuffer.append(reply->readAll());
        processEditSseBuffer();
    });

    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        const bool isCurrent = (m_editReply == reply);
        if (isCurrent) {
            m_editSseBuffer.append(reply->readAll());
            processEditSseBuffer();
            m_editReply = nullptr;
        }
        const auto netErr = reply->error();
        const QString errStr = reply->errorString();
        reply->deleteLater();

        if (!isCurrent) {
            return;
        }
        if (netErr == QNetworkReply::OperationCanceledError) {
            m_editSseBuffer.clear();
            return;
        }
        if (netErr != QNetworkReply::NoError) {
            if (netErr == QNetworkReply::ConnectionRefusedError && m_config.autoStart) {
                m_online = false;
                checkHealthAndAutoStart();
            }
            QString msg = errStr;
            const QJsonDocument doc = QJsonDocument::fromJson(m_editSseBuffer);
            if (doc.isObject() && doc.object().contains(QStringLiteral("error"))) {
                msg = doc.object().value(QStringLiteral("error")).toString();
            }
            m_editSseBuffer.clear();
            Q_EMIT inlineEditError(msg);
            return;
        }
        m_editSseBuffer.clear();
        Q_EMIT inlineEditFinished(m_editHasCleaned ? m_editCleanedCode : QString());
    });
}

void CopilotClient::processEditSseBuffer()
{
    while (true) {
        const int nlIdx = m_editSseBuffer.indexOf('\n');
        if (nlIdx < 0) {
            break;
        }
        QByteArray line = m_editSseBuffer.left(nlIdx);
        m_editSseBuffer.remove(0, nlIdx + 1);
        line = line.trimmed();
        if (!line.startsWith("data:")) {
            continue;
        }
        const QByteArray jsonBytes = line.mid(5).trimmed();
        if (jsonBytes.isEmpty()) {
            continue;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(jsonBytes);
        if (!doc.isObject()) {
            continue;
        }
        const QJsonObject obj = doc.object();
        if (obj.contains(QStringLiteral("error"))) {
            Q_EMIT inlineEditError(obj.value(QStringLiteral("error")).toString());
            return;
        }
        if (obj.contains(QStringLiteral("cleaned"))) {
            m_editCleanedCode = obj.value(QStringLiteral("cleaned")).toString();
            m_editHasCleaned = true;
        }
        const QString delta = obj.value(QStringLiteral("delta")).toString();
        if (!delta.isEmpty()) {
            Q_EMIT inlineEditDelta(delta);
        }
    }
}

void CopilotClient::pushConfigToBackend()
{
    QNetworkRequest req(QUrl(m_config.baseUrl() + QStringLiteral("/config")));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setTransferTimeout(5000);
    QNetworkReply *reply = m_nam.post(req, QJsonDocument(m_config.toJson()).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, reply, &QNetworkReply::deleteLater);
}

void CopilotClient::fetchModels(const QString &provider)
{
    QUrl url(m_config.baseUrl() + QStringLiteral("/models"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("provider"), provider);
    url.setQuery(query);

    QNetworkRequest req(url);
    req.setTransferTimeout(10000);
    QNetworkReply *reply = m_nam.get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, provider]() {
        const auto netErr = reply->error();
        const QByteArray body = reply->readAll();
        reply->deleteLater();
        if (netErr == QNetworkReply::ConnectionRefusedError && m_config.autoStart) {
            m_online = false;
            checkHealthAndAutoStart();
        }
        QStringList models;
        const QJsonDocument doc = QJsonDocument::fromJson(body);
        const QJsonArray arr = doc.object().value(QStringLiteral("models")).toArray();
        for (const QJsonValue &val : arr) {
            const QString s = val.toString();
            if (!s.isEmpty()) {
                models.append(s);
            }
        }
        Q_EMIT modelsReceived(provider, models);
    });
}

void CopilotClient::fetchModelInfo(const QString &provider, const QString &model)
{
    if (provider.isEmpty() || model.isEmpty()) {
        return;
    }
    QUrl url(m_config.baseUrl() + QStringLiteral("/model-info"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("provider"), provider);
    query.addQueryItem(QStringLiteral("model"), model);
    url.setQuery(query);

    QNetworkRequest req(url);
    req.setTransferTimeout(6000);
    QNetworkReply *reply = m_nam.get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, provider, model]() {
        const QByteArray body = reply->readAll();
        reply->deleteLater();
        const QJsonDocument doc = QJsonDocument::fromJson(body);
        const int ctxWin = doc.object().value(QStringLiteral("context_window")).toInt(0);
        Q_EMIT modelInfoReceived(provider, model, ctxWin);
    });
}

void CopilotClient::checkCopilotAuthStatus()
{
    QNetworkRequest req(QUrl(m_config.baseUrl() + QStringLiteral("/copilot/status")));
    req.setTransferTimeout(15000);
    QNetworkReply *reply = m_nam.get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        const QByteArray body = reply->readAll();
        const auto netErr = reply->error();
        const QString errStr = reply->errorString();
        reply->deleteLater();
        const QJsonObject obj = QJsonDocument::fromJson(body).object();
        if (netErr != QNetworkReply::NoError && obj.isEmpty()) {
            Q_EMIT copilotAuthStatus(false, QString(), QStringLiteral("Offline"), errStr, false, false);
            return;
        }
        Q_EMIT copilotAuthStatus(
            obj.value(QStringLiteral("signed_in")).toBool(false),
            obj.value(QStringLiteral("user")).toString(),
            obj.value(QStringLiteral("status")).toString(),
            obj.value(QStringLiteral("message")).toString(obj.value(QStringLiteral("error")).toString()),
            obj.value(QStringLiteral("lsp_available")).toBool(false),
            obj.value(QStringLiteral("cli_available")).toBool(false));
    });
}

void CopilotClient::startCopilotSignIn()
{
    QNetworkRequest req(QUrl(m_config.baseUrl() + QStringLiteral("/copilot/signin")));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setTransferTimeout(20000);
    QNetworkReply *reply = m_nam.post(req, QByteArrayLiteral("{}"));
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        const QByteArray body = reply->readAll();
        const auto netErr = reply->error();
        const QString errStr = reply->errorString();
        reply->deleteLater();
        const QJsonObject obj = QJsonDocument::fromJson(body).object();
        if (netErr != QNetworkReply::NoError) {
            const QString msg = obj.value(QStringLiteral("error")).toString(errStr);
            Q_EMIT copilotSignInStarted(QString(), QString(), QStringLiteral("Error"), msg);
            return;
        }
        Q_EMIT copilotSignInStarted(
            obj.value(QStringLiteral("user_code")).toString(),
            obj.value(QStringLiteral("verification_uri")).toString(QStringLiteral("https://github.com/login/device")),
            obj.value(QStringLiteral("status")).toString(),
            QString());
    });
}

void CopilotClient::signOutCopilot()
{
    QNetworkRequest req(QUrl(m_config.baseUrl() + QStringLiteral("/copilot/signout")));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setTransferTimeout(10000);
    QNetworkReply *reply = m_nam.post(req, QByteArrayLiteral("{}"));
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        checkCopilotAuthStatus();
    });
}

void CopilotClient::fetchUsage(bool refresh)
{
    QUrl url(m_config.baseUrl() + QStringLiteral("/usage"));
    if (refresh) {
        QUrlQuery q;
        q.addQueryItem(QStringLiteral("refresh"), QStringLiteral("1"));
        url.setQuery(q);
    }
    QNetworkRequest req(url);
    req.setTransferTimeout(12000);
    QNetworkReply *reply = m_nam.get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        const QByteArray body = reply->readAll();
        const auto netErr = reply->error();
        reply->deleteLater();
        if (netErr != QNetworkReply::NoError) {
            return;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(body);
        if (doc.isObject()) {
            Q_EMIT usageUpdated(doc.object());
        }
    });
}

void CopilotClient::reportCompletionAccepted()
{
    QNetworkRequest req(QUrl(m_config.baseUrl() + QStringLiteral("/usage/accepted")));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setTransferTimeout(4000);
    QNetworkReply *reply = m_nam.post(req, QByteArrayLiteral("{}"));
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        fetchUsage(false);
    });
}
