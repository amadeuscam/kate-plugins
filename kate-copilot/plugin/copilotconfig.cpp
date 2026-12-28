#include "copilotconfig.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QStandardPaths>

CopilotConfig CopilotConfig::defaults()
{
    CopilotConfig cfg;
    cfg.providers.insert(QStringLiteral("ollama"),
                         {QStringLiteral("http://127.0.0.1:11434"),
                          QString(),
                          QStringLiteral("qwen2.5-coder:1.5b"),
                          QStringLiteral("qwen2.5-coder:7b")});
    cfg.providers.insert(QStringLiteral("openai"),
                         {QStringLiteral("https://api.openai.com/v1"),
                          QString(),
                          QStringLiteral("gpt-4o-mini"),
                          QStringLiteral("gpt-4o")});
    cfg.providers.insert(QStringLiteral("gemini"),
                         {QStringLiteral("https://generativelanguage.googleapis.com/v1beta"),
                          QString(),
                          QStringLiteral("gemini-2.5-flash"),
                          QStringLiteral("gemini-2.5-pro")});
    cfg.providers.insert(QStringLiteral("anthropic"),
                         {QStringLiteral("https://api.anthropic.com/v1"),
                          QString(),
                          QStringLiteral("claude-haiku-4-5"),
                          QStringLiteral("claude-sonnet-4-5")});
    cfg.providers.insert(QStringLiteral("github-copilot"),
                         {QString(),
                          QString(),
                          QStringLiteral("copilot-lsp"),
                          QStringLiteral("auto")});
    return cfg;
}

QString CopilotConfig::configFilePath()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    return base + QStringLiteral("/kate-copilot/config.json");
}

CopilotConfig CopilotConfig::fromJson(const QJsonObject &obj)
{
    CopilotConfig cfg = defaults();

    const QJsonObject srv = obj.value(QStringLiteral("server")).toObject();
    if (!srv.isEmpty()) {
        cfg.serverHost = srv.value(QStringLiteral("host")).toString(cfg.serverHost);
        cfg.serverPort = srv.value(QStringLiteral("port")).toInt(cfg.serverPort);
        cfg.autoStart = srv.value(QStringLiteral("auto_start")).toBool(cfg.autoStart);
    }

    const QJsonObject comp = obj.value(QStringLiteral("completion")).toObject();
    if (!comp.isEmpty()) {
        cfg.completionEnabled = comp.value(QStringLiteral("enabled")).toBool(cfg.completionEnabled);
        cfg.completionProvider = comp.value(QStringLiteral("provider")).toString(cfg.completionProvider);
        cfg.completionModel = comp.value(QStringLiteral("model")).toString(cfg.completionModel);
        cfg.debounceMs = comp.value(QStringLiteral("debounce_ms")).toInt(cfg.debounceMs);
        cfg.completionMaxTokens = comp.value(QStringLiteral("max_tokens")).toInt(cfg.completionMaxTokens);
        cfg.completionTemperature = comp.value(QStringLiteral("temperature")).toDouble(cfg.completionTemperature);
    }

    const QJsonObject chat = obj.value(QStringLiteral("chat")).toObject();
    if (!chat.isEmpty()) {
        cfg.chatProvider = chat.value(QStringLiteral("provider")).toString(cfg.chatProvider);
        cfg.chatModel = chat.value(QStringLiteral("model")).toString(cfg.chatModel);
        cfg.chatMaxTokens = chat.value(QStringLiteral("max_tokens")).toInt(cfg.chatMaxTokens);
        cfg.chatTemperature = chat.value(QStringLiteral("temperature")).toDouble(cfg.chatTemperature);
        cfg.chatReasoningEffort = chat.value(QStringLiteral("reasoning_effort")).toString(cfg.chatReasoningEffort);
        cfg.systemPrompt = chat.value(QStringLiteral("system_prompt")).toString(cfg.systemPrompt);
    }

    const QJsonObject ui = obj.value(QStringLiteral("ui")).toObject();
    if (!ui.isEmpty()) {
        cfg.modernSidebarIcons = ui.value(QStringLiteral("modern_sidebar_icons")).toBool(cfg.modernSidebarIcons);
    }

    const QJsonObject provs = obj.value(QStringLiteral("providers")).toObject();
    for (auto it = provs.begin(); it != provs.end(); ++it) {
        const QJsonObject p = it.value().toObject();
        ProviderSettings ps = cfg.providers.value(it.key());
        ps.baseUrl = p.value(QStringLiteral("base_url")).toString(ps.baseUrl);
        ps.apiKey = p.value(QStringLiteral("api_key")).toString(ps.apiKey);
        ps.defaultCompletionModel = p.value(QStringLiteral("default_completion_model")).toString(ps.defaultCompletionModel);
        ps.defaultChatModel = p.value(QStringLiteral("default_chat_model")).toString(ps.defaultChatModel);
        cfg.providers.insert(it.key(), ps);
    }

    return cfg;
}

QJsonObject CopilotConfig::toJson() const
{
    QJsonObject srv;
    srv.insert(QStringLiteral("host"), serverHost);
    srv.insert(QStringLiteral("port"), serverPort);
    srv.insert(QStringLiteral("auto_start"), autoStart);

    QJsonObject comp;
    comp.insert(QStringLiteral("enabled"), completionEnabled);
    comp.insert(QStringLiteral("provider"), completionProvider);
    comp.insert(QStringLiteral("model"), completionModel);
    comp.insert(QStringLiteral("debounce_ms"), debounceMs);
    comp.insert(QStringLiteral("max_tokens"), completionMaxTokens);
    comp.insert(QStringLiteral("temperature"), completionTemperature);

    QJsonObject chat;
    chat.insert(QStringLiteral("provider"), chatProvider);
    chat.insert(QStringLiteral("model"), chatModel);
    chat.insert(QStringLiteral("max_tokens"), chatMaxTokens);
    chat.insert(QStringLiteral("temperature"), chatTemperature);
    chat.insert(QStringLiteral("reasoning_effort"), chatReasoningEffort);
    chat.insert(QStringLiteral("system_prompt"), systemPrompt);

    QJsonObject provs;
    for (auto it = providers.cbegin(); it != providers.cend(); ++it) {
        QJsonObject p;
        p.insert(QStringLiteral("base_url"), it.value().baseUrl);
        p.insert(QStringLiteral("api_key"), it.value().apiKey);
        p.insert(QStringLiteral("default_completion_model"), it.value().defaultCompletionModel);
        p.insert(QStringLiteral("default_chat_model"), it.value().defaultChatModel);
        provs.insert(it.key(), p);
    }

    QJsonObject ui;
    ui.insert(QStringLiteral("modern_sidebar_icons"), modernSidebarIcons);

    QJsonObject root;
    root.insert(QStringLiteral("server"), srv);
    root.insert(QStringLiteral("completion"), comp);
    root.insert(QStringLiteral("chat"), chat);
    root.insert(QStringLiteral("ui"), ui);
    root.insert(QStringLiteral("providers"), provs);
    return root;
}

CopilotConfig CopilotConfig::load()
{
    QFile file(configFilePath());
    if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
        return defaults();
    }
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject()) {
        return defaults();
    }
    return fromJson(doc.object());
}

bool CopilotConfig::save() const
{
    const QString path = configFilePath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    const QJsonDocument doc(toJson());
    const qint64 written = file.write(doc.toJson(QJsonDocument::Indented));
    file.close();
    return written > 0;
}

QString CopilotConfig::baseUrl() const
{
    return QStringLiteral("http://%1:%2").arg(serverHost).arg(serverPort);
}
