/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "markdownpreviewplugin.h"

#include <KLocalizedString>
#include <KMultiTabBar>
#include <KPluginFactory>
#include <KTextEditor/Document>
#include <KTextEditor/MainWindow>
#include <KTextEditor/View>

#include <QAction>
#include <QApplication>
#include <QDesktopServices>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QIcon>
#include <QLabel>
#include <QPalette>
#include <QPushButton>
#include <QScrollBar>
#include <QSet>
#include <QSignalBlocker>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTextStream>
#include <QToolBar>
#include <QVBoxLayout>

namespace KateMarkdown
{

MarkdownPreviewPlugin::MarkdownPreviewPlugin(QObject *parent, const QVariantList &args)
    : KTextEditor::Plugin(parent)
{
    Q_UNUSED(args);
}

QObject *MarkdownPreviewPlugin::createView(KTextEditor::MainWindow *mainWindow)
{
    return new MarkdownPreviewPluginView(this, mainWindow);
}

MarkdownPreviewPluginView::MarkdownPreviewPluginView(MarkdownPreviewPlugin *plugin, KTextEditor::MainWindow *mainWindow)
    : QObject(mainWindow)
    , m_plugin(plugin)
    , m_mainWindow(mainWindow)
    , m_renderer(plugin->repository())
{
    m_debounceTimer.setSingleShot(true);
    m_debounceTimer.setInterval(120);
    connect(&m_debounceTimer, &QTimer::timeout, this, [this]() {
        renderNow(false);
    });

    connect(m_mainWindow, &KTextEditor::MainWindow::viewChanged, this, &MarkdownPreviewPluginView::onActiveViewChanged);
    onActiveViewChanged(m_mainWindow->activeView());
}

MarkdownPreviewPluginView::~MarkdownPreviewPluginView()
{
    if (m_activeView) {
        m_activeView->removeEventFilter(this);
    }
    if (m_floatingButton) {
        delete m_floatingButton;
    }
    destroyToolView();
}

void MarkdownPreviewPluginView::ensureToolView()
{
    if (m_toolView) {
        return;
    }

    QSet<KMultiTabBarTab *> beforeTabs;
    if (QWidget *win = m_mainWindow->window()) {
        const auto existing = win->findChildren<KMultiTabBarTab *>();
        beforeTabs = QSet<KMultiTabBarTab *>(existing.begin(), existing.end());
    }

    const QIcon icon = QIcon::fromTheme(QStringLiteral("text-markdown"), QIcon::fromTheme(QStringLiteral("view-preview")));
    m_toolView = m_mainWindow->createToolView(
        m_plugin,
        QStringLiteral("kate_markdown_preview"),
        KTextEditor::MainWindow::Right,
        icon,
        i18n("Markdown Preview"));

    if (!m_toolView) {
        return;
    }

    if (QWidget *win = m_mainWindow->window()) {
        const auto afterTabs = win->findChildren<KMultiTabBarTab *>();
        for (KMultiTabBarTab *tab : afterTabs) {
            if (!beforeTabs.contains(tab)) {
                m_sidebarTab = tab;
                for (QWidget *p = tab->parentWidget(); p; p = p->parentWidget()) {
                    if (auto *bar = qobject_cast<KMultiTabBar *>(p)) {
                        m_sidebarBar = bar;
                        break;
                    }
                }
                break;
            }
        }
    }

    auto *container = new QWidget(m_toolView);
    container->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    auto *layout = new QVBoxLayout(container);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *toolbar = new QToolBar(container);
    toolbar->setIconSize(QSize(16, 16));
    toolbar->setMovable(false);

    m_statusLabel = new QLabel(i18n("Markdown"), toolbar);
    m_statusLabel->setContentsMargins(6, 0, 6, 0);
    m_statusLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    toolbar->addWidget(m_statusLabel);

    m_pinAction = toolbar->addAction(
        QIcon::fromTheme(QStringLiteral("window-pin"), QIcon::fromTheme(QStringLiteral("pin"))),
        i18n("Pin current document"));
    m_pinAction->setCheckable(true);
    m_pinAction->setChecked(m_pinned);
    m_pinAction->setToolTip(i18n("Keep previewing the current Markdown document when switching tabs"));
    connect(m_pinAction, &QAction::toggled, this, &MarkdownPreviewPluginView::onPinToggled);

    m_syncAction = toolbar->addAction(
        QIcon::fromTheme(QStringLiteral("link"), QIcon::fromTheme(QStringLiteral("object-locked"))),
        i18n("Sync scroll"));
    m_syncAction->setCheckable(true);
    m_syncAction->setChecked(m_syncScroll);
    m_syncAction->setToolTip(i18n("Synchronize scroll position with the active editor"));
    connect(m_syncAction, &QAction::toggled, this, &MarkdownPreviewPluginView::onSyncScrollToggled);

    auto *zoomOutAction = toolbar->addAction(
        QIcon::fromTheme(QStringLiteral("zoom-out")),
        i18n("Zoom out"));
    connect(zoomOutAction, &QAction::triggered, this, &MarkdownPreviewPluginView::onZoomOut);

    auto *zoomInAction = toolbar->addAction(
        QIcon::fromTheme(QStringLiteral("zoom-in")),
        i18n("Zoom in"));
    connect(zoomInAction, &QAction::triggered, this, &MarkdownPreviewPluginView::onZoomIn);

    auto *refreshAction = toolbar->addAction(
        QIcon::fromTheme(QStringLiteral("view-refresh")),
        i18n("Refresh preview"));
    connect(refreshAction, &QAction::triggered, this, [this]() {
        renderNow(true);
    });

    m_exportAction = toolbar->addAction(
        QIcon::fromTheme(QStringLiteral("document-export"), QIcon::fromTheme(QStringLiteral("document-save-as"))),
        i18n("Export HTML"));
    connect(m_exportAction, &QAction::triggered, this, &MarkdownPreviewPluginView::onExportHtml);

    auto *closeAction = toolbar->addAction(
        QIcon::fromTheme(QStringLiteral("window-close"), QIcon::fromTheme(QStringLiteral("dialog-close"))),
        i18n("Close preview"));
    connect(closeAction, &QAction::triggered, this, [this]() {
        m_previewOpen = false;
        m_pinned = false;
        if (m_floatingButton) {
            const QSignalBlocker blocker(m_floatingButton);
            m_floatingButton->setChecked(false);
        }
        destroyToolView();
    });

    m_browser = new QTextBrowser(container);
    m_browser->setOpenLinks(false);
    m_browser->setOpenExternalLinks(false);
    m_browser->setFrameShape(QFrame::NoFrame);
    m_browser->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    connect(m_browser, &QTextBrowser::anchorClicked, this, &MarkdownPreviewPluginView::onAnchorClicked);
    connect(m_browser->verticalScrollBar(), &QScrollBar::valueChanged, this, &MarkdownPreviewPluginView::onPreviewScrolled);

    layout->addWidget(toolbar);
    layout->addWidget(m_browser, 1);

    if (QLayout *tvLayout = m_toolView->layout()) {
        tvLayout->setContentsMargins(0, 0, 0, 0);
        tvLayout->addWidget(container);
    } else {
        auto *fallbackLayout = new QVBoxLayout(m_toolView);
        fallbackLayout->setContentsMargins(0, 0, 0, 0);
        fallbackLayout->addWidget(container);
    }

    if (m_sidebarTab) {
        m_sidebarTab->installEventFilter(this);
    }
    if (m_sidebarBar) {
        m_sidebarBar->installEventFilter(this);
    }

    m_toolView->installEventFilter(this);
    m_mainWindow->showToolView(m_toolView);
    hideSidebarTab();
}

void MarkdownPreviewPluginView::hideSidebarTab()
{
    if (m_sidebarTab) {
        m_sidebarTab->hide();
    }
    if (m_sidebarBar) {
        bool anyOtherVisible = false;
        const auto tabs = m_sidebarBar->findChildren<KMultiTabBarTab *>();
        for (const KMultiTabBarTab *t : tabs) {
            if (t != m_sidebarTab && !t->isHidden()) {
                anyOtherVisible = true;
                break;
            }
        }
        if (!anyOtherVisible) {
            m_sidebarBar->hide();
        }
    }
}

void MarkdownPreviewPluginView::destroyToolView()
{
    if (!m_toolView) {
        return;
    }
    m_destroyingToolView = true;
    m_debounceTimer.stop();
    if (m_sidebarTab) {
        m_sidebarTab->removeEventFilter(this);
    }
    if (m_sidebarBar) {
        m_sidebarBar->removeEventFilter(this);
    }
    m_toolView->removeEventFilter(this);
    delete m_toolView;
    m_toolView = nullptr;
    m_sidebarTab = nullptr;
    m_sidebarBar = nullptr;
    m_browser = nullptr;
    m_statusLabel = nullptr;
    m_pinAction = nullptr;
    m_syncAction = nullptr;
    m_exportAction = nullptr;
    m_ownedDoc = nullptr;
    m_destroyingToolView = false;
}

bool MarkdownPreviewPluginView::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_sidebarTab && event->type() == QEvent::Show) {
        QTimer::singleShot(0, this, &MarkdownPreviewPluginView::hideSidebarTab);
    } else if (watched == m_sidebarBar && event->type() == QEvent::Show) {
        QTimer::singleShot(0, this, &MarkdownPreviewPluginView::hideSidebarTab);
    } else if (watched == m_toolView) {
        if (event->type() == QEvent::Show) {
            m_previewOpen = true;
            if (m_floatingButton) {
                const QSignalBlocker blocker(m_floatingButton);
                m_floatingButton->setChecked(true);
            }
            if (m_dirty || !m_ownedDoc) {
                renderNow(true);
            }
        } else if (event->type() == QEvent::Hide && !m_destroyingToolView && !event->spontaneous()) {
            m_previewOpen = false;
            if (m_floatingButton) {
                const QSignalBlocker blocker(m_floatingButton);
                m_floatingButton->setChecked(false);
            }
            QTimer::singleShot(0, this, &MarkdownPreviewPluginView::destroyToolView);
        }
    } else if (watched == m_activeView) {
        if (event->type() == QEvent::Resize
            || event->type() == QEvent::Show
            || event->type() == QEvent::LayoutRequest) {
            positionFloatingButton();
        }
    }
    return QObject::eventFilter(watched, event);
}

