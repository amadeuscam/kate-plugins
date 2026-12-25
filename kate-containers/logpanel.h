#pragma once

#include "ansi.h"
#include "engine.h"

#include <QHash>
#include <QPlainTextEdit>
#include <QPointer>
#include <QStringDecoder>
#include <QWidget>

#include <functional>

class QCheckBox;
class QHBoxLayout;
class QLineEdit;
class QProcess;
class QTabWidget;
class QToolButton;

// Read-only log viewer: ANSI colours, carriage-return progress lines, follow mode and in-text search.
class LogView : public QWidget
{
    Q_OBJECT

public:
    explicit LogView(QWidget *parent = nullptr);

    void appendBytes(const QByteArray &bytes); // UTF-8, may split multi-byte sequences across calls
    void appendText(const QString &text);
    void appendNotice(const QString &text); // dim, on its own line
    void clear();
    void setMaxLines(int lines);
    QString plainText() const { return m_edit->toPlainText(); }
    QPlainTextEdit *edit() const { return m_edit; }
    void addToolButton(QToolButton *button);
    bool follow() const;
    void setFollow(bool on);
    void findText(const QString &text, bool backwards);

private:
    void insertSpan(QTextCursor &cursor, const QString &text, const QTextCharFormat &format);
    void updateHighlights();

    QPlainTextEdit *m_edit = nullptr;
    QHBoxLayout *m_toolLayout = nullptr;
    QLineEdit *m_search = nullptr;
    QToolButton *m_followBtn = nullptr;
    QStringDecoder m_decoder{QStringDecoder::Utf8};
    AnsiParser m_ansi;
    bool m_pendingCR = false;
};

// Streams one container's logs into a LogView through the engine's REST API.
class ContainerLogSession : public QObject
{
    Q_OBJECT

public:
    ContainerLogSession(ContainerEngine *engine, const QString &id, const QString &name, int tail, LogView *view, QObject *parent);
    ~ContainerLogSession() override;

    void start(bool timestamps);
    void stop();
    bool isActive() const { return !m_request.isNull(); }
    QString containerId() const { return m_id; }

Q_SIGNALS:
    void stateChanged();

private:
    QPointer<ContainerEngine> m_engine;
    QString m_id;
    QString m_name;
    int m_tail = 500;
    QPointer<LogView> m_view;
    QPointer<ApiRequest> m_request;
    LogDemuxer m_demux;
    bool m_timestamps = false;
};

// Bottom panel: one closable tab per container log stream or CLI process (compose, build, pull...).
class LogPanel : public QWidget
{
    Q_OBJECT

public:
    explicit LogPanel(QWidget *parent = nullptr);
    ~LogPanel() override;

    void setSettings(int tailLines, int maxLines);
    void openContainerLogs(ContainerEngine *engine, const QString &id, const QString &name);
    // Runs a CLI command and shows its output in a tab. `onFinished` receives the exit code (-1 = failed to start).
    QProcess *runProcess(const QString &title,
                         const QString &program,
                         const QStringList &args,
                         const QString &workDir,
                         std::function<void(int)> onFinished = {});
    int tabCount() const;
    LogView *viewAt(int index) const;
    QString tabTitle(int index) const;

Q_SIGNALS:
    void activityRequested(); // a new tab opened: the host should reveal the panel

private:
    void closeTab(int index);
    int indexOfKey(const QString &key) const;
    LogView *createView(const QString &key, const QString &title);

    QTabWidget *m_tabs = nullptr;
    int m_tail = 500;
    int m_maxLines = 20000;
    QHash<QString, QPointer<ContainerLogSession>> m_sessions; // key -> session
    QHash<QString, QPointer<QProcess>> m_processes;           // key -> process
};
