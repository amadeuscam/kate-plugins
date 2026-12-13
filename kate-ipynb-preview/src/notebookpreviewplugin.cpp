/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "notebookpreviewplugin.h"

#include <KLocalizedString>
#include <KPluginFactory>
#include <KTextEditor/Document>
#include <KTextEditor/MainWindow>
#include <KTextEditor/View>

#include <QApplication>
#include <QEvent>
#include <QFontDatabase>
#include <QIcon>
#include <QPushButton>
#include <QTimer>

namespace KateNotebook
{

NotebookPreviewPlugin::NotebookPreviewPlugin(QObject *parent, const QVariantList &args)
    : KTextEditor::Plugin(parent)
{
    Q_UNUSED(args);
}

QObject *NotebookPreviewPlugin::createView(KTextEditor::MainWindow *mainWindow)
{
    return new NotebookPreviewPluginView(this, mainWindow);
}

NotebookPreviewPluginView::NotebookPreviewPluginView(NotebookPreviewPlugin *plugin, KTextEditor::MainWindow *mainWindow)
    : QObject(mainWindow)
    , m_plugin(plugin)
    , m_mainWindow(mainWindow)
{
    connect(m_mainWindow, &KTextEditor::MainWindow::viewChanged, this, &NotebookPreviewPluginView::onActiveViewChanged);
    connect(m_mainWindow, &KTextEditor::MainWindow::widgetRemoved, this, &NotebookPreviewPluginView::onWidgetRemoved);

    if (KTextEditor::View *v = m_mainWindow->activeView()) {
        onActiveViewChanged(v);
    }
}

NotebookPreviewPluginView::~NotebookPreviewPluginView()
{
    if (m_activeView) {
        m_activeView->removeEventFilter(this);
    }
    if (m_floatingButton) {
        delete m_floatingButton;
    }
    const auto widgets = m_notebooks.values();
    m_notebooks.clear();
    for (const QPointer<NotebookWidget> &w : widgets) {
        if (w) {
            m_mainWindow->removeWidget(w);
        }
    }
}

bool NotebookPreviewPluginView::isNotebookDocument(KTextEditor::Document *doc)
{
    if (!doc) {
        return false;
    }
    if (doc->mimeType().contains(QStringLiteral("x-ipynb"), Qt::CaseInsensitive)) {
        return true;
    }
    return doc->url().fileName().toLower().endsWith(QStringLiteral(".ipynb"));
}

bool NotebookPreviewPluginView::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_activeView) {
        if (event->type() == QEvent::Resize
            || event->type() == QEvent::Show
            || event->type() == QEvent::LayoutRequest) {
            positionFloatingButton();
        }
    }
    return QObject::eventFilter(watched, event);
}

void NotebookPreviewPluginView::onActiveViewChanged(KTextEditor::View *view)
{
    if (m_activeView != view) {
        if (m_activeView) {
            m_activeView->removeEventFilter(this);
            disconnect(m_activeView, &KTextEditor::View::configChanged, this, nullptr);
        }
        if (m_floatingButton) {
            delete m_floatingButton;
            m_floatingButton = nullptr;
        }
        m_activeView = view;
        if (m_activeView) {
            m_activeView->installEventFilter(this);
            connect(m_activeView, &KTextEditor::View::configChanged, this, [this]() {
                if (!m_activeView) {
                    return;
                }
                updateFloatingButton();
                if (auto nb = m_notebooks.value(m_activeView->document())) {
                    const QFont mono = m_activeView->configValue(QStringLiteral("font")).value<QFont>();
                    nb->applyAppearance(m_activeView->theme(), mono);
                }
            });
        }
    }

    if (!view || !isNotebookDocument(view->document())) {
        updateFloatingButton();
        return;
    }

    KTextEditor::Document *doc = view->document();
    connect(doc, &KTextEditor::Document::documentUrlChanged, this, [this, doc]() {
        if (isNotebookDocument(doc) && !m_jsonModeDocs.contains(doc)) {
            openVisualNotebook(doc, m_activeView);
        }
    }, Qt::UniqueConnection);

    if (m_jsonModeDocs.contains(doc)) {
        updateFloatingButton();
        return;
    }

    QPointer<KTextEditor::Document> docPtr(doc);
    QPointer<KTextEditor::View> viewPtr(view);
    QTimer::singleShot(0, this, [this, docPtr, viewPtr]() {
        if (docPtr && !m_jsonModeDocs.contains(docPtr)) {
            openVisualNotebook(docPtr, viewPtr);
        }
    });
}

