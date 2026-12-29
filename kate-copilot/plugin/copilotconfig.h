#pragma once

#include <QJsonObject>
#include <QMap>
#include <QString>

struct ProviderSettings {
    QString baseUrl;
    QString apiKey;
    QString defaultCompletionModel;
    QString defaultChatModel;
};

struct CopilotConfig {
    // Server
    QString serverHost = QStringLiteral("127.0.0.1");
    int serverPort = 17432;
    bool autoStart = true;

    // Completion (Ghost Text)
    bool completionEnabled = true;
    QString completionProvider = QStringLiteral("ollama");
    QString completionModel = QStringLiteral("qwen2.5-coder:1.5b");
    int debounceMs = 450;
    int completionMaxTokens = 128;
    double completionTemperature = 0.1;

    // Chat
    QString chatProvider = QStringLiteral("ollama");
    QString chatModel = QStringLiteral("qwen2.5-coder:7b");
    int chatMaxTokens = 0; // 0 = auto (query / defer to API model limit)
    double chatTemperature = 0.3;
    QString chatReasoningEffort; // "" = auto, "none", "low", "medium", "high"
    QString systemPrompt = QStringLiteral(
        "You are Kate Copilot, an expert programming assistant integrated into the Kate editor. "
        "Respond clearly and concisely. When suggesting code, use Markdown code blocks with the language specified.");

    // UI polish
    bool modernSidebarIcons = true;

    // Providers
    QMap<QString, ProviderSettings> providers;

    static CopilotConfig defaults();
    static QString configFilePath();
    static CopilotConfig load();
    bool save() const;

    QJsonObject toJson() const;
    static CopilotConfig fromJson(const QJsonObject &obj);
    QString baseUrl() const;
};
