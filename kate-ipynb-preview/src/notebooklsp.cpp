/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "notebooklsp.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPoint>
#include <QStandardPaths>
#include <QUrl>

namespace KateNotebook
{

namespace
{

QString findExecutableInDirs(const QString &name, const QStringList &extraDirs)
{
    for (const QString &dir : extraDirs) {
        if (dir.isEmpty()) {
            continue;
        }
        const QFileInfo fi(QDir(dir).filePath(name));
        if (fi.exists() && fi.isExecutable()) {
            return fi.absoluteFilePath();
        }
    }
    return QStandardPaths::findExecutable(name);
}

} // namespace

NotebookLspClient::NotebookLspClient(QObject *parent)
    : QObject(parent)
{
}

NotebookLspClient::~NotebookLspClient()
{
    shutdown();
}

QString NotebookLspClient::detectServer(const QString &workingDir, QStringList *argsOut)
{
    QStringList extraDirs;
    if (!workingDir.isEmpty()) {
        const QDir d(workingDir);
        extraDirs << d.filePath(QStringLiteral(".venv/bin"))
                  << d.filePath(QStringLiteral("venv/bin"))
                  << d.filePath(QStringLiteral("../.venv/bin"));
    }
    extraDirs << QDir::homePath() + QStringLiteral("/.local/bin");

    struct Candidate {
        const char *bin;
        QStringList args;
    };
    const Candidate candidates[] = {
        {"ty", {QStringLiteral("server")}},
        {"basedpyright-langserver", {QStringLiteral("--stdio")}},
        {"pyright-langserver", {QStringLiteral("--stdio")}},
        {"pylsp", {}},
    };

    for (const auto &c : candidates) {
        const QString found = findExecutableInDirs(QString::fromLatin1(c.bin), extraDirs);
        if (!found.isEmpty()) {
            if (argsOut) {
                *argsOut = c.args;
            }
            return found;
        }
    }
    return {};
}

QString NotebookLspClient::serverName() const
{
    return m_serverPath.isEmpty() ? QString() : QFileInfo(m_serverPath).fileName();
}

void NotebookLspClient::configure(const QString &workingDir, const QString &documentUri, const QString &pythonExecutable)
{
    QStringList args;
    const QString detected = detectServer(workingDir, &args);

    const bool changed = (m_workingDir != workingDir)
        || (m_documentUri != documentUri)
        || (m_pythonExecutable != pythonExecutable)
        || (m_serverPath != detected);

    m_workingDir = workingDir;
    m_documentUri = documentUri;
    m_pythonExecutable = pythonExecutable;
    m_serverPath = detected;
    m_serverArgs = args;

    if (changed && m_process) {
        shutdown();
    }
    startIfNeeded();
}

void NotebookLspClient::startIfNeeded()
{
    if (m_process || m_serverPath.isEmpty() || m_documentUri.isEmpty()) {
        return;
    }

    m_initialized = false;
    m_docOpened = false;
    m_docVersion = 0;
    m_readBuffer.clear();

    m_process = new QProcess(this);
    if (!m_workingDir.isEmpty() && QDir(m_workingDir).exists()) {
        m_process->setWorkingDirectory(m_workingDir);
    }
    m_process->setProcessChannelMode(QProcess::SeparateChannels);

    connect(m_process, &QProcess::readyReadStandardOutput, this, &NotebookLspClient::onReadyReadStdout);
    connect(m_process, &QProcess::finished, this, [this]() {
        m_initialized = false;
        m_docOpened = false;
        Q_EMIT serverStateChanged(false, serverName());
    });

    m_process->start(m_serverPath, m_serverArgs);
    if (!m_process->waitForStarted(2000)) {
        m_process->deleteLater();
        m_process = nullptr;
        return;
    }

    const QString rootUri = m_workingDir.isEmpty()
        ? QString()
        : QUrl::fromLocalFile(m_workingDir).toString();

    QJsonObject capabilities{
        {QStringLiteral("textDocument"), QJsonObject{
            {QStringLiteral("synchronization"), QJsonObject{
                {QStringLiteral("dynamicRegistration"), false},
                {QStringLiteral("didSave"), false},
            }},
            {QStringLiteral("completion"), QJsonObject{
                {QStringLiteral("completionItem"), QJsonObject{
                    {QStringLiteral("snippetSupport"), false},
                }},
            }},
            {QStringLiteral("hover"), QJsonObject{
                {QStringLiteral("contentFormat"), QJsonArray{QStringLiteral("plaintext"), QStringLiteral("markdown")}},
            }},
            {QStringLiteral("publishDiagnostics"), QJsonObject{}},
        }},
    };

    QJsonObject initParams{
        {QStringLiteral("processId"), static_cast<qint64>(QCoreApplication::applicationPid())},
        {QStringLiteral("rootUri"), rootUri.isEmpty() ? QJsonValue::Null : QJsonValue(rootUri)},
        {QStringLiteral("capabilities"), capabilities},
    };
    if (!m_pythonExecutable.isEmpty()) {
        initParams.insert(QStringLiteral("initializationOptions"), QJsonObject{
            {QStringLiteral("python"), QJsonObject{{QStringLiteral("pythonPath"), m_pythonExecutable}}},
        });
    }

    m_initId = m_nextId++;
    sendMessage(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), m_initId},
        {QStringLiteral("method"), QStringLiteral("initialize")},
        {QStringLiteral("params"), initParams},
    });
}

