/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#pragma once

#include "notebookwidget.h"

#include <KSyntaxHighlighting/Repository>
#include <KTextEditor/Plugin>

#include <QHash>
#include <QPointer>
#include <QSet>

class QPushButton;
class QTabBar;

namespace KTextEditor
{
class Document;
class MainWindow;
class View;
}

namespace KateNotebook
{

class NotebookPreviewPlugin final : public KTextEditor::Plugin
{
    Q_OBJECT

public:
    explicit NotebookPreviewPlugin(QObject *parent, const QVariantList &args = {});
    ~NotebookPreviewPlugin() override = default;

    QObject *createView(KTextEditor::MainWindow *mainWindow) override;

    KSyntaxHighlighting::Repository &repository()
    {
        return m_repository;
    }

private:
    KSyntaxHighlighting::Repository m_repository;
};

class NotebookPreviewPluginView final : public QObject
{
    Q_OBJECT

public:
    NotebookPreviewPluginView(NotebookPreviewPlugin *plugin, KTextEditor::MainWindow *mainWindow);
    ~NotebookPreviewPluginView() override;

    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void onActiveViewChanged(KTextEditor::View *view);
    void onWidgetRemoved(QWidget *widget);
    void openVisualNotebook(KTextEditor::Document *doc, KTextEditor::View *sourceView);
    void setJsonTabVisible(KTextEditor::Document *doc, bool visible);
    void updateFloatingButton();
    void positionFloatingButton();

    static bool isNotebookDocument(KTextEditor::Document *doc);
    static QTabBar *findTabBarForView(KTextEditor::View *view);

    struct JsonTabRef {
        QPointer<QTabBar> tabBar;
        int lastKnownIndex = -1;
        QString docName;
    };

    NotebookPreviewPlugin *m_plugin = nullptr;
    KTextEditor::MainWindow *m_mainWindow = nullptr;

    QHash<KTextEditor::Document *, QPointer<NotebookWidget>> m_notebooks;
    QHash<KTextEditor::Document *, JsonTabRef> m_hiddenJsonTabs;
    QSet<KTextEditor::Document *> m_jsonModeDocs;
    bool m_shuttingDown = false;

    QPointer<KTextEditor::View> m_activeView;
    QPointer<QPushButton> m_floatingButton;
};

} // namespace KateNotebook
