#include "aicommitgenerator.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QUrl>

namespace {
constexpr int kRequestTimeoutMs = 60000;

QString extractApiError(const QByteArray &body, const QString &fallback)
{
    const QJsonDocument doc = QJsonDocument::fromJson(body);
    if (doc.isObject()) {
        const QJsonObject obj = doc.object();
        if (obj.contains(QStringLiteral("error"))) {
            const QJsonValue err = obj.value(QStringLiteral("error"));
            if (err.isString() && !err.toString().trimmed().isEmpty()) {
                return err.toString().trimmed();
            }
            if (err.isObject()) {
                const QString m = err.toObject().value(QStringLiteral("message")).toString().trimmed();
                if (!m.isEmpty()) {
                    return m;
                }
            }
        }
    }
    return fallback;
}
} // namespace

AiCommitGenerator::AiCommitGenerator(QObject *parent)
    : QObject(parent)
{
    m_timeout.setSingleShot(true);
    m_timeout.setInterval(kRequestTimeoutMs);
    connect(&m_timeout, &QTimer::timeout, this, [this]() {
        if (m_reply) {
            m_reply->abort();
        }
        finishError(QStringLiteral("AI commit summary timed out. Check that your LLM server is responding."));
    });
}

AiCommitGenerator::~AiCommitGenerator()
{
    cancel();
}

QString AiCommitGenerator::copilotConfigPath()
{
    const QString xdg = qEnvironmentVariable("XDG_CONFIG_HOME").trimmed();
    const QString base = xdg.isEmpty() ? (QDir::homePath() + QStringLiteral("/.config")) : xdg;
    return base + QStringLiteral("/kate-copilot/config.json");
}

AiCommitGenerator::CopilotEndpointConfig AiCommitGenerator::loadCopilotConfig()
{
    CopilotEndpointConfig cfg;
    QFile f(copilotConfigPath());
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
        return cfg;
    }
    cfg.configExists = true;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) {
        return cfg;
    }
    const QJsonObject root = doc.object();
    const QJsonObject srv = root.value(QStringLiteral("server")).toObject();
    if (!srv.value(QStringLiteral("host")).toString().trimmed().isEmpty()) {
        cfg.backendHost = srv.value(QStringLiteral("host")).toString().trimmed();
    }
    if (srv.value(QStringLiteral("port")).toInt() > 0) {
        cfg.backendPort = srv.value(QStringLiteral("port")).toInt();
    }

    const QJsonObject chat = root.value(QStringLiteral("chat")).toObject();
    if (!chat.value(QStringLiteral("provider")).toString().trimmed().isEmpty()) {
        cfg.chatProvider = chat.value(QStringLiteral("provider")).toString().trimmed();
    }
    if (!chat.value(QStringLiteral("model")).toString().trimmed().isEmpty()) {
        cfg.chatModel = chat.value(QStringLiteral("model")).toString().trimmed();
    }

    const QJsonObject providers = root.value(QStringLiteral("providers")).toObject();
    const QJsonObject pObj = providers.value(cfg.chatProvider).toObject();
    cfg.providerBaseUrl = pObj.value(QStringLiteral("base_url")).toString().trimmed();
    while (cfg.providerBaseUrl.endsWith(QLatin1Char('/'))) {
        cfg.providerBaseUrl.chop(1);
    }
    cfg.providerApiKey = pObj.value(QStringLiteral("api_key")).toString().trimmed();
    if (cfg.providerApiKey.isEmpty() && cfg.chatProvider == QLatin1String("openai")) {
        cfg.providerApiKey = qEnvironmentVariable("OPENAI_API_KEY").trimmed();
    }
    return cfg;
}