bool MarkdownPreviewPluginView::isMarkdownDocument(KTextEditor::Document *doc)
{
    if (!doc) {
        return false;
    }
    if (doc->highlightingMode().compare(QStringLiteral("Markdown"), Qt::CaseInsensitive) == 0) {
        return true;
    }
    if (doc->mimeType().contains(QStringLiteral("markdown"), Qt::CaseInsensitive)) {
        return true;
    }
    const QString name = doc->url().fileName().toLower();
    return name.endsWith(QStringLiteral(".md"))
        || name.endsWith(QStringLiteral(".markdown"))
        || name.endsWith(QStringLiteral(".mkd"))
        || name.endsWith(QStringLiteral(".mdown"));
}

void MarkdownPreviewPluginView::onActiveViewChanged(KTextEditor::View *view)
{
    if (m_activeView != view) {
        if (m_activeView) {
            m_activeView->removeEventFilter(this);
        }
        if (m_floatingButton) {
            delete m_floatingButton;
            m_floatingButton = nullptr;
        }
        m_activeView = view;
        if (m_activeView) {
            m_activeView->installEventFilter(this);
        }
    }

    if (m_pinned && m_trackedDoc) {
        if (view && view->document() == m_trackedDoc && m_trackedView != view) {
            if (m_trackedView) {
                disconnect(m_trackedView, nullptr, this, nullptr);
            }
            m_trackedView = view;
            connect(m_trackedView, &KTextEditor::View::configChanged, this, &MarkdownPreviewPluginView::onViewConfigChanged);
            connect(m_trackedView, &KTextEditor::View::verticalScrollPositionChanged, this, &MarkdownPreviewPluginView::onEditorScrolled);
            connect(m_trackedView, &KTextEditor::View::displayRangeChanged, this, &MarkdownPreviewPluginView::onEditorScrolled);
        }
        updateFloatingButton();
        return;
    }

    if (m_trackedView == view && (!view || m_trackedDoc == view->document())) {
        updateMarkdownContext();
        return;
    }

    if (m_trackedView) {
        disconnect(m_trackedView, nullptr, this, nullptr);
    }
    if (m_trackedDoc) {
        disconnect(m_trackedDoc, nullptr, this, nullptr);
    }

    m_trackedView = view;
    m_trackedDoc = view ? view->document() : nullptr;

    if (m_trackedView) {
        connect(m_trackedView, &KTextEditor::View::configChanged, this, &MarkdownPreviewPluginView::onViewConfigChanged);
        connect(m_trackedView, &KTextEditor::View::verticalScrollPositionChanged, this, &MarkdownPreviewPluginView::onEditorScrolled);
        connect(m_trackedView, &KTextEditor::View::displayRangeChanged, this, &MarkdownPreviewPluginView::onEditorScrolled);
    }

    if (m_trackedDoc) {
        connect(m_trackedDoc, &KTextEditor::Document::textChanged, this, &MarkdownPreviewPluginView::onDocumentTextChanged);
        connect(m_trackedDoc, &KTextEditor::Document::highlightingModeChanged, this, &MarkdownPreviewPluginView::onDocumentMetaChanged);
        connect(m_trackedDoc, &KTextEditor::Document::documentUrlChanged, this, &MarkdownPreviewPluginView::onDocumentMetaChanged);
        connect(m_trackedDoc, &QObject::destroyed, this, [this]() {
            m_trackedDoc = nullptr;
            m_pinned = false;
            onActiveViewChanged(m_mainWindow->activeView());
        });
    }

    updateMarkdownContext();
}

