#pragma once

#include "welcomestorage.h"

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

class CodingTracker : public QObject {
    Q_OBJECT
public:
    explicit CodingTracker(QObject *parent = nullptr);
    ~CodingTracker() override;

    void setEnabled(bool enabled);
    void setIdleTimeoutMinutes(int minutes);
    void setWindowActive(bool active);
    void setActiveDocument(const QString &modeName, const QString &filePath);
    void recordActivity(); // Call on keypress, cursor move, text edit, document save, view switch

    int sessionSeconds() const { return m_sessionSeconds; }
    int todaySeconds() const;
    int last7DaysSeconds() const;

    WelcomeStatsData &stats() { return m_stats; }
    const WelcomeStatsData &stats() const { return m_stats; }
    void reloadFromDisk();
    void flush();
    void resetCodingTime();

Q_SIGNALS:
    void statsUpdated();

private:
    void onTick();

    WelcomeStatsData m_stats;
    QTimer m_tickTimer;
    QElapsedTimer m_idleClock;
    QString m_activeLanguage = QStringLiteral("Text");
    bool m_enabled = true;
    bool m_windowActive = true;
    bool m_hasActivity = false;
    bool m_dirty = false;
    int m_idleTimeoutMs = 120000;
    int m_sessionSeconds = 0;
    int m_ticksSinceFlush = 0;
};