QString AiCommitGenerator::cleanCommitMessage(const QString &raw)
{
    if (raw.isEmpty()) {
        return {};
    }
    QString s = raw;
    s.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));

    // Remove <think>...</think> reasoning blocks if present
    static const QRegularExpression thinkClosed(QStringLiteral("<think>.*?</think>"),
                                                QRegularExpression::DotMatchesEverythingOption | QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression thinkOpen(QStringLiteral("<think>.*$"),
                                              QRegularExpression::DotMatchesEverythingOption | QRegularExpression::CaseInsensitiveOption);
    s.remove(thinkClosed);
    s.remove(thinkOpen);

    // Strip markdown fences
    static const QRegularExpression fenced(QStringLiteral("^\\s*```[a-zA-Z0-9_+-]*\\n(.*?)\\n?```\\s*$"),
                                           QRegularExpression::DotMatchesEverythingOption);
    const QRegularExpressionMatch fm = fenced.match(s);
    if (fm.hasMatch()) {
        s = fm.captured(1);
    } else {
        static const QRegularExpression openFence(QStringLiteral("^\\s*```[a-zA-Z0-9_+-]*\\n?"));
        static const QRegularExpression closeFence(QStringLiteral("\\n?```\\s*$"));
        s.remove(openFence);
        s.remove(closeFence);
    }

    // Pick first meaningful non-empty line
    static const QRegularExpression fillerHeader(QStringLiteral("^(?:here\\s+is|suggested|commit\\s+message\\s*:?$)"),
                                                 QRegularExpression::CaseInsensitiveOption);
    QString chosen;
    const QStringList lines = s.split(QLatin1Char('\n'));
    for (const QString &rawLine : lines) {
        const QString ln = rawLine.trimmed();
        if (ln.isEmpty() || fillerHeader.match(ln).hasMatch()) {
            continue;
        }
        chosen = ln;
        break;
    }
    if (chosen.isEmpty()) {
        return {};
    }

    static const QRegularExpression prefixRx(QStringLiteral("^(?:commit\\s+message|subject|message)\\s*:\\s*"),
                                             QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression bulletRx(QStringLiteral("^[-*•]\\s+"));
    chosen.remove(prefixRx);
    chosen.remove(bulletRx);

    if (chosen.size() >= 2 && chosen.front() == chosen.back()
        && (chosen.front() == QLatin1Char('"') || chosen.front() == QLatin1Char('\'') || chosen.front() == QLatin1Char('`'))) {
        chosen = chosen.mid(1, chosen.size() - 2).trimmed();
    }

    static const QRegularExpression multiWs(QStringLiteral("\\s+"));
    chosen.replace(multiWs, QStringLiteral(" "));
    return chosen.trimmed();
}

QString AiCommitGenerator::buildSystemPrompt()
{
    return QStringLiteral(
        "You are an expert software engineer generating concise Git commit messages (like VS Code Copilot).\n"
        "Analyze the provided file changes and diff, and output ONLY a single-line commit subject.\n"
        "Strict rules:\n"
        "1. Output ONLY the commit message text — no markdown fences, no quotes, no prefixes like 'Commit message:', "
        "no bullet lists, and no explanations.\n"
        "2. Keep it concise, specific, and accurate (ideally <= 72 characters).\n"
        "3. Use imperative mood describing WHAT changed and WHY.\n"
        "4. If recent commit messages follow a clear convention (such as Conventional Commits or a specific language), "
        "match that style; otherwise write clear, concise English.\n"
        "5. Focus on meaningful functional changes and ignore lockfiles or boilerplate noise unless that is the only change.");
}

QString AiCommitGenerator::buildUserPrompt(const GitCommitContext &ctx)
{
    QStringList parts;
    QString header = QStringLiteral("Scope: %1")
                         .arg(ctx.stagedOnly ? QStringLiteral("Staged changes")
                                             : QStringLiteral("Working tree changes (not yet staged)"));
    if (!ctx.branch.isEmpty()) {
        header += QStringLiteral(" | Branch: %1").arg(ctx.branch);
    }
    parts.append(header);

    if (!ctx.recentCommits.isEmpty()) {
        QStringList rec;
        for (int i = 0; i < ctx.recentCommits.size() && i < 5; ++i) {
            rec.append(QStringLiteral("- %1").arg(ctx.recentCommits.at(i)));
        }
        parts.append(QStringLiteral("Recent commit subjects (for style reference):\n") + rec.join(QLatin1Char('\n')));
    }
    if (!ctx.statusSummary.isEmpty()) {
        parts.append(QStringLiteral("Changed files:\n") + ctx.statusSummary.left(3000));
    }
    if (!ctx.diffStat.isEmpty()) {
        parts.append(QStringLiteral("Diff summary:\n") + ctx.diffStat.left(2000));
    }
    if (!ctx.diffText.isEmpty()) {
        parts.append(QStringLiteral("Diff:\n```diff\n%1\n```").arg(ctx.diffText.left(12000)));
    }
    return parts.join(QStringLiteral("\n\n")) + QStringLiteral("\n\nWrite the single-line commit message:");
}

void AiCommitGenerator::setBusy(bool busy)
{
    if (m_busy == busy) {
        return;
    }
    m_busy = busy;
    Q_EMIT busyChanged(m_busy);
}

void AiCommitGenerator::cancel()
{
    m_timeout.stop();
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    setBusy(false);
}

void AiCommitGenerator::generate(const GitCommitContext &context)
{
    cancel();
    if (!context.hasChanges) {
        Q_EMIT failed(QStringLiteral("No staged or modified files to summarize."));
        return;
    }
    m_ctx = context;
    m_cfg = loadCopilotConfig();
    setBusy(true);
    sendToCopilotCommitEndpoint();
}

void AiCommitGenerator::sendToCopilotCommitEndpoint()
{
    const QUrl url(QStringLiteral("http://%1:%2/commit-message").arg(m_cfg.backendHost).arg(m_cfg.backendPort));
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));

    QJsonObject payload;
    payload.insert(QStringLiteral("branch"), m_ctx.branch);
    payload.insert(QStringLiteral("staged_only"), m_ctx.stagedOnly);
    payload.insert(QStringLiteral("status_summary"), m_ctx.statusSummary);
    payload.insert(QStringLiteral("diff_stat"), m_ctx.diffStat);
    payload.insert(QStringLiteral("diff"), m_ctx.diffText);
    QJsonArray recArr;
    for (const QString &c : m_ctx.recentCommits) {
        recArr.append(c);
    }
    payload.insert(QStringLiteral("recent_commits"), recArr);

    m_timeout.start();
    QNetworkReply *reply = m_nam.post(req, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    m_reply = reply;

    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        if (m_reply != reply) {
            reply->deleteLater();
            return;
        }
        m_timeout.stop();
        const QNetworkReply::NetworkError netErr = reply->error();
        const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray body = reply->readAll();
        const QString errStr = reply->errorString();
        m_reply = nullptr;
        reply->deleteLater();

        if (netErr == QNetworkReply::OperationCanceledError) {
            return;
        }

        // Backend is running an older server.py without /commit-message: seamlessly use /chat
        if (httpStatus == 404) {
            sendToCopilotChatFallback();
            return;
        }

        // Kate Copilot backend not running: try direct provider endpoint from config.json
        if (netErr == QNetworkReply::ConnectionRefusedError || netErr == QNetworkReply::HostNotFoundError) {
            sendDirectProviderFallback();
            return;
        }

        if (netErr != QNetworkReply::NoError || httpStatus >= 400) {
            finishError(extractApiError(body, QStringLiteral("Kate Copilot error: %1").arg(errStr)));
            return;
        }

        const QJsonObject obj = QJsonDocument::fromJson(body).object();
        finishSuccess(obj.value(QStringLiteral("message")).toString(),
                      obj.value(QStringLiteral("provider")).toString(m_cfg.chatProvider),
                      obj.value(QStringLiteral("model")).toString(m_cfg.chatModel));
    });
}