void MarkdownPreviewPluginView::updateMarkdownContext()
{
    const bool showContext = m_trackedDoc && isMarkdownDocument(m_trackedDoc);

    if (showContext) {
        updateFloatingButton();
        if (m_previewOpen) {
            ensureToolView();
            renderNow(true);
        }
    } else {
        updateFloatingButton();
        if (!m_pinned) {
            destroyToolView();
        }
    }
}

void MarkdownPreviewPluginView::updateFloatingButton()
{
    KTextEditor::Document *activeDoc = m_activeView ? m_activeView->document() : nullptr;
    const bool activeIsMarkdown = activeDoc && isMarkdownDocument(activeDoc);

    if (!m_activeView || !activeIsMarkdown) {
        if (m_floatingButton) {
            m_floatingButton->hide();
        }
        return;
    }

    if (!m_floatingButton) {
        const QIcon icon = QIcon::fromTheme(QStringLiteral("text-markdown"), QIcon::fromTheme(QStringLiteral("view-preview")));
        m_floatingButton = new QPushButton(icon, i18n("Preview Markdown"), m_activeView);
        m_floatingButton->setCheckable(true);
        m_floatingButton->setFocusPolicy(Qt::NoFocus);
        m_floatingButton->setCursor(Qt::PointingHandCursor);
        m_floatingButton->setToolTip(i18n("Show or hide the Markdown preview panel"));
        connect(m_floatingButton, &QPushButton::toggled, this, &MarkdownPreviewPluginView::onFloatingPreviewToggled);
    }

    {
        const QSignalBlocker blocker(m_floatingButton);
        m_floatingButton->setChecked(m_previewOpen);
    }

    const KSyntaxHighlighting::Theme theme = m_activeView->theme();
    const RenderPalette pal = MarkdownRenderer::buildPalette(theme, QApplication::palette());

    QColor bg = pal.codeBackground;
    bg.setAlpha(232);
    QColor hoverBg = pal.tableHeaderBackground;
    hoverBg.setAlpha(245);
    QColor checkedBg = pal.linkColor;
    checkedBg.setAlpha(pal.isDark ? 55 : 40);

    m_floatingButton->setStyleSheet(
        QStringLiteral(
            "QPushButton {"
            "  background-color: %1;"
            "  color: %2;"
            "  border: 1px solid %3;"
            "  border-radius: 6px;"
            "  padding: 4px 10px;"
            "  font-size: 11px;"
            "  font-weight: 600;"
            "}"
            "QPushButton:hover {"
            "  background-color: %4;"
            "  border-color: %5;"
            "}"
            "QPushButton:checked {"
            "  background-color: %6;"
            "  border-color: %5;"
            "}")
            .arg(bg.name(QColor::HexArgb),
                 pal.foreground.name(QColor::HexRgb),
                 pal.borderColor.name(QColor::HexRgb),
                 hoverBg.name(QColor::HexArgb),
                 pal.linkColor.name(QColor::HexRgb),
                 checkedBg.name(QColor::HexArgb)));

    m_floatingButton->adjustSize();
    positionFloatingButton();
    m_floatingButton->show();
    m_floatingButton->raise();
}

