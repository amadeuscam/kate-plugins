#pragma once

#include <QColor>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QString>

struct TodoItem {
    QString filePath;
    QString relPath;
    int line = 1;   // 1-based
    int column = 0; // 0-based
    QString tag;    // TODO | FIXME | BUG | HACK | NOTE | XXX
    QString message;
};

class TodoScanner : public QObject
{
    Q_OBJECT

public:
    explicit TodoScanner(QObject *parent = nullptr);
    ~TodoScanner() override;

    void scanAsync(const QString &rootDir);
    void cancel();

    static bool matchLine(const QString &lineText, QString *tagOut, QString *messageOut, int *colOut);
    static QList<TodoItem> parseRipgrepOutput(const QByteArray &output, const QString &rootDir);
    static QList<TodoItem> scanDirectorySync(const QString &rootDir, int maxItems = 2000);
    static QColor colorForTag(const QString &tag, bool isDarkTheme);

Q_SIGNALS:
    void scanStarted();
    void scanFinished(const QList<TodoItem> &items);

private:
    QPointer<QProcess> m_proc;
    QString m_activeRoot;
};
