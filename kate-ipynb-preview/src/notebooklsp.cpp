/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "notebooklsp.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPoint>
#include <QSet>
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
        if (fi.exists() && fi.isExecutable() && !fi.isDir()) {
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

QString NotebookLspClient::detectServer(const QString &workingDir,
                                        QStringList *argsOut,
                                        const QString &pythonExecutable)
{
    QStringList extraDirs;
    if (!pythonExecutable.isEmpty()) {
        const QFileInfo pyFi(pythonExecutable);
        if (pyFi.exists()) {
            extraDirs << pyFi.absolutePath();
        }
    }
    if (!workingDir.isEmpty()) {
        QDir d(workingDir);
        for (int depth = 0; depth < 5 && d.exists(); ++depth) {
            extraDirs << d.filePath(QStringLiteral(".venv/bin"))
                      << d.filePath(QStringLiteral("venv/bin"));
            if (QFileInfo::exists(d.filePath(QStringLiteral(".git")))) {
                break;
            }
            if (!d.cdUp()) {
                break;
            }
        }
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
    const QString detected = detectServer(workingDir, &args, pythonExecutable);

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
    m_lastSentText.clear();
    m_readBuffer.clear();

    m_process = new QProcess(this);
    if (!m_workingDir.isEmpty() && QDir(m_workingDir).exists()) {
        m_process->setWorkingDirectory(m_workingDir);
    }
    m_process->setProcessChannelMode(QProcess::SeparateChannels);

    connect(m_process, &QProcess::started, this, &NotebookLspClient::sendInitialize);
    connect(m_process, &QProcess::readyReadStandardOutput, this, &NotebookLspClient::onReadyReadStdout);
    connect(m_process, &QProcess::readyReadStandardError, this, [this]() {
        if (m_process) {
            m_process->readAllStandardError();
        }
    });
    connect(m_process, &QProcess::finished, this, [this]() {
        m_initialized = false;
        m_docOpened = false;
        Q_EMIT serverStateChanged(false, serverName());
    });
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError err) {
        if (err == QProcess::FailedToStart && m_process) {
            m_process->deleteLater();
            m_process = nullptr;
            Q_EMIT serverStateChanged(false, serverName());
        }
    });

    m_process->start(m_serverPath, m_serverArgs);
}

