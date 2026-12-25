#pragma once

#include "model.h"

#include <QHash>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QObject>
#include <QPointer>
#include <QString>

#include <functional>

enum class Backend { Auto, Podman, Docker };

QString backendId(Backend b);
Backend backendFromId(const QString &id);
QString backendCli(Backend b); // "podman" / "docker" (Auto -> podman)

struct EngineEndpoint {
    Backend backend = Backend::Podman; // resolved backend, never Auto
    QString socketPath;
    bool available = false; // socket file exists
};

// Finds the engine socket. `env` is injectable for tests.
EngineEndpoint resolveEndpoint(Backend preferred, const QString &customSocket, const QHash<QString, QString> &env);
EngineEndpoint resolveEndpoint(Backend preferred, const QString &customSocket);

// Incremental HTTP/1.1 response parser (Content-Length, chunked and read-until-close bodies).
class HttpResponseParser
{
public:
    using Headers = QHash<QByteArray, QByteArray>; // lower-cased names

    std::function<void(int status, const Headers &headers)> onHeaders;
    std::function<void(const QByteArray &data)> onBody;
    std::function<void()> onComplete;

    void feed(const QByteArray &data);
    void connectionClosed();

    bool isComplete() const { return m_state == State::Done; }
    bool hasError() const { return m_state == State::Error; }
    QString errorString() const { return m_error; }
    int status() const { return m_status; }

private:
    enum class State { Head, FixedBody, ChunkSize, ChunkData, ChunkDataEnd, Trailers, UntilClose, Done, Error };
    void fail(const QString &msg);
    void complete();
    bool parseHead(const QByteArray &head);

    State m_state = State::Head;
    QByteArray m_buffer;
    QString m_error;
    int m_status = 0;
    qint64 m_remaining = 0;
};

// One HTTP request over the engine's unix socket. Self-deleting after `finished`.
class ApiRequest : public QObject
{
    Q_OBJECT

public:
    ApiRequest(const QString &socketPath, const QByteArray &method, const QString &path, const QByteArray &body, QObject *parent = nullptr);

    void start();
    void abort(); // silent: no `finished` is emitted

Q_SIGNALS:
    void headersReceived(int status);
    void dataReceived(const QByteArray &chunk);
    // `error` is empty when the transport worked (check `status` for HTTP-level errors).
    void finished(int status, const QString &error);

private:
    void sendRequest();
    void finishOnce(const QString &error);

    QString m_socketPath;
    QByteArray m_method;
    QString m_path;
    QByteArray m_body;
    QLocalSocket *m_socket = nullptr;
    HttpResponseParser m_parser;
    bool m_finished = false;
    int m_status = 0;
};

class ContainerEngine : public QObject
{
    Q_OBJECT

public:
    struct Reply {
        int status = 0;
        QByteArray body;
        QString error; // transport error
        bool ok() const { return error.isEmpty() && ((status >= 200 && status < 300) || status == 304); }
        QJsonDocument json() const { return QJsonDocument::fromJson(body); }
        QString message() const; // human-readable failure reason
    };
    using Callback = std::function<void(const Reply &)>;

    explicit ContainerEngine(QObject *parent = nullptr);

    void setEndpoint(const EngineEndpoint &endpoint) { m_endpoint = endpoint; }
    const EngineEndpoint &endpoint() const { return m_endpoint; }
    bool isPodman() const { return m_endpoint.backend == Backend::Podman; }

    static QString compat(const QString &path); // "/v1.41" + path
    static QString libpod(const QString &path); // "/v5.0.0/libpod" + path
    static QString enc(const QString &s);       // percent-encode a path component

    // Buffered request; `callback` runs on `context` (or this engine) when the whole response arrived.
    ApiRequest *request(const QByteArray &method, const QString &path, const QByteArray &body, Callback callback, QObject *context = nullptr);
    // Streaming request: connect to ApiRequest::dataReceived / finished.
    ApiRequest *stream(const QByteArray &method, const QString &path, const QByteArray &body = QByteArray());

    void get(const QString &path, Callback cb, QObject *ctx = nullptr) { request("GET", path, QByteArray(), std::move(cb), ctx); }
    void post(const QString &path, Callback cb, QObject *ctx = nullptr) { request("POST", path, QByteArray(), std::move(cb), ctx); }
    void postJson(const QString &path, const QJsonObject &json, Callback cb, QObject *ctx = nullptr)
    {
        request("POST", path, QJsonDocument(json).toJson(QJsonDocument::Compact), std::move(cb), ctx);
    }
    void del(const QString &path, Callback cb, QObject *ctx = nullptr) { request("DELETE", path, QByteArray(), std::move(cb), ctx); }

private:
    EngineEndpoint m_endpoint;
};