void MarkdownPreviewPluginView::positionFloatingButton()
{
    if (!m_floatingButton || !m_activeView) {
        return;
    }
    const QRect area = m_activeView->textAreaRect();
    if (!area.isValid() || area.width() <= 0) {
        return;
    }
    const QSize btnSize = m_floatingButton->sizeHint();
    m_floatingButton->resize(btnSize);

    constexpr int margin = 10;
    const int x = qMax(area.left() + margin, area.right() - btnSize.width() - margin);
    const int y = area.top() + margin;
    m_floatingButton->move(x, y);
    m_floatingButton->raise();
}

void MarkdownPreviewPluginView::onFloatingPreviewToggled(bool checked)
{
    m_previewOpen = checked;
    if (checked) {
        ensureToolView();
        if (m_toolView) {
            m_mainWindow->showToolView(m_toolView);
            hideSidebarTab();
            renderNow(true);
        }
    } else {
        destroyToolView();
    }
}

void MarkdownPreviewPluginView::onDocumentTextChanged()
{
    scheduleRender();
}

void MarkdownPreviewPluginView::onDocumentMetaChanged()
{
    updateMarkdownContext();
}

void MarkdownPreviewPluginView::onViewConfigChanged()
{
    updateFloatingButton();
    renderNow(true);
}

