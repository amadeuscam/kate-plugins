#pragma once

#include <QList>
#include <QNetworkAccessManager>
#include <QObject>
#include <QString>

struct NewsItem {
    QString title;
    QString url;
    QString source;   // e.g. "HF", "HN", "Lobsters", "SimonW"
    QString category; // "AI" or "Dev"
    qint64 publishedSecs = 0;
};

class NewsFeedFetcher : public QObject {
    Q_OBJECT
public:
    explicit NewsFeedFetcher(QObject *parent = nullptr);
    ~NewsFeedFetcher() override;

    void loadCachedOrFetch(bool forceRefresh = false);
    bool isFetching() const { return m_pending > 0; }

    // Pure helpers (unit-tested directly)
    static QString cacheFilePath();
    static QList<NewsItem> parseFeedXml(const QByteArray &xmlData,
                                        const QString &sourceName,
                                        const QString &defaultCategory,
                                        int maxItems = 8);
    static QString classifyCategory(const QString &title, const QString &defaultCategory);
    static bool saveCache(const QList<NewsItem> &items, qint64 fetchedAtSecs, const QString &overridePath = {});
    static QList<NewsItem> loadCache(qint64 *fetchedAtOut = nullptr, const QString &overridePath = {});

Q_SIGNALS:
    void newsReady(const QList<NewsItem> &items, bool fromCache);
    void fetchStateChanged(bool fetching);
    void fetchError(const QString &message);

private:
    void startFetchAll();
    void onSingleFeedFinished(const QList<NewsItem> &parsed, bool ok);

    QNetworkAccessManager m_nam;
    QList<NewsItem> m_accumulated;
    quint64 m_gen = 0;
    int m_pending = 0;
    int m_succeeded = 0;
};
