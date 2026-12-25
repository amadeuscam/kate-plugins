#pragma once

#include "todoscanner.h"

#include <QHash>
#include <QList>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QWidget>

class QLabel;
class QLineEdit;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace KTextEditor
{
class MainWindow;
class View;
}

class TodoTreeWidget : public QWidget
{
    Q_OBJECT

public:
    explicit TodoTreeWidget(KTextEditor::MainWindow *mainWindow, QWidget *parent = nullptr);
    ~TodoTreeWidget() override;

    void setRootPath(const QString &rootPath);
    void refreshNow();
    void focusTree();

private Q_SLOTS:
    void onKateProjectChanged();
    void onScanFinished(const QList<TodoItem> &items);
    void onItemActivated(QTreeWidgetItem *item, int column);
    void onContextMenuRequested(const QPoint &pos);

private:
    void connectToKateProjectPlugin();
    QString activeKateProjectBaseDir() const;
    void updateProjectFromContext(KTextEditor::View *view);
    void rebuildTree();
    void jumpToItem(QTreeWidgetItem *item);
    static QString detectProjectRootForFile(const QString &filePath);

    QPointer<KTextEditor::MainWindow> m_mainWindow;
    QPointer<QObject> m_kateProjectView;
    TodoScanner *m_scanner = nullptr;

    QLabel *m_titleLabel = nullptr;
    QToolButton *m_groupModeBtn = nullptr;
    QLineEdit *m_filterEdit = nullptr;
    QTreeWidget *m_tree = nullptr;
    QHash<QString, QToolButton *> m_tagButtons;

    QString m_rootPath;
    QList<TodoItem> m_allItems;
    QString m_activeTagFilter; // empty = all
    bool m_groupByTag = false;
    QTimer m_rescanDebounce;
};