void AiCommitGenerator::sendToCopilotChatFallback()
{
    const QUrl url(QStringLiteral("http://%1:%2/chat").arg(m_cfg.backendHost).arg(m_cfg.backendPort));
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));

    QJsonObject msg;
    msg.insert(QStringLiteral("role"), QStringLiteral("user"));
    msg.insert(QStringLiteral("content"), buildUserPrompt(m_ctx));

    QJsonObject ctxObj;
    ctxObj.insert(QStringLiteral("inline_edit_mode"), true);

    QJsonObject payload;
    payload.insert(QStringLiteral("messages"), QJsonArray{msg});
    payload.insert(QStringLiteral("system_prompt"), buildSystemPrompt());
    payload.insert(QStringLiteral("temperature"), 0.2);
    payload.insert(QStringLiteral("stream"), false);
    payload.insert(QStringLiteral("context"), ctxObj);

    m_timeout.start();
    QNetworkReply *reply = m_nam.post(req, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    m_reply = reply;

    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        if (m_reply != reply) {
            reply->deleteLater();
            return;
        }
        m_timeout.stop();
        const QNetworkReply::NetworkError netErr = reply->error();
        const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray body = reply->readAll();
        const QString errStr = reply->errorString();
        m_reply = nullptr;
        reply->deleteLater();

        if (netErr == QNetworkReply::OperationCanceledError) {
            return;
        }
        if (netErr != QNetworkReply::NoError || httpStatus >= 400) {
            finishError(extractApiError(body, QStringLiteral("Kate Copilot chat error: %1").arg(errStr)));
            return;
        }

        const QJsonObject obj = QJsonDocument::fromJson(body).object();
        finishSuccess(obj.value(QStringLiteral("content")).toString(),
                      obj.value(QStringLiteral("provider")).toString(m_cfg.chatProvider),
                      obj.value(QStringLiteral("model")).toString(m_cfg.chatModel));
    });
}

