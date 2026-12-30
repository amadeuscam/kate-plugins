#include "newsfeedfetcher.h"

#include "welcomestorage.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUrl>
#include <QXmlStreamReader>
#include <algorithm>

namespace {

constexpr qint64 kCacheTtlSecs = 20 * 60; // 20 minutes

struct FeedSource {
    const char *name;
    const char *category;
    const char *url;
    int maxItems;
};

constexpr FeedSource kSources[] = {
    {"HF", "AI", "https://huggingface.co/blog/feed.xml", 6},
    {"SimonW", "AI", "https://simonwillison.net/atom/everything/", 6},
    {"HN", "Dev", "https://hnrss.org/frontpage?count=12", 10},
    {"Lobsters", "Dev", "https://lobste.rs/rss", 8},
};

qint64 parseFeedDate(const QString &raw)
{
    const QString s = raw.trimmed();
    if (s.isEmpty()) {
        return 0;
    }
    QDateTime dt = QDateTime::fromString(s, Qt::ISODateWithMs);
    if (!dt.isValid()) {
        dt = QDateTime::fromString(s, Qt::ISODate);
    }
    if (!dt.isValid()) {
        dt = QDateTime::fromString(s, Qt::RFC2822Date);
    }
    return dt.isValid() ? dt.toSecsSinceEpoch() : 0;
}

QString sanitizeTitle(QString t)
{
    static const QRegularExpression htmlTagRx(QStringLiteral("<[^>]+>"));
    static const QRegularExpression wsRx(QStringLiteral("\\s+"));
    t.remove(htmlTagRx);
    t.replace(wsRx, QStringLiteral(" "));
    return t.trimmed();
}

bool isSafeHttpUrl(const QString &urlStr)
{
    const QUrl u(urlStr.trimmed());
    const QString scheme = u.scheme().toLower();
    return u.isValid() && (scheme == QLatin1String("https") || scheme == QLatin1String("http")) && !u.host().isEmpty();
}

} // namespace

NewsFeedFetcher::NewsFeedFetcher(QObject *parent)
    : QObject(parent)
{
}

NewsFeedFetcher::~NewsFeedFetcher()
{
    ++m_gen;
}

QString NewsFeedFetcher::cacheFilePath()
{
    return WelcomeStorage::dataDirPath() + QStringLiteral("/kate-welcome-news-cache.json");
}

QString NewsFeedFetcher::classifyCategory(const QString &title, const QString &defaultCategory)
{
    if (defaultCategory == QLatin1String("AI")) {
        return QStringLiteral("AI");
    }
    static const QRegularExpression aiRx(
        QStringLiteral("\\b(ai|llm|llms|gpt|gpt-\\d|claude|gemini|openai|anthropic|deepseek|qwen|llama|mistral|ollama|"
                       "hugging\\s*face|langchain|langgraph|rag|agent|agentic|mcp|neural|transformer|diffusion|"
                       "machine\\s+learning|deep\\s+learning|copilot|vllm|llama\\.cpp|gguf|fine-?tun|benchmark|inference)\\b"),
        QRegularExpression::CaseInsensitiveOption);
    if (aiRx.match(title).hasMatch()) {
        return QStringLiteral("AI");
    }
    return QStringLiteral("Dev");
}