void NotebookLspClient::sendMessage(const QJsonObject &obj)
{
    if (!m_process || m_process->state() != QProcess::Running) {
        return;
    }
    const QByteArray body = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    const QByteArray frame = QByteArray("Content-Length: ") + QByteArray::number(body.size()) + "\r\n\r\n" + body;
    m_process->write(frame);
}

void NotebookLspClient::updateDocument(const QString &text)
{
    m_latestText = text;
    if (!m_process && !m_serverPath.isEmpty()) {
        startIfNeeded();
    }
    if (!m_initialized || m_documentUri.isEmpty()) {
        return;
    }

    if (!m_docOpened) {
        m_docOpened = true;
        m_docVersion = 1;
        sendMessage(QJsonObject{
            {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("method"), QStringLiteral("textDocument/didOpen")},
            {QStringLiteral("params"), QJsonObject{
                {QStringLiteral("textDocument"), QJsonObject{
                    {QStringLiteral("uri"), m_documentUri},
                    {QStringLiteral("languageId"), QStringLiteral("python")},
                    {QStringLiteral("version"), m_docVersion},
                    {QStringLiteral("text"), m_latestText},
                }},
            }},
        });
    } else {
        ++m_docVersion;
        sendMessage(QJsonObject{
            {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("method"), QStringLiteral("textDocument/didChange")},
            {QStringLiteral("params"), QJsonObject{
                {QStringLiteral("textDocument"), QJsonObject{
                    {QStringLiteral("uri"), m_documentUri},
                    {QStringLiteral("version"), m_docVersion},
                }},
                {QStringLiteral("contentChanges"), QJsonArray{
                    QJsonObject{{QStringLiteral("text"), m_latestText}},
                }},
            }},
        });
    }
}

void NotebookLspClient::requestCompletion(int line, int character, int cellIndex, const QString &expr)
{
    if (!m_initialized || !m_docOpened || m_documentUri.isEmpty()) {
        return;
    }
    const int id = m_nextId++;
    m_pendingCompletions.insert(id, {cellIndex, expr});

    sendMessage(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), id},
        {QStringLiteral("method"), QStringLiteral("textDocument/completion")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), m_documentUri}}},
            {QStringLiteral("position"), QJsonObject{{QStringLiteral("line"), line}, {QStringLiteral("character"), character}}},
        }},
    });
}

void NotebookLspClient::requestHover(int line, int character, int cellIndex, const QPoint &globalPos)
{
    if (!m_initialized || !m_docOpened || m_documentUri.isEmpty()) {
        return;
    }
    const int id = m_nextId++;
    m_pendingHovers.insert(id, {cellIndex, globalPos});

    sendMessage(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), id},
        {QStringLiteral("method"), QStringLiteral("textDocument/hover")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), m_documentUri}}},
            {QStringLiteral("position"), QJsonObject{{QStringLiteral("line"), line}, {QStringLiteral("character"), character}}},
        }},
    });
}

void NotebookLspClient::onReadyReadStdout()
{
    if (!m_process) {
        return;
    }
    m_readBuffer.append(m_process->readAllStandardOutput());

    while (true) {
        int hdrEnd = m_readBuffer.indexOf("\r\n\r\n");
        int sepLen = 4;
        if (hdrEnd < 0) {
            hdrEnd = m_readBuffer.indexOf("\n\n");
            sepLen = 2;
        }
        if (hdrEnd < 0) {
            break;
        }

        const QByteArray hdrBlock = m_readBuffer.left(hdrEnd);
        int contentLen = -1;
        const QList<QByteArray> lines = hdrBlock.split('\n');
        for (QByteArray l : lines) {
            l = l.trimmed();
            if (l.toLower().startsWith("content-length:")) {
                contentLen = l.mid(15).trimmed().toInt();
            }
        }
        if (contentLen < 0) {
            m_readBuffer.remove(0, hdrEnd + sepLen);
            continue;
        }
        if (m_readBuffer.size() < hdrEnd + sepLen + contentLen) {
            break;
        }

        const QByteArray payload = m_readBuffer.mid(hdrEnd + sepLen, contentLen);
        m_readBuffer.remove(0, hdrEnd + sepLen + contentLen);

        const QJsonDocument doc = QJsonDocument::fromJson(payload);
        if (doc.isObject()) {
            handleMessage(doc.object());
        }
    }
}

