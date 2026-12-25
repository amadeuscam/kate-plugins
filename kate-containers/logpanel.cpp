#include "logpanel.h"

#include <QCheckBox>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QIcon>
#include <QLineEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QScrollBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace
{
QToolButton *makeToolButton(QWidget *parent, const QString &iconName, const QString &fallbackText, const QString &tooltip, bool checkable = false)
{
    auto *b = new QToolButton(parent);
    const QIcon ic = QIcon::fromTheme(iconName);
    if (!ic.isNull()) {
        b->setIcon(ic);
    } else {
        b->setText(fallbackText);
    }
    b->setAutoRaise(true);
    b->setToolTip(tooltip);
    b->setCheckable(checkable);
    b->setFocusPolicy(Qt::NoFocus);
    return b;
}
} // namespace

// ---------------------------------------------------------------- LogView

LogView::LogView(QWidget *parent)
    : QWidget(parent)
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *bar = new QWidget(this);
    m_toolLayout = new QHBoxLayout(bar);
    m_toolLayout->setContentsMargins(4, 2, 4, 2);
    m_toolLayout->setSpacing(2);

    m_search = new QLineEdit(bar);
    m_search->setPlaceholderText(QStringLiteral("Buscar en el log…"));
    m_search->setClearButtonEnabled(true);
    m_search->setMaximumWidth(260);
    m_toolLayout->addWidget(m_search);

    auto *prev = makeToolButton(bar, QStringLiteral("go-up-search"), QStringLiteral("↑"), QStringLiteral("Coincidencia anterior (Mayús+Enter)"));
    auto *next = makeToolButton(bar, QStringLiteral("go-down-search"), QStringLiteral("↓"), QStringLiteral("Siguiente coincidencia (Enter)"));
    m_toolLayout->addWidget(prev);
    m_toolLayout->addWidget(next);
    m_toolLayout->addStretch(1);

    m_followBtn = makeToolButton(bar, QStringLiteral("go-bottom"), QStringLiteral("⤓"), QStringLiteral("Seguir salida (auto-scroll)"), true);
    m_followBtn->setChecked(true);
    auto *wrapBtn = makeToolButton(bar, QStringLiteral("text-wrap"), QStringLiteral("↩"), QStringLiteral("Ajuste de línea"), true);
    auto *clearBtn = makeToolButton(bar, QStringLiteral("edit-clear-all"), QStringLiteral("✕"), QStringLiteral("Limpiar"));
    m_toolLayout->addWidget(m_followBtn);
    m_toolLayout->addWidget(wrapBtn);
    m_toolLayout->addWidget(clearBtn);
    root->addWidget(bar);

    m_edit = new QPlainTextEdit(this);
    m_edit->setReadOnly(true);
    m_edit->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_edit->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_edit->setMaximumBlockCount(20000);
    m_edit->setFrameShape(QFrame::NoFrame);
    m_edit->setUndoRedoEnabled(false);
    root->addWidget(m_edit, 1);

    connect(m_search, &QLineEdit::textChanged, this, &LogView::updateHighlights);
    connect(m_search, &QLineEdit::returnPressed, this, [this]() {
        findText(m_search->text(), false);
    });
    connect(next, &QToolButton::clicked, this, [this]() {
        findText(m_search->text(), false);
    });
    connect(prev, &QToolButton::clicked, this, [this]() {
        findText(m_search->text(), true);
    });
    connect(wrapBtn, &QToolButton::toggled, this, [this](bool on) {
        m_edit->setLineWrapMode(on ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
    });
    connect(clearBtn, &QToolButton::clicked, this, &LogView::clear);
}

void LogView::addToolButton(QToolButton *button)
{
    // keep the stretch last: insert before follow/wrap/clear group (index = count - 4)
    m_toolLayout->insertWidget(qMax(0, m_toolLayout->count() - 4), button);
}

bool LogView::follow() const
{
    return m_followBtn->isChecked();
}

void LogView::setFollow(bool on)
{
    m_followBtn->setChecked(on);
}

void LogView::setMaxLines(int lines)
{
    m_edit->setMaximumBlockCount(qMax(1000, lines));
}

void LogView::clear()
{
    m_edit->clear();
    m_ansi.reset();
    m_pendingCR = false;
}

