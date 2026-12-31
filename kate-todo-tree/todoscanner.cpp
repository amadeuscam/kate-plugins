#include "todoscanner.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QTextStream>

namespace
{
constexpr int kMaxItems = 2000;
constexpr qint64 kMaxFileBytes = 2 * 1024 * 1024;

// Match common comment-prefixed tags: // TODO: msg, # FIXME msg, /* NOTE: msg */, -- HACK: msg, <!-- TODO: msg -->
const QRegularExpression &todoRegex()
{
    static const QRegularExpression re(
        QStringLiteral(R"((?:#|//|/\*|--|<!--|\*|;)\s*\b(TODO|FIXME|BUG|HACK|NOTE|XXX)\b(?:\([^)]*\))?\s*[:\-]?\s*(.*))"),
        QRegularExpression::CaseInsensitiveOption);
    return re;
}

QString cleanTodoMessage(QString msg)
{
    msg = msg.trimmed();
    if (msg.endsWith(QLatin1String("*/"))) {
        msg.chop(2);
    } else if (msg.endsWith(QLatin1String("-->"))) {
        msg.chop(3);
    }
    return msg.trimmed();
}

bool shouldSkipDir(const QString &dirName)
{
    static const QSet<QString> skipped = {
        QStringLiteral(".git"),
        QStringLiteral(".hg"),
        QStringLiteral(".svn"),
        QStringLiteral(".venv"),
        QStringLiteral("venv"),
        QStringLiteral("node_modules"),
        QStringLiteral("build"),
        QStringLiteral("dist"),
        QStringLiteral("target"),
        QStringLiteral("__pycache__"),
        QStringLiteral(".mypy_cache"),
        QStringLiteral(".ruff_cache"),
        QStringLiteral(".pytest_cache"),
        QStringLiteral(".cache"),
    };
    return skipped.contains(dirName);
}
} // namespace

TodoScanner::TodoScanner(QObject *parent)
    : QObject(parent)
{
}

TodoScanner::~TodoScanner()
{
    if (m_proc && m_proc->state() != QProcess::NotRunning) {
        m_proc->disconnect(this);
        m_proc->kill();
        m_proc->waitForFinished(250);
    }
}

void TodoScanner::cancel()
{
    if (m_proc) {
        QProcess *old = m_proc;
        m_proc = nullptr;
        old->disconnect(this);
        if (old->state() != QProcess::NotRunning) {
            connect(old, &QProcess::finished, old, &QObject::deleteLater);
            old->kill();
        } else {
            old->deleteLater();
        }
    }
}

bool TodoScanner::matchLine(const QString &lineText, QString *tagOut, QString *messageOut, int *colOut)
{
    const auto m = todoRegex().match(lineText);
    if (!m.hasMatch()) {
        return false;
    }
    if (tagOut) {
        *tagOut = m.captured(1).toUpper();
    }
    if (messageOut) {
        QString msg = cleanTodoMessage(m.captured(2));
        if (msg.isEmpty()) {
            msg = QStringLiteral("(no description)");
        }
        *messageOut = msg;
    }
    if (colOut) {
        *colOut = static_cast<int>(m.capturedStart(1));
    }
    return true;
}

QList<TodoItem> TodoScanner::parseRipgrepOutput(const QByteArray &output, const QString &rootDir)
{
    QList<TodoItem> items;
    if (output.isEmpty()) {
        return items;
    }
    const QDir root(rootDir);
    const QList<QByteArray> lines = output.split('\n');
    for (const QByteArray &raw : lines) {
        if (raw.isEmpty() || items.size() >= kMaxItems) {
            break;
        }
        const QString line = QString::fromUtf8(raw);
        // Format: path:line:col:text
        const int c1 = line.indexOf(QLatin1Char(':'));
        if (c1 <= 0) {
            continue;
        }
        const int c2 = line.indexOf(QLatin1Char(':'), c1 + 1);
        if (c2 <= c1) {
            continue;
        }
        const int c3 = line.indexOf(QLatin1Char(':'), c2 + 1);
        if (c3 <= c2) {
            continue;
        }
        bool okLine = false;
        const int lineNum = line.mid(c1 + 1, c2 - c1 - 1).toInt(&okLine);
        if (!okLine || lineNum <= 0) {
            continue;
        }
        const QString relPath = line.left(c1);
        const QString text = line.mid(c3 + 1);

        QString tag, msg;
        int col = 0;
        if (!matchLine(text, &tag, &msg, &col)) {
            continue;
        }

        TodoItem item;
        item.relPath = QDir::cleanPath(relPath);
        item.filePath = QDir::cleanPath(root.filePath(relPath));
        item.line = lineNum;
        item.column = qMax(0, col);
        item.tag = tag;
        item.message = msg;
        items.append(item);
    }
    return items;
}