void MarkdownPreviewPluginView::onPinToggled(bool checked)
{
    m_pinned = checked;
    if (!checked) {
        onActiveViewChanged(m_mainWindow->activeView());
    }
}

void MarkdownPreviewPluginView::onSyncScrollToggled(bool checked)
{
    m_syncScroll = checked;
    if (checked) {
        syncPreviewScrollToEditor();
    }
}

void MarkdownPreviewPluginView::onZoomIn()
{
    m_zoomOffset = qMin(12, m_zoomOffset + 1);
    renderNow(true);
}

void MarkdownPreviewPluginView::onZoomOut()
{
    m_zoomOffset = qMax(-5, m_zoomOffset - 1);
    renderNow(true);
}

void MarkdownPreviewPluginView::scheduleRender()
{
    m_dirty = true;
    if (!m_toolView || !m_toolView->isVisible()) {
        return;
    }
    m_debounceTimer.start();
}

void MarkdownPreviewPluginView::applyBrowserTheme(const RenderPalette &pal)
{
    if (!m_browser) {
        return;
    }
    QPalette p = QApplication::palette();
    p.setColor(QPalette::Base, pal.background);
    p.setColor(QPalette::Window, pal.background);
    p.setColor(QPalette::Text, pal.foreground);
    p.setColor(QPalette::WindowText, pal.foreground);
    p.setColor(QPalette::Link, pal.linkColor);
    m_browser->setPalette(p);
    if (m_browser->viewport()) {
        m_browser->viewport()->setPalette(p);
        m_browser->viewport()->setAutoFillBackground(true);
    }
}