void AiCommitGenerator::sendDirectProviderFallback()
{
    const bool isOpenAi = (m_cfg.chatProvider == QLatin1String("openai"));
    const bool isOllama = (m_cfg.chatProvider == QLatin1String("ollama"));
    if ((!isOpenAi && !isOllama) || m_cfg.providerBaseUrl.isEmpty()) {
        finishError(QStringLiteral("Kate Copilot backend is not running. Enable/start Kate Copilot to generate AI commit messages."));
        return;
    }

    QString endpointUrl;
    QJsonObject payload;
    QJsonArray msgs;
    {
        QJsonObject sys;
        sys.insert(QStringLiteral("role"), QStringLiteral("system"));
        sys.insert(QStringLiteral("content"), buildSystemPrompt());
        msgs.append(sys);
        QJsonObject usr;
        usr.insert(QStringLiteral("role"), QStringLiteral("user"));
        usr.insert(QStringLiteral("content"), buildUserPrompt(m_ctx));
        msgs.append(usr);
    }

    const bool ollamaUsesOpenAiCompat = isOllama && m_cfg.providerBaseUrl.endsWith(QLatin1String("/v1"));
    if (isOpenAi || ollamaUsesOpenAiCompat) {
        endpointUrl = m_cfg.providerBaseUrl + QStringLiteral("/chat/completions");
        payload.insert(QStringLiteral("model"), m_cfg.chatModel);
        payload.insert(QStringLiteral("messages"), msgs);
        payload.insert(QStringLiteral("temperature"), 0.2);
        payload.insert(QStringLiteral("stream"), false);
    } else {
        endpointUrl = m_cfg.providerBaseUrl + QStringLiteral("/api/chat");
        payload.insert(QStringLiteral("model"), m_cfg.chatModel);
        payload.insert(QStringLiteral("messages"), msgs);
        payload.insert(QStringLiteral("stream"), false);
        QJsonObject opts;
        opts.insert(QStringLiteral("temperature"), 0.2);
        payload.insert(QStringLiteral("options"), opts);
    }

    QNetworkRequest req{QUrl(endpointUrl)};
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    if (!m_cfg.providerApiKey.isEmpty()) {
        req.setRawHeader("Authorization", QByteArray("Bearer ") + m_cfg.providerApiKey.toUtf8());
    }

    m_timeout.start();
    QNetworkReply *reply = m_nam.post(req, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    m_reply = reply;

    connect(reply, &QNetworkReply::finished, this, [this, reply, isOpenAi, ollamaUsesOpenAiCompat]() {
        if (m_reply != reply) {
            reply->deleteLater();
            return;
        }
        m_timeout.stop();
        const QNetworkReply::NetworkError netErr = reply->error();
        const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray body = reply->readAll();
        const QString errStr = reply->errorString();
        m_reply = nullptr;
        reply->deleteLater();

        if (netErr == QNetworkReply::OperationCanceledError) {
            return;
        }
        if (netErr != QNetworkReply::NoError || httpStatus >= 400) {
            finishError(extractApiError(body, QStringLiteral("AI provider unavailable (%1): %2").arg(m_cfg.chatProvider, errStr)));
            return;
        }

        const QJsonObject obj = QJsonDocument::fromJson(body).object();
        QString rawText;
        if (isOpenAi || ollamaUsesOpenAiCompat) {
            const QJsonArray choices = obj.value(QStringLiteral("choices")).toArray();
            if (!choices.isEmpty()) {
                rawText = choices.first().toObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("content")).toString();
            }
        } else {
            rawText = obj.value(QStringLiteral("message")).toObject().value(QStringLiteral("content")).toString();
        }
        finishSuccess(rawText, m_cfg.chatProvider, m_cfg.chatModel);
    });
}

void AiCommitGenerator::finishSuccess(const QString &rawMsg, const QString &provider, const QString &model)
{
    setBusy(false);
    const QString cleaned = cleanCommitMessage(rawMsg);
    if (cleaned.isEmpty()) {
        Q_EMIT failed(QStringLiteral("Model returned an empty commit message."));
        return;
    }
    Q_EMIT generated(cleaned, provider, model, m_ctx.stagedOnly);
}

void AiCommitGenerator::finishError(const QString &err)
{
    setBusy(false);
    Q_EMIT failed(err);
}