QList<TodoItem> TodoScanner::scanDirectorySync(const QString &rootDir, int maxItems)
{
    QList<TodoItem> items;
    if (rootDir.isEmpty() || !QFileInfo(rootDir).isDir()) {
        return items;
    }

    const QDir root(rootDir);
    QList<QString> stack = {QDir::cleanPath(rootDir)};
    while (!stack.isEmpty() && items.size() < maxItems) {
        const QString curDirPath = stack.takeLast();
        QDir dir(curDirPath);
        const QFileInfoList entries = dir.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot | QDir::NoSymLinks);
        for (const QFileInfo &fi : entries) {
            if (items.size() >= maxItems) {
                break;
            }
            if (fi.isDir()) {
                if (!shouldSkipDir(fi.fileName())) {
                    stack.append(fi.absoluteFilePath());
                }
                continue;
            }
            if (fi.size() <= 0 || fi.size() > kMaxFileBytes) {
                continue;
            }
            QFile f(fi.absoluteFilePath());
            if (!f.open(QIODevice::ReadOnly)) {
                continue;
            }
            const QByteArray probe = f.peek(512);
            if (probe.contains('\0')) {
                continue; // skip binary files
            }
            QTextStream in(&f);
            int lineNum = 0;
            const QString rel = root.relativeFilePath(fi.absoluteFilePath());
            while (!in.atEnd() && items.size() < maxItems) {
                ++lineNum;
                const QString lineText = in.readLine();
                QString tag, msg;
                int col = 0;
                if (matchLine(lineText, &tag, &msg, &col)) {
                    TodoItem item;
                    item.filePath = QDir::cleanPath(fi.absoluteFilePath());
                    item.relPath = rel;
                    item.line = lineNum;
                    item.column = qMax(0, col);
                    item.tag = tag;
                    item.message = msg;
                    items.append(item);
                }
            }
        }
    }
    return items;
}

void TodoScanner::scanAsync(const QString &rootDir)
{
    cancel();
    const QString cleanRoot = QDir::cleanPath(QFileInfo(rootDir).absoluteFilePath());
    if (cleanRoot.isEmpty() || !QFileInfo(cleanRoot).isDir()) {
        Q_EMIT scanFinished({});
        return;
    }
    m_activeRoot = cleanRoot;
    Q_EMIT scanStarted();

    const QString rgBin = QStandardPaths::findExecutable(QStringLiteral("rg"));
    if (rgBin.isEmpty()) {
        Q_EMIT scanFinished(scanDirectorySync(cleanRoot));
        return;
    }

    m_proc = new QProcess(this);
    m_proc->setWorkingDirectory(cleanRoot);
    connect(m_proc, &QProcess::finished, this, [this, proc = m_proc, cleanRoot](int exitCode, QProcess::ExitStatus exitStatus) {
        const QByteArray out = proc ? proc->readAllStandardOutput() : QByteArray();
        if (proc == m_proc) {
            m_proc = nullptr;
        }
        if (proc) {
            proc->deleteLater();
        }
        if (cleanRoot != m_activeRoot) {
            return;
        }
        // rg exits 0 when matches found, 1 when no matches found
        if (exitStatus == QProcess::NormalExit && (exitCode == 0 || exitCode == 1)) {
            Q_EMIT scanFinished(parseRipgrepOutput(out, cleanRoot));
        } else {
            Q_EMIT scanFinished(scanDirectorySync(cleanRoot));
        }
    });

    m_proc->start(rgBin,
                  {QStringLiteral("--vimgrep"),
                   QStringLiteral("--no-heading"),
                   QStringLiteral("--color=never"),
                   QStringLiteral("--ignore-case"),
                   QStringLiteral("--max-filesize=2M"),
                   QStringLiteral("--glob=!.git/**"),
                   QStringLiteral("--glob=!.venv/**"),
                   QStringLiteral("--glob=!venv/**"),
                   QStringLiteral("--glob=!node_modules/**"),
                   QStringLiteral("--glob=!build/**"),
                   QStringLiteral("--glob=!target/**"),
                   QStringLiteral("--glob=!__pycache__/**"),
                   QStringLiteral(R"((#|//|/\*|--|<!--|\*|;)\s*\b(TODO|FIXME|BUG|HACK|NOTE|XXX)\b)"),
                   QStringLiteral(".")});
}

QColor TodoScanner::colorForTag(const QString &tag, bool isDarkTheme)
{
    const QString t = tag.toUpper();
    if (t == QLatin1String("FIXME") || t == QLatin1String("BUG")) {
        return isDarkTheme ? QColor(QStringLiteral("#f47067")) : QColor(QStringLiteral("#cf222e"));
    }
    if (t == QLatin1String("TODO")) {
        return isDarkTheme ? QColor(QStringLiteral("#e2c08d")) : QColor(QStringLiteral("#9a6700"));
    }
    if (t == QLatin1String("HACK") || t == QLatin1String("XXX")) {
        return isDarkTheme ? QColor(QStringLiteral("#d2a8ff")) : QColor(QStringLiteral("#8250df"));
    }
    if (t == QLatin1String("NOTE")) {
        return isDarkTheme ? QColor(QStringLiteral("#56d4dd")) : QColor(QStringLiteral("#0969da"));
    }
    return isDarkTheme ? QColor(QStringLiteral("#c9d1d9")) : QColor(QStringLiteral("#24292f"));
}