void MarkdownPreviewPluginView::renderNow(bool force)
{
    if (!m_browser || !m_trackedDoc || !isMarkdownDocument(m_trackedDoc)) {
        return;
    }

    const QString docName = m_trackedDoc->documentName().isEmpty()
        ? i18n("Untitled")
        : m_trackedDoc->documentName();
    if (m_statusLabel) {
        m_statusLabel->setText(docName);
        m_statusLabel->setToolTip(m_trackedDoc->url().toDisplayString());
    }
    if (m_exportAction) {
        m_exportAction->setEnabled(true);
    }

    if (!m_toolView || !m_toolView->isVisible()) {
        m_dirty = true;
        return;
    }

    const KSyntaxHighlighting::Theme theme = m_trackedView ? m_trackedView->theme() : KSyntaxHighlighting::Theme();
    const QString themeName = theme.isValid() ? theme.name() : QString();
    if (!force && !m_dirty && themeName == m_lastRenderedTheme && m_zoomOffset == m_lastZoomOffset) {
        return;
    }

    QScrollBar *sb = m_browser->verticalScrollBar();
    const qreal oldRatio = (sb && sb->maximum() > 0)
        ? static_cast<qreal>(sb->value()) / sb->maximum()
        : 0.0;

    RenderOptions opts;
    opts.theme = theme;
    opts.fallbackPalette = QApplication::palette();
    opts.uiFont = QApplication::font();
    opts.monoFont = m_trackedView
        ? m_trackedView->configValue(QStringLiteral("font")).value<QFont>()
        : QFontDatabase::systemFont(QFontDatabase::FixedFont);
    opts.zoomOffset = m_zoomOffset;
    if (m_trackedDoc->url().isValid()) {
        opts.baseUrl = m_trackedDoc->url().adjusted(QUrl::RemoveFilename);
    }

    const RenderPalette pal = MarkdownRenderer::buildPalette(opts.theme, opts.fallbackPalette);
    applyBrowserTheme(pal);

    auto *newDoc = new QTextDocument(m_browser);
    m_renderer.renderInto(newDoc, m_trackedDoc->text(), opts);

    m_syncingScroll = true;
    QPointer<QTextDocument> prevOwned = m_ownedDoc;
    m_ownedDoc = newDoc;
    m_browser->setDocument(newDoc);
    if (prevOwned) {
        prevOwned->deleteLater();
    }
    m_syncingScroll = false;

    m_dirty = false;
    m_lastRenderedTheme = themeName;
    m_lastZoomOffset = m_zoomOffset;

    if (m_syncAction && m_syncAction->isChecked() && m_trackedView && m_trackedView->document() == m_trackedDoc) {
        syncPreviewScrollToEditor();
    } else if (sb && sb->maximum() > 0) {
        m_syncingScroll = true;
        sb->setValue(qRound(oldRatio * sb->maximum()));
        m_syncingScroll = false;
    }
}

void MarkdownPreviewPluginView::onEditorScrolled()
{
    if (!m_syncAction || !m_syncAction->isChecked()) {
        return;
    }
    syncPreviewScrollToEditor();
}

void MarkdownPreviewPluginView::syncPreviewScrollToEditor()
{
    if (m_syncingScroll || !m_browser || !m_trackedView || !m_trackedDoc) {
        return;
    }
    if (m_trackedView->document() != m_trackedDoc || !m_toolView || !m_toolView->isVisible()) {
        return;
    }

    const int totalLines = qMax(1, m_trackedDoc->lines());
    const int firstLine = qMax(0, m_trackedView->firstDisplayedLine());
    const int lastLine = qMax(firstLine, m_trackedView->lastDisplayedLine());
    const int visibleLines = qMax(1, lastLine - firstLine + 1);
    const int maxFirstLine = qMax(1, totalLines - visibleLines);
    const qreal ratio = qBound(0.0, static_cast<qreal>(firstLine) / maxFirstLine, 1.0);

    QScrollBar *sb = m_browser->verticalScrollBar();
    if (!sb) {
        return;
    }
    m_syncingScroll = true;
    sb->setValue(qRound(ratio * sb->maximum()));
    m_syncingScroll = false;
}