void NotebookLspClient::handleMessage(const QJsonObject &msg)
{
    const int id = msg.value(QStringLiteral("id")).toInt(-1);
    const QString method = msg.value(QStringLiteral("method")).toString();

    if (id == m_initId && msg.contains(QStringLiteral("result"))) {
        m_initialized = true;
        sendMessage(QJsonObject{
            {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("method"), QStringLiteral("initialized")},
            {QStringLiteral("params"), QJsonObject()},
        });
        Q_EMIT serverStateChanged(true, serverName());
        if (!m_latestText.isNull()) {
            updateDocument(m_latestText);
        }
        return;
    }

    if (id >= 0 && m_pendingCompletions.contains(id)) {
        const PendingCompletion req = m_pendingCompletions.take(id);
        const QJsonValue res = msg.value(QStringLiteral("result"));
        QJsonArray arr;
        if (res.isArray()) {
            arr = res.toArray();
        } else if (res.isObject()) {
            arr = res.toObject().value(QStringLiteral("items")).toArray();
        }
        QStringList items;
        items.reserve(arr.size());
        for (const QJsonValue &v : arr) {
            const QJsonObject item = v.toObject();
            const QString label = item.value(QStringLiteral("insertText")).toString().isEmpty()
                ? item.value(QStringLiteral("label")).toString()
                : item.value(QStringLiteral("insertText")).toString();
            if (!label.isEmpty() && !items.contains(label)) {
                items.append(label);
            }
            if (items.size() >= 80) {
                break;
            }
        }
        Q_EMIT completionReceived(req.cellIndex, req.expr, items);
        return;
    }

    if (id >= 0 && m_pendingHovers.contains(id)) {
        const PendingHover req = m_pendingHovers.take(id);
        const QJsonObject res = msg.value(QStringLiteral("result")).toObject();
        const QJsonValue contents = res.value(QStringLiteral("contents"));
        QString text;
        if (contents.isString()) {
            text = contents.toString();
        } else if (contents.isObject()) {
            text = contents.toObject().value(QStringLiteral("value")).toString();
        } else if (contents.isArray()) {
            QStringList parts;
            for (const QJsonValue &v : contents.toArray()) {
                if (v.isString()) {
                    parts << v.toString();
                } else if (v.isObject()) {
                    parts << v.toObject().value(QStringLiteral("value")).toString();
                }
            }
            text = parts.join(QStringLiteral("\n\n"));
        }
        if (!text.trimmed().isEmpty()) {
            Q_EMIT hoverReceived(req.cellIndex, req.globalPos, text.trimmed());
        }
        return;
    }

    if (method == QStringLiteral("textDocument/publishDiagnostics")) {
        const QJsonObject params = msg.value(QStringLiteral("params")).toObject();
        if (params.value(QStringLiteral("uri")).toString() != m_documentUri) {
            return;
        }
        const QJsonArray arr = params.value(QStringLiteral("diagnostics")).toArray();
        QList<LspDiagnostic> diags;
        diags.reserve(arr.size());
        for (const QJsonValue &v : arr) {
            const QJsonObject d = v.toObject();
            const QJsonObject range = d.value(QStringLiteral("range")).toObject();
            const QJsonObject start = range.value(QStringLiteral("start")).toObject();
            const QJsonObject end = range.value(QStringLiteral("end")).toObject();
            LspDiagnostic item;
            item.line = start.value(QStringLiteral("line")).toInt();
            item.startCol = start.value(QStringLiteral("character")).toInt();
            item.endCol = (end.value(QStringLiteral("line")).toInt() == item.line)
                ? end.value(QStringLiteral("character")).toInt()
                : item.startCol + 1;
            item.severity = d.value(QStringLiteral("severity")).toInt(1);
            item.message = d.value(QStringLiteral("message")).toString();
            item.source = d.value(QStringLiteral("source")).toString();
            diags.append(item);
        }
        Q_EMIT diagnosticsReceived(diags);
    }
}

void NotebookLspClient::shutdown()
{
    m_pendingCompletions.clear();
    m_pendingHovers.clear();
    m_initialized = false;
    m_docOpened = false;
    if (!m_process) {
        return;
    }
    if (m_process->state() == QProcess::Running) {
        sendMessage(QJsonObject{
            {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("id"), m_nextId++},
            {QStringLiteral("method"), QStringLiteral("shutdown")},
        });
        sendMessage(QJsonObject{
            {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("method"), QStringLiteral("exit")},
        });
        m_process->closeWriteChannel();
        if (!m_process->waitForFinished(300)) {
            m_process->kill();
            m_process->waitForFinished(300);
        }
    }
    m_process->deleteLater();
    m_process = nullptr;
}

} // namespace KateNotebook