void NotebookPreviewPluginView::openVisualNotebook(KTextEditor::Document *doc, KTextEditor::View *sourceView)
{
    if (!doc || !isNotebookDocument(doc)) {
        return;
    }

    QPointer<NotebookWidget> nb = m_notebooks.value(doc);
    if (!nb) {
        nb = new NotebookWidget(doc, m_plugin->repository());
        m_notebooks.insert(doc, nb);

        if (sourceView) {
            const QFont mono = sourceView->configValue(QStringLiteral("font")).value<QFont>();
            nb->applyAppearance(sourceView->theme(), mono);
        }

        connect(nb, &NotebookWidget::viewJsonRequested, this, [this, doc]() {
            if (!doc) {
                return;
            }
            m_jsonModeDocs.insert(doc);
            m_mainWindow->activateView(doc);
        });

        connect(doc, &QObject::destroyed, this, [this, doc]() {
            m_jsonModeDocs.remove(doc);
            if (auto w = m_notebooks.take(doc)) {
                m_mainWindow->removeWidget(w);
            }
        });

        if (!m_mainWindow->addWidget(nb)) {
            nb->deleteLater();
            m_notebooks.remove(doc);
            return;
        }
    } else if (sourceView) {
        const QFont mono = sourceView->configValue(QStringLiteral("font")).value<QFont>();
        nb->applyAppearance(sourceView->theme(), mono);
    }

    if (m_mainWindow->activeWidget() != nb) {
        m_mainWindow->activateWidget(nb);
    }
}

void NotebookPreviewPluginView::onWidgetRemoved(QWidget *widget)
{
    for (auto it = m_notebooks.begin(); it != m_notebooks.end(); ++it) {
        if (it.value() == widget) {
            KTextEditor::Document *doc = it.key();
            m_notebooks.erase(it);
            if (doc) {
                m_jsonModeDocs.insert(doc);
            }
            break;
        }
    }
}

void NotebookPreviewPluginView::updateFloatingButton()
{
    KTextEditor::Document *activeDoc = m_activeView ? m_activeView->document() : nullptr;
    const bool showBtn = activeDoc && isNotebookDocument(activeDoc);

    if (!m_activeView || !showBtn) {
        if (m_floatingButton) {
            m_floatingButton->hide();
        }
        return;
    }

    if (!m_floatingButton) {
        const QIcon icon = QIcon::fromTheme(QStringLiteral("application-x-ipynb+json"),
                                            QIcon::fromTheme(QStringLiteral("text-x-python")));
        m_floatingButton = new QPushButton(icon, i18n("Visual Notebook"), m_activeView);
        m_floatingButton->setFocusPolicy(Qt::NoFocus);
        m_floatingButton->setCursor(Qt::PointingHandCursor);
        m_floatingButton->setToolTip(i18n("Switch to visual Jupyter Notebook view"));
        connect(m_floatingButton, &QPushButton::clicked, this, [this]() {
            if (!m_activeView || !m_activeView->document()) {
                return;
            }
            KTextEditor::Document *doc = m_activeView->document();
            m_jsonModeDocs.remove(doc);
            openVisualNotebook(doc, m_activeView);
        });
    }

    const RenderPalette pal = MarkdownRenderer::buildPalette(m_activeView->theme(), QApplication::palette());
    QColor bg = pal.codeBackground;
    bg.setAlpha(232);
    QColor hoverBg = pal.tableHeaderBackground;
    hoverBg.setAlpha(245);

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
            "}")
            .arg(bg.name(QColor::HexArgb),
                 pal.foreground.name(QColor::HexRgb),
                 pal.borderColor.name(QColor::HexRgb),
                 hoverBg.name(QColor::HexArgb),
                 pal.linkColor.name(QColor::HexRgb)));

    m_floatingButton->adjustSize();
    positionFloatingButton();
    m_floatingButton->show();
    m_floatingButton->raise();
    QTimer::singleShot(0, this, &NotebookPreviewPluginView::positionFloatingButton);
}

void NotebookPreviewPluginView::positionFloatingButton()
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

} // namespace KateNotebook

K_PLUGIN_CLASS_WITH_JSON(KateNotebook::NotebookPreviewPlugin, "kateipynbpreview.json")

#include "notebookpreviewplugin.moc"
