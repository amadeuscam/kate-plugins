/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#pragma once

#include "markdownrenderer.h"

#include <KSyntaxHighlighting/Repository>
#include <KTextEditor/Plugin>

#include <QPointer>
#include <QTimer>

class QAction;
class QLabel;
class QPushButton;
class QTextBrowser;
class QTextDocument;
class QUrl;
class KMultiTabBar;
class KMultiTabBarTab;

namespace KTextEditor
{
class Document;
class MainWindow;
class View;
}

namespace KateMarkdown
{

class MarkdownPreviewPlugin final : public KTextEditor::Plugin
{
    Q_OBJECT

public:
    explicit MarkdownPreviewPlugin(QObject *parent, const QVariantList &args = {});
    ~MarkdownPreviewPlugin() override = default;

    QObject *createView(KTextEditor::MainWindow *mainWindow) override;

    KSyntaxHighlighting::Repository &repository()
    {
        return m_repository;
    }

private:
    KSyntaxHighlighting::Repository m_repository;
};

class MarkdownPreviewPluginView final : public QObject
{
    Q_OBJECT

public:
    MarkdownPreviewPluginView(MarkdownPreviewPlugin *plugin, KTextEditor::MainWindow *mainWindow);
    ~MarkdownPreviewPluginView() override;

    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void onActiveViewChanged(KTextEditor::View *view);
    void onDocumentTextChanged();
    void onDocumentMetaChanged();
    void onViewConfigChanged();
    void onEditorScrolled();
    void onPreviewScrolled();
    void onAnchorClicked(const QUrl &url);
    void onPinToggled(bool checked);
    void onSyncScrollToggled(bool checked);
    void onZoomIn();
    void onZoomOut();
    void onExportHtml();
    void onFloatingPreviewToggled(bool checked);

    void ensureToolView();
    void destroyToolView();
    void hideSidebarTab();
    void updateMarkdownContext();
    void updateFloatingButton();
    void positionFloatingButton();

    void scheduleRender();
    void renderNow(bool force = false);
    void syncPreviewScrollToEditor();
    void applyBrowserTheme(const RenderPalette &pal);

    static bool isMarkdownDocument(KTextEditor::Document *doc);

    MarkdownPreviewPlugin *m_plugin = nullptr;
    KTextEditor::MainWindow *m_mainWindow = nullptr;
    MarkdownRenderer m_renderer;

    QPointer<QWidget> m_toolView;
    QPointer<KMultiTabBarTab> m_sidebarTab;
    QPointer<KMultiTabBar> m_sidebarBar;
    QPointer<QTextBrowser> m_browser;
    QPointer<QLabel> m_statusLabel;
    QPointer<QAction> m_pinAction;
    QPointer<QAction> m_syncAction;
    QPointer<QAction> m_exportAction;
    QPointer<QPushButton> m_floatingButton;

    QPointer<KTextEditor::View> m_trackedView;
    QPointer<KTextEditor::Document> m_trackedDoc;
    QPointer<KTextEditor::View> m_activeView;
    QPointer<QTextDocument> m_ownedDoc;

    QTimer m_debounceTimer;
    int m_zoomOffset = 0;
    bool m_dirty = false;
    bool m_syncingScroll = false;
    bool m_previewOpen = false;
    bool m_syncScroll = true;
    bool m_pinned = false;
    bool m_destroyingToolView = false;
    QString m_lastRenderedTheme;
    int m_lastZoomOffset = 0;
};

} // namespace KateMarkdown