void LogView::appendBytes(const QByteArray &bytes)
{
    appendText(m_decoder(bytes));
}

void LogView::appendNotice(const QString &text)
{
    QTextCharFormat fmt;
    fmt.setForeground(m_edit->palette().color(QPalette::Disabled, QPalette::Text));
    fmt.setFontItalic(true);
    QTextCursor c(m_edit->document());
    c.movePosition(QTextCursor::End);
    c.beginEditBlock();
    if (c.positionInBlock() != 0) {
        c.insertBlock();
    }
    c.insertText(text, fmt);
    c.insertBlock();
    c.endEditBlock();
    if (follow()) {
        m_edit->verticalScrollBar()->setValue(m_edit->verticalScrollBar()->maximum());
    }
    m_pendingCR = false;
}

void LogView::insertSpan(QTextCursor &c, const QString &text, const QTextCharFormat &fmt)
{
    QString run;
    auto flush = [&]() {
        if (!run.isEmpty()) {
            c.insertText(run, fmt);
            run.clear();
        }
    };
    for (const QChar ch : text) {
        if (m_pendingCR) {
            m_pendingCR = false;
            if (ch != QLatin1Char('\n')) {
                // Lone carriage return: progress bars rewrite the current line.
                flush();
                c.movePosition(QTextCursor::StartOfBlock, QTextCursor::KeepAnchor);
                c.removeSelectedText();
            }
        }
        if (ch == QLatin1Char('\n')) {
            flush();
            c.insertBlock(QTextBlockFormat(), QTextCharFormat());
        } else if (ch == QLatin1Char('\r')) {
            flush();
            m_pendingCR = true;
        } else {
            run.append(ch);
        }
    }
    flush();
}

void LogView::appendText(const QString &text)
{
    if (text.isEmpty()) {
        return;
    }
    QScrollBar *sb = m_edit->verticalScrollBar();
    const bool stick = follow();
    const int oldValue = sb->value();

    QTextCursor c(m_edit->document());
    c.movePosition(QTextCursor::End);
    c.beginEditBlock();
    const auto spans = m_ansi.parse(text);
    for (const auto &span : spans) {
        insertSpan(c, span.text, span.format);
    }
    c.endEditBlock();

    if (stick) {
        sb->setValue(sb->maximum());
    } else {
        sb->setValue(oldValue);
    }
}

void LogView::findText(const QString &text, bool backwards)
{
    if (text.isEmpty()) {
        return;
    }
    QTextDocument::FindFlags flags;
    if (backwards) {
        flags |= QTextDocument::FindBackward;
    }
    if (!m_edit->find(text, flags)) {
        QTextCursor c = m_edit->textCursor();
        c.movePosition(backwards ? QTextCursor::End : QTextCursor::Start);
        m_edit->setTextCursor(c);
        m_edit->find(text, flags);
    }
    setFollow(false);
}

void LogView::updateHighlights()
{
    QList<QTextEdit::ExtraSelection> sels;
    const QString needle = m_search->text();
    if (!needle.isEmpty()) {
        QTextCharFormat fmt;
        fmt.setBackground(QColor(0xd2, 0x99, 0x22, 110));
        QTextCursor c(m_edit->document());
        int guard = 0;
        while (guard++ < 2000) {
            c = m_edit->document()->find(needle, c);
            if (c.isNull()) {
                break;
            }
            QTextEdit::ExtraSelection s;
            s.cursor = c;
            s.format = fmt;
            sels.append(s);
        }
    }
    m_edit->setExtraSelections(sels);
}

// ---------------------------------------------------------------- ContainerLogSession

ContainerLogSession::ContainerLogSession(ContainerEngine *engine, const QString &id, const QString &name, int tail, LogView *view, QObject *parent)
    : QObject(parent)
    , m_engine(engine)
    , m_id(id)
    , m_name(name)
    , m_tail(tail)
    , m_view(view)
{
}

ContainerLogSession::~ContainerLogSession()
{
    stop();
}

void ContainerLogSession::stop()
{
    if (m_request) {
        m_request->abort();
        m_request.clear();
    }
}