void NotebookLspClient::sendInitialize()
{
    if (!m_process || m_process->state() != QProcess::Running) {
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
                    {QStringLiteral("documentationFormat"), QJsonArray{QStringLiteral("plaintext"), QStringLiteral("markdown")}},
                }},
            }},
            {QStringLiteral("hover"), QJsonObject{
                {QStringLiteral("contentFormat"), QJsonArray{QStringLiteral("plaintext"), QStringLiteral("markdown")}},
            }},
            {QStringLiteral("signatureHelp"), QJsonObject{
                {QStringLiteral("signatureInformation"), QJsonObject{
                    {QStringLiteral("documentationFormat"), QJsonArray{QStringLiteral("plaintext"), QStringLiteral("markdown")}},
                }},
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

    if (m_docOpened && m_latestText == m_lastSentText) {
        return;
    }

    m_lastSentText = m_latestText;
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
    m_pendingCompletions.insert(id, {cellIndex, QString(), expr});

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

void NotebookLspClient::requestCompletionById(int line, int character, const QString &cellId, const QString &expr)
{
    if (!m_initialized || !m_docOpened || m_documentUri.isEmpty()) {
        return;
    }
    const int id = m_nextId++;
    m_pendingCompletions.insert(id, {-1, cellId, expr});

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
    m_pendingHovers.insert(id, {cellIndex, QString(), globalPos});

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

void NotebookLspClient::requestHoverById(int line, int character, const QString &cellId, const QPoint &globalPos)
{
    if (!m_initialized || !m_docOpened || m_documentUri.isEmpty()) {
        return;
    }
    const int id = m_nextId++;
    m_pendingHovers.insert(id, {-1, cellId, globalPos});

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

void NotebookLspClient::requestSignatureHelpById(int line, int character, const QString &cellId, const QPoint &globalPos)
{
    if (!m_initialized || !m_docOpened || m_documentUri.isEmpty()) {
        return;
    }
    const int id = m_nextId++;
    m_pendingSignatures.insert(id, {cellId, globalPos});

    sendMessage(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), id},
        {QStringLiteral("method"), QStringLiteral("textDocument/signatureHelp")},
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

        QStringList plainItems;
        QList<LspCompletionItem> richItems;
        QSet<QString> seen;
        plainItems.reserve(qMin(80, static_cast<int>(arr.size())));
        richItems.reserve(qMin(80, static_cast<int>(arr.size())));

        for (const QJsonValue &v : arr) {
            const QJsonObject item = v.toObject();
            const QString label = item.value(QStringLiteral("label")).toString();
            const QString ins = item.value(QStringLiteral("insertText")).toString();
            const QString effective = ins.isEmpty() ? label : ins;
            if (effective.isEmpty() || seen.contains(effective)) {
                continue;
            }
            seen.insert(effective);
            plainItems.append(effective);

            LspCompletionItem ri;
            ri.label = label.isEmpty() ? effective : label;
            ri.insertText = effective;
            ri.detail = item.value(QStringLiteral("detail")).toString();
            const QJsonValue docVal = item.value(QStringLiteral("documentation"));
            if (docVal.isString()) {
                ri.documentation = docVal.toString().trimmed();
            } else if (docVal.isObject()) {
                ri.documentation = docVal.toObject().value(QStringLiteral("value")).toString().trimmed();
            }
            ri.kind = item.value(QStringLiteral("kind")).toInt(0);
            richItems.append(ri);

            if (plainItems.size() >= 80) {
                break;
            }
        }
        if (!req.cellId.isEmpty()) {
            Q_EMIT richCompletionReceivedById(req.cellId, req.expr, richItems);
        }
        if (req.cellIndex >= 0) {
            Q_EMIT completionReceived(req.cellIndex, req.expr, plainItems);
        }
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
            if (!req.cellId.isEmpty()) {
                Q_EMIT hoverReceivedById(req.cellId, req.globalPos, text.trimmed());
            }
            if (req.cellIndex >= 0) {
                Q_EMIT hoverReceived(req.cellIndex, req.globalPos, text.trimmed());
            }
        }
        return;
    }

    if (id >= 0 && m_pendingSignatures.contains(id)) {
        const PendingSignature req = m_pendingSignatures.take(id);
        const QJsonObject res = msg.value(QStringLiteral("result")).toObject();
        const QJsonArray sigs = res.value(QStringLiteral("signatures")).toArray();
        if (!sigs.isEmpty()) {
            const int activeIdx = qBound(0, res.value(QStringLiteral("activeSignature")).toInt(0), static_cast<int>(sigs.size()) - 1);
            const QJsonObject sig = sigs.at(activeIdx).toObject();
            const QString sigLabel = sig.value(QStringLiteral("label")).toString().trimmed();
            const int activeParam = res.value(QStringLiteral("activeParameter")).toInt(
                sig.value(QStringLiteral("activeParameter")).toInt(-1));
            const QJsonArray params = sig.value(QStringLiteral("parameters")).toArray();

            QString md;
            if (!sigLabel.isEmpty()) {
                md = QStringLiteral("```python\n%1\n```").arg(sigLabel);
            }
            if (activeParam >= 0 && activeParam < params.size()) {
                const QJsonObject pObj = params.at(activeParam).toObject();
                const QJsonValue pLabelVal = pObj.value(QStringLiteral("label"));
                QString pName;
                if (pLabelVal.isString()) {
                    pName = pLabelVal.toString();
                } else if (pLabelVal.isArray()) {
                    const QJsonArray rng = pLabelVal.toArray();
                    if (rng.size() == 2) {
                        const int s = rng.at(0).toInt();
                        const int e = rng.at(1).toInt();
                        if (s >= 0 && e > s && e <= sigLabel.size()) {
                            pName = sigLabel.mid(s, e - s);
                        }
                    }
                }
                if (!pName.isEmpty()) {
                    md.append(QStringLiteral("\n\n**Parameter:** `%1`").arg(pName));
                }
                const QJsonValue pDocVal = pObj.value(QStringLiteral("documentation"));
                QString pDoc = pDocVal.isString() ? pDocVal.toString() : pDocVal.toObject().value(QStringLiteral("value")).toString();
                if (!pDoc.trimmed().isEmpty()) {
                    md.append(QStringLiteral(" — ") + pDoc.trimmed());
                }
            }
            const QJsonValue docVal = sig.value(QStringLiteral("documentation"));
            QString docStr;
            if (docVal.isString()) {
                docStr = docVal.toString();
            } else if (docVal.isObject()) {
                docStr = docVal.toObject().value(QStringLiteral("value")).toString();
            }
            if (!docStr.trimmed().isEmpty()) {
                const QString firstPara = docStr.trimmed().section(QStringLiteral("\n\n"), 0, 0);
                md.append(QStringLiteral("\n\n") + (firstPara.size() <= 320 ? firstPara : (firstPara.left(317) + QStringLiteral("..."))));
            }
            if (!md.trimmed().isEmpty()) {
                Q_EMIT signatureHelpReceivedById(req.cellId, req.globalPos, md.trimmed());
            }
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
    m_pendingSignatures.clear();
    m_initialized = false;
    m_docOpened = false;
    m_lastSentText.clear();
    if (!m_process) {
        return;
    }
    if (m_process->state() != QProcess::NotRunning) {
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
        }
        if (!m_process->waitForFinished(300)) {
            m_process->kill();
            m_process->waitForFinished(300);
        }
    }
    m_process->deleteLater();
    m_process = nullptr;
}

} // namespace KateNotebook
