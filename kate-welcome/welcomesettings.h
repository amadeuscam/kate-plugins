#pragma once

#include <QString>

struct WelcomeSettings {
    bool replaceDefaultWelcome = true;
    bool trackCodingTime = true;
    int idleTimeoutMinutes = 2; // Auto-pause coding timer after N minutes idle (1..15)
    int topProjectsCount = 5;   // Number of top folders displayed (3..10)
    bool showEnvStatus = true;  // Show local Kate Copilot & Containers live status pills
    bool showQuickNotes = true; // Show persistent local Scratchpad notes card
    bool showNewsFeed = true;   // Show optional read-only AI & Programming RSS news card
    bool hideTerminalOnStartup = true; // Keep embedded Terminal collapsed on Kate startup

    static QString configFilePath();
    static WelcomeSettings load();
    void save() const;

    bool operator==(const WelcomeSettings &other) const
    {
        return replaceDefaultWelcome == other.replaceDefaultWelcome
            && trackCodingTime == other.trackCodingTime
            && idleTimeoutMinutes == other.idleTimeoutMinutes
            && topProjectsCount == other.topProjectsCount
            && showEnvStatus == other.showEnvStatus
            && showQuickNotes == other.showQuickNotes
            && showNewsFeed == other.showNewsFeed
            && hideTerminalOnStartup == other.hideTerminalOnStartup;
    }
    bool operator!=(const WelcomeSettings &other) const { return !(*this == other); }
};