void ContainerLogSession::start(bool timestamps)
{
    stop();
    if (!m_engine || !m_view) {
        return;
    }
    m_timestamps = timestamps;
    m_demux = LogDemuxer();
    const QString path = ContainerEngine::compat(QStringLiteral("/containers/%1/logs?follow=1&stdout=1&stderr=1&tail=%2&timestamps=%3")
                                                     .arg(ContainerEngine::enc(m_id))
                                                     .arg(m_tail > 0 ? QString::number(m_tail) : QStringLiteral("all"))
                                                     .arg(timestamps ? 1 : 0));
    ApiRequest *req = m_engine->stream("GET", path);
    m_request = req;
    auto httpStatus = std::make_shared<int>(0);
    auto errorBody = std::make_shared<QByteArray>();

    connect(req, &ApiRequest::headersReceived, this, [httpStatus](int s) {
        *httpStatus = s;
    });
    connect(req, &ApiRequest::dataReceived, this, [this, httpStatus, errorBody](const QByteArray &chunk) {
        if (!m_view) {
            return;
        }
        if (*httpStatus >= 400) {
            errorBody->append(chunk);
            return;
        }
        for (const auto &f : m_demux.feed(chunk)) {
            m_view->appendBytes(f.data);
        }
    });
    connect(req, &ApiRequest::finished, this, [this, req, httpStatus, errorBody](int status, const QString &error) {
        if (m_request == req) {
            m_request.clear();
        }
        if (!m_view) {
            return;
        }
        for (const auto &f : m_demux.flush()) {
            m_view->appendBytes(f.data);
        }
        if (!error.isEmpty()) {
            m_view->appendNotice(QStringLiteral("[error de conexión: %1]").arg(error));
        } else if (*httpStatus >= 400) {
            ContainerEngine::Reply r;
            r.status = status;
            r.body = *errorBody;
            m_view->appendNotice(QStringLiteral("[error: %1]").arg(r.message()));
        } else {
            m_view->appendNotice(QStringLiteral("[stream finalizado: el contenedor se detuvo o fue eliminado]"));
        }
        Q_EMIT stateChanged();
    });
    Q_EMIT stateChanged();
}

// ---------------------------------------------------------------- LogPanel

LogPanel::LogPanel(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    m_tabs = new QTabWidget(this);
    m_tabs->setDocumentMode(true);
    m_tabs->setTabsClosable(true);
    m_tabs->setMovable(true);
    layout->addWidget(m_tabs);
    connect(m_tabs, &QTabWidget::tabCloseRequested, this, &LogPanel::closeTab);
}

LogPanel::~LogPanel()
{
    for (auto it = m_processes.begin(); it != m_processes.end(); ++it) {
        if (it.value()) {
            it.value()->disconnect();
            it.value()->kill();
            it.value()->waitForFinished(500);
        }
    }
}

void LogPanel::setSettings(int tailLines, int maxLines)
{
    m_tail = tailLines;
    m_maxLines = maxLines;
}

int LogPanel::tabCount() const
{
    return m_tabs->count();
}

LogView *LogPanel::viewAt(int index) const
{
    return qobject_cast<LogView *>(m_tabs->widget(index));
}

QString LogPanel::tabTitle(int index) const
{
    return m_tabs->tabText(index);
}

int LogPanel::indexOfKey(const QString &key) const
{
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (m_tabs->widget(i)->property("logKey").toString() == key) {
            return i;
        }
    }
    return -1;
}

LogView *LogPanel::createView(const QString &key, const QString &title)
{
    auto *view = new LogView(m_tabs);
    view->setProperty("logKey", key);
    view->setMaxLines(m_maxLines);
    const int idx = m_tabs->addTab(view, title);
    m_tabs->setCurrentIndex(idx);
    return view;
}

void LogPanel::closeTab(int index)
{
    QWidget *w = m_tabs->widget(index);
    if (!w) {
        return;
    }
    const QString key = w->property("logKey").toString();
    if (auto s = m_sessions.take(key)) {
        s->stop();
        s->deleteLater();
    }
    if (auto p = m_processes.take(key)) {
        p->disconnect();
        p->terminate();
        QTimer::singleShot(2000, p, [p]() {
            if (p->state() != QProcess::NotRunning) {
                p->kill();
            }
        });
        connect(p, &QProcess::finished, p, &QObject::deleteLater);
    }
    m_tabs->removeTab(index);
    w->deleteLater();
}