QList<NewsItem> NewsFeedFetcher::parseFeedXml(const QByteArray &xmlData,
                                              const QString &sourceName,
                                              const QString &defaultCategory,
                                              int maxItems)
{
    QList<NewsItem> out;
    if (xmlData.isEmpty()) {
        return out;
    }

    QXmlStreamReader xml(xmlData);
    bool inItem = false;
    bool inEntry = false;
    NewsItem cur;

    auto flushCurrent = [&]() {
        cur.title = sanitizeTitle(cur.title);
        if (!cur.title.isEmpty() && isSafeHttpUrl(cur.url)) {
            cur.source = sourceName;
            cur.category = classifyCategory(cur.title, defaultCategory);
            out.append(cur);
        }
        cur = NewsItem{};
    };

    while (!xml.atEnd()) {
        const auto tok = xml.readNext();
        if (tok == QXmlStreamReader::StartElement) {
            const QString tag = xml.name().toString().toLower();
            if (!inItem && !inEntry) {
                if (tag == QLatin1String("item")) {
                    inItem = true;
                    cur = NewsItem{};
                } else if (tag == QLatin1String("entry")) {
                    inEntry = true;
                    cur = NewsItem{};
                }
            } else if (inItem) {
                if (tag == QLatin1String("title")) {
                    cur.title = xml.readElementText(QXmlStreamReader::IncludeChildElements);
                } else if (tag == QLatin1String("link")) {
                    const QString href = xml.attributes().value(QStringLiteral("href")).toString().trimmed();
                    const QString body = xml.readElementText(QXmlStreamReader::SkipChildElements).trimmed();
                    if (cur.url.isEmpty()) {
                        cur.url = !body.isEmpty() ? body : href;
                    }
                } else if (tag == QLatin1String("pubdate") || tag == QLatin1String("date")) {
                    const qint64 ts = parseFeedDate(xml.readElementText(QXmlStreamReader::SkipChildElements));
                    if (ts > 0) {
                        cur.publishedSecs = ts;
                    }
                }
            } else if (inEntry) {
                if (tag == QLatin1String("title")) {
                    cur.title = xml.readElementText(QXmlStreamReader::IncludeChildElements);
                } else if (tag == QLatin1String("link")) {
                    const QString rel = xml.attributes().value(QStringLiteral("rel")).toString().toLower();
                    const QString href = xml.attributes().value(QStringLiteral("href")).toString().trimmed();
                    if (!href.isEmpty() && (rel.isEmpty() || rel == QLatin1String("alternate"))) {
                        cur.url = href;
                    }
                } else if (tag == QLatin1String("published") || tag == QLatin1String("updated")) {
                    const qint64 ts = parseFeedDate(xml.readElementText(QXmlStreamReader::SkipChildElements));
                    if (ts > 0 && (cur.publishedSecs == 0 || tag == QLatin1String("published"))) {
                        cur.publishedSecs = ts;
                    }
                }
            }
        } else if (tok == QXmlStreamReader::EndElement) {
            const QString tag = xml.name().toString().toLower();
            if (inItem && tag == QLatin1String("item")) {
                inItem = false;
                flushCurrent();
                if (maxItems > 0 && out.size() >= maxItems) {
                    break;
                }
            } else if (inEntry && tag == QLatin1String("entry")) {
                inEntry = false;
                flushCurrent();
                if (maxItems > 0 && out.size() >= maxItems) {
                    break;
                }
            }
        }
    }

    return out;
}

bool NewsFeedFetcher::saveCache(const QList<NewsItem> &items, qint64 fetchedAtSecs, const QString &overridePath)
{
    const QString path = overridePath.isEmpty() ? cacheFilePath() : overridePath;
    QDir().mkpath(QFileInfo(path).absolutePath());

    QJsonObject root;
    root.insert(QStringLiteral("fetched_at"), static_cast<double>(fetchedAtSecs));
    QJsonArray arr;
    for (const NewsItem &it : items) {
        QJsonObject o;
        o.insert(QStringLiteral("title"), it.title);
        o.insert(QStringLiteral("url"), it.url);
        o.insert(QStringLiteral("source"), it.source);
        o.insert(QStringLiteral("category"), it.category);
        o.insert(QStringLiteral("published"), static_cast<double>(it.publishedSecs));
        arr.append(o);
    }
    root.insert(QStringLiteral("items"), arr);

    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    f.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    if (!f.commit()) {
        return false;
    }
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return true;
}