void MarkdownPreviewPluginView::onPreviewScrolled()
{
    if (m_syncingScroll || !m_syncAction || !m_syncAction->isChecked()) {
        return;
    }
    if (!m_browser || !m_trackedView || !m_trackedDoc || m_trackedView->document() != m_trackedDoc) {
        return;
    }

    QScrollBar *sb = m_browser->verticalScrollBar();
    if (!sb || sb->maximum() <= 0) {
        return;
    }

    const qreal ratio = qBound(0.0, static_cast<qreal>(sb->value()) / sb->maximum(), 1.0);
    const int totalLines = qMax(1, m_trackedDoc->lines());
    const int visibleLines = qMax(1, m_trackedView->lastDisplayedLine() - m_trackedView->firstDisplayedLine() + 1);
    const int maxFirstLine = qMax(1, totalLines - visibleLines);
    const int targetLine = qBound(0, qRound(ratio * maxFirstLine), totalLines - 1);

    m_syncingScroll = true;
    m_trackedView->setScrollPosition(KTextEditor::Cursor(targetLine, 0));
    m_syncingScroll = false;
}

void MarkdownPreviewPluginView::onAnchorClicked(const QUrl &url)
{
    if (!url.isValid()) {
        return;
    }
    if (url.scheme().isEmpty() && url.path().isEmpty() && !url.fragment().isEmpty()) {
        m_browser->scrollToAnchor(url.fragment());
        return;
    }

    QUrl resolved = url;
    if (resolved.isRelative() && m_trackedDoc && m_trackedDoc->url().isValid()) {
        resolved = m_trackedDoc->url().resolved(url);
    }

    if (resolved.isLocalFile()) {
        const QString lower = resolved.toLocalFile().toLower();
        if (lower.endsWith(QStringLiteral(".md"))
            || lower.endsWith(QStringLiteral(".markdown"))
            || lower.endsWith(QStringLiteral(".mkd"))) {
            m_mainWindow->openUrl(resolved);
            return;
        }
    }

    QDesktopServices::openUrl(resolved);
}

void MarkdownPreviewPluginView::onExportHtml()
{
    if (!m_trackedDoc || !isMarkdownDocument(m_trackedDoc)) {
        return;
    }

    QString suggested = QStringLiteral("preview.html");
    if (m_trackedDoc->url().isLocalFile()) {
        const QFileInfo fi(m_trackedDoc->url().toLocalFile());
        suggested = fi.absolutePath() + QStringLiteral("/") + fi.completeBaseName() + QStringLiteral(".html");
    }

    const QString outPath = QFileDialog::getSaveFileName(
        m_toolView,
        i18n("Export Markdown as HTML"),
        suggested,
        i18n("HTML Files (*.html *.htm)"));
    if (outPath.isEmpty()) {
        return;
    }

    RenderOptions opts;
    opts.theme = m_trackedView ? m_trackedView->theme() : KSyntaxHighlighting::Theme();
    opts.fallbackPalette = QApplication::palette();
    opts.uiFont = QApplication::font();
    opts.monoFont = m_trackedView
        ? m_trackedView->configValue(QStringLiteral("font")).value<QFont>()
        : QFontDatabase::systemFont(QFontDatabase::FixedFont);
    opts.zoomOffset = m_zoomOffset;
    if (m_trackedDoc->url().isValid()) {
        opts.baseUrl = m_trackedDoc->url().adjusted(QUrl::RemoveFilename);
    }

    QFile file(outPath);
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        QTextStream out(&file);
        out << m_renderer.exportHtml(m_trackedDoc->text(), opts);
    }
}

} // namespace KateMarkdown

K_PLUGIN_CLASS_WITH_JSON(KateMarkdown::MarkdownPreviewPlugin, "katemarkdownpreview.json")

#include "markdownpreviewplugin.moc"