void LogPanel::openContainerLogs(ContainerEngine *engine, const QString &id, const QString &name)
{
    const QString key = QStringLiteral("c:") + id;
    const int existing = indexOfKey(key);
    if (existing >= 0) {
        m_tabs->setCurrentIndex(existing);
        auto session = m_sessions.value(key);
        if (session && !session->isActive()) {
            if (LogView *v = viewAt(existing)) {
                v->clear();
            }
            session->start(false);
        }
        Q_EMIT activityRequested();
        return;
    }

    LogView *view = createView(key, name);
    auto *session = new ContainerLogSession(engine, id, name, m_tail, view, this);
    m_sessions.insert(key, session);

    auto *tsBtn = makeToolButton(view, QStringLiteral("clock"), QStringLiteral("🕒"), QStringLiteral("Mostrar marcas de tiempo"), true);
    auto *reconnectBtn = makeToolButton(view, QStringLiteral("view-refresh"), QStringLiteral("↻"), QStringLiteral("Reconectar / recargar logs"));
    view->addToolButton(tsBtn);
    view->addToolButton(reconnectBtn);
    connect(tsBtn, &QToolButton::toggled, session, [view, session](bool on) {
        view->clear();
        session->start(on);
    });
    connect(reconnectBtn, &QToolButton::clicked, session, [view, session, tsBtn]() {
        view->clear();
        session->start(tsBtn->isChecked());
    });

    session->start(false);
    Q_EMIT activityRequested();
}

QProcess *LogPanel::runProcess(const QString &title, const QString &program, const QStringList &args, const QString &workDir, std::function<void(int)> onFinished)
{
    static int counter = 0;
    const QString key = QStringLiteral("p:%1").arg(++counter);
    LogView *view = createView(key, QStringLiteral("⚙ ") + title);
    view->appendNotice(QStringLiteral("$ %1 %2").arg(program, args.join(QLatin1Char(' '))));
    if (!workDir.isEmpty()) {
        view->appendNotice(QStringLiteral("(en %1)").arg(workDir));
    }

    auto *proc = new QProcess(this);
    m_processes.insert(key, proc);
    proc->setProcessChannelMode(QProcess::MergedChannels);
    if (!workDir.isEmpty()) {
        proc->setWorkingDirectory(workDir);
    }
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("PYTHONUNBUFFERED"), QStringLiteral("1"));
    env.insert(QStringLiteral("TERM"), QStringLiteral("xterm-256color"));
    proc->setProcessEnvironment(env);

    QPointer<LogView> pv(view);
    connect(proc, &QProcess::readyRead, view, [proc, pv]() {
        if (pv) {
            pv->appendBytes(proc->readAll());
        }
    });
    auto finishedOnce = std::make_shared<bool>(false);
    connect(proc, &QProcess::finished, this, [this, key, pv, onFinished, finishedOnce, proc](int code, QProcess::ExitStatus st) {
        if (*finishedOnce) {
            return;
        }
        *finishedOnce = true;
        if (pv) {
            pv->appendBytes(proc->readAll());
            pv->appendNotice(st == QProcess::CrashExit ? QStringLiteral("[proceso terminado abruptamente]")
                                                       : QStringLiteral("[proceso terminó con código %1]").arg(code));
        }
        const int idx = indexOfKey(key);
        if (idx >= 0) {
            m_tabs->setTabText(idx, (code == 0 && st == QProcess::NormalExit ? QStringLiteral("✓ ") : QStringLiteral("✗ ")) + m_tabs->tabText(idx).mid(2));
        }
        if (onFinished) {
            onFinished(st == QProcess::NormalExit ? code : -1);
        }
    });
    connect(proc, &QProcess::errorOccurred, this, [pv, onFinished, finishedOnce](QProcess::ProcessError err) {
        if (err != QProcess::FailedToStart || *finishedOnce) {
            return;
        }
        *finishedOnce = true;
        if (pv) {
            pv->appendNotice(QStringLiteral("[no se pudo ejecutar el comando: ¿está instalado y en el PATH?]"));
        }
        if (onFinished) {
            onFinished(-1);
        }
    });

    proc->start(program, args);
    Q_EMIT activityRequested();
    return proc;
}
