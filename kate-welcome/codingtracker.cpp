#include "codingtracker.h"

#include <QDate>

CodingTracker::CodingTracker(QObject *parent)
    : QObject(parent)
{
    m_stats = WelcomeStorage::loadStats();
    WelcomeStorage::bootstrapProjectsFromLocalConfig(m_stats);
    WelcomeStorage::saveStats(m_stats);

    m_idleClock.start();
    m_tickTimer.setInterval(1000);
    connect(&m_tickTimer, &QTimer::timeout, this, &CodingTracker::onTick);
    m_tickTimer.start();
}

CodingTracker::~CodingTracker()
{
    flush();
}

void CodingTracker::setEnabled(bool enabled)
{
    m_enabled = enabled;
}

void CodingTracker::setIdleTimeoutMinutes(int minutes)
{
    m_idleTimeoutMs = qBound(1, minutes, 15) * 60 * 1000;
}

void CodingTracker::setWindowActive(bool active)
{
    m_windowActive = active;
    if (!active && m_dirty) {
        flush();
    }
}

void CodingTracker::setActiveDocument(const QString &modeName, const QString &filePath)
{
    m_activeLanguage = WelcomeStorage::normalizeLanguage(modeName, filePath);
    if (!filePath.isEmpty()) {
        WelcomeStorage::recordRecentFile(m_stats, filePath);
        m_dirty = true;
    }
    recordActivity();
}

void CodingTracker::recordActivity()
{
    m_hasActivity = true;
    m_idleClock.restart();
}

int CodingTracker::todaySeconds() const
{
    return m_stats.dailySeconds.value(QDate::currentDate().toString(Qt::ISODate), 0);
}

int CodingTracker::last7DaysSeconds() const
{
    int sum = 0;
    const auto days = WelcomeStorage::lastNDaysActivity(m_stats, 7);
    for (const DailyActivity &d : days) {
        sum += d.seconds;
    }
    return sum;
}

void CodingTracker::reloadFromDisk()
{
    if (m_dirty) {
        flush();
    }
    m_stats = WelcomeStorage::loadStats();
    WelcomeStorage::bootstrapProjectsFromLocalConfig(m_stats);
    Q_EMIT statsUpdated();
}

void CodingTracker::flush()
{
    if (!m_dirty) {
        return;
    }
    WelcomeStorage::saveStats(m_stats);
    m_dirty = false;
    m_ticksSinceFlush = 0;
}

void CodingTracker::resetCodingTime()
{
    m_stats.dailySeconds.clear();
    m_stats.languageSeconds.clear();
    m_stats.totalTrackedSeconds = 0;
    m_sessionSeconds = 0;
    m_dirty = true;
    flush();
    Q_EMIT statsUpdated();
}

void CodingTracker::onTick()
{
    if (!m_enabled || !m_windowActive || !m_hasActivity) {
        return;
    }
    if (m_idleClock.elapsed() > m_idleTimeoutMs) {
        return;
    }

    m_sessionSeconds += 1;
    WelcomeStorage::addActiveSeconds(m_stats, 1, m_activeLanguage);
    m_dirty = true;
    ++m_ticksSinceFlush;

    if (m_ticksSinceFlush >= 30) {
        flush();
    }
    if (m_sessionSeconds % 15 == 0 || m_sessionSeconds <= 5) {
        Q_EMIT statsUpdated();
    }
}