QList<NewsItem> NewsFeedFetcher::loadCache(qint64 *fetchedAtOut, const QString &overridePath)
{
    QList<NewsItem> out;
    if (fetchedAtOut) {
        *fetchedAtOut = 0;
    }
    const QString path = overridePath.isEmpty() ? cacheFilePath() : overridePath;
    QFile f(path);
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
        return out;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) {
        return out;
    }
    const QJsonObject root = doc.object();
    if (fetchedAtOut) {
        *fetchedAtOut = static_cast<qint64>(root.value(QStringLiteral("fetched_at")).toDouble(0));
    }
    const QJsonArray arr = root.value(QStringLiteral("items")).toArray();
    for (const QJsonValue &v : arr) {
        const QJsonObject o = v.toObject();
        NewsItem it;
        it.title = o.value(QStringLiteral("title")).toString();
        it.url = o.value(QStringLiteral("url")).toString();
        it.source = o.value(QStringLiteral("source")).toString();
        it.category = o.value(QStringLiteral("category")).toString();
        it.publishedSecs = static_cast<qint64>(o.value(QStringLiteral("published")).toDouble(0));
        if (!it.title.isEmpty() && isSafeHttpUrl(it.url)) {
            out.append(it);
        }
    }
    return out;
}

void NewsFeedFetcher::loadCachedOrFetch(bool forceRefresh)
{
    qint64 fetchedAt = 0;
    const QList<NewsItem> cached = loadCache(&fetchedAt);
    if (!cached.isEmpty()) {
        Q_EMIT newsReady(cached, true);
    }

    const qint64 now = QDateTime::currentSecsSinceEpoch();
    if (!forceRefresh && !cached.isEmpty() && fetchedAt > 0 && (now - fetchedAt) < kCacheTtlSecs) {
        return;
    }

    if (m_pending > 0 && !forceRefresh) {
        return;
    }
    startFetchAll();
}

void NewsFeedFetcher::startFetchAll()
{
    const quint64 gen = ++m_gen;
    m_accumulated.clear();
    m_succeeded = 0;
    m_pending = static_cast<int>(std::size(kSources));
    Q_EMIT fetchStateChanged(true);

    for (const FeedSource &src : kSources) {
        QNetworkRequest req{QUrl(QString::fromLatin1(src.url))};
        req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("KateWelcomeDashboard/1.0 (Read-only RSS)"));
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        req.setTransferTimeout(7000);

        const QString srcName = QString::fromLatin1(src.name);
        const QString srcCat = QString::fromLatin1(src.category);
        const int maxItems = src.maxItems;

        QNetworkReply *reply = m_nam.get(req);
        connect(reply, &QNetworkReply::finished, this, [this, reply, gen, srcName, srcCat, maxItems]() {
            const bool ok = (reply->error() == QNetworkReply::NoError);
            const QByteArray raw = ok ? reply->readAll() : QByteArray();
            reply->deleteLater();
            if (gen != m_gen) {
                return;
            }
            const QList<NewsItem> parsed = ok ? parseFeedXml(raw, srcName, srcCat, maxItems) : QList<NewsItem>{};
            onSingleFeedFinished(parsed, ok && !parsed.isEmpty());
        });
    }
}

void NewsFeedFetcher::onSingleFeedFinished(const QList<NewsItem> &parsed, bool ok)
{
    if (ok) {
        ++m_succeeded;
        m_accumulated.append(parsed);
    }
    m_pending = std::max(0, m_pending - 1);
    if (m_pending > 0) {
        return;
    }

    Q_EMIT fetchStateChanged(false);

    if (m_accumulated.isEmpty()) {
        Q_EMIT fetchError(QStringLiteral("Could not load news feeds (offline or unreachable)."));
        return;
    }

    // Deduplicate by URL & normalized title, sort newest first
    QSet<QString> seenUrls;
    QSet<QString> seenTitles;
    QList<NewsItem> unique;
    unique.reserve(m_accumulated.size());
    for (const NewsItem &it : m_accumulated) {
        const QString uKey = it.url.toLower();
        const QString tKey = it.title.toLower();
        if (seenUrls.contains(uKey) || seenTitles.contains(tKey)) {
            continue;
        }
        seenUrls.insert(uKey);
        seenTitles.insert(tKey);
        unique.append(it);
    }

    std::sort(unique.begin(), unique.end(), [](const NewsItem &a, const NewsItem &b) {
        return a.publishedSecs > b.publishedSecs;
    });

    if (unique.size() > 24) {
        unique = unique.mid(0, 24);
    }

    saveCache(unique, QDateTime::currentSecsSinceEpoch());
    Q_EMIT newsReady(unique, false);
}
