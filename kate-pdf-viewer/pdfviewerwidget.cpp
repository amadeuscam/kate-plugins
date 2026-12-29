#include "pdfviewerwidget.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QThread>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>
#include <cmath>

namespace {
constexpr int kPageGapPx = 18;
constexpr int kCanvasPadPx = 22;
constexpr double kBaseDpi = 96.0;
constexpr double kPdfPointsPerInch = 72.0;

QString renderCacheKey(quint64 gen, int page, int dpiKey, int rot, bool dark)
{
    return QStringLiteral("%1:%2:%3:%4:%5").arg(gen).arg(page).arg(dpiKey).arg(rot).arg(dark ? 1 : 0);
}

QSizeF rotatedPageSizePts(const QSizeF &pts, int rotDeg)
{
    const int r = ((rotDeg % 360) + 360) % 360;
    if (r == 90 || r == 270) {
        return QSizeF(pts.height(), pts.width());
    }
    return pts;
}

QString formatFileSize(qint64 bytes)
{
    if (bytes < 1024) {
        return QStringLiteral("%1 B").arg(bytes);
    }
    if (bytes < 1024 * 1024) {
        return QStringLiteral("%1 KB").arg(static_cast<double>(bytes) / 1024.0, 0, 'f', 1);
    }
    return QStringLiteral("%1 MB").arg(static_cast<double>(bytes) / (1024.0 * 1024.0), 0, 'f', 2);
}

} // namespace

class PdfCanvasWidget : public QWidget {
public:
    explicit PdfCanvasWidget(PdfViewerWidget *owner)
        : QWidget(owner)
        , m_owner(owner)
    {
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        setContextMenuPolicy(Qt::CustomContextMenu);
        connect(this, &QWidget::customContextMenuRequested, this, [this](const QPoint &pt) {
            QMenu menu(this);
            if (hasSelection()) {
                menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy")), QStringLiteral("Copy Selected Text"), this, [this]() {
                    m_owner->copySelectionOrPage();
                });
            }
            menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy")), QStringLiteral("Copy Current Page Text"), this, [this]() {
                const QString txt = m_owner->currentPageText();
                if (!txt.isEmpty()) {
                    QApplication::clipboard()->setText(txt);
                    m_owner->showStatusNotice(QStringLiteral("Copied page text"));
                }
            });
            menu.addSeparator();
            menu.addAction(QIcon::fromTheme(QStringLiteral("zoom-fit-width")), QStringLiteral("Fit Width"), this, [this]() {
                m_owner->setFitMode(PdfViewerWidget::FitMode::FitWidth);
            });
            menu.addAction(QIcon::fromTheme(QStringLiteral("zoom-fit-best")), QStringLiteral("Fit Page"), this, [this]() {
                m_owner->setFitMode(PdfViewerWidget::FitMode::FitPage);
            });
            menu.addAction(QIcon::fromTheme(QStringLiteral("object-rotate-right")), QStringLiteral("Rotate 90° Right"), this, [this]() {
                m_owner->rotateBy(90);
            });
            menu.addAction(QIcon::fromTheme(QStringLiteral("view-refresh")), QStringLiteral("Reload PDF"), this, [this]() {
                m_owner->reload();
            });
            menu.exec(mapToGlobal(pt));
        });
    }

    void setPageRects(const QList<QRectF> &rects, const QSize &totalSize)
    {
        m_pageRects = rects;
        m_selPage = -1;
        m_selRectPx = QRectF();
        resize(totalSize);
        setMinimumSize(totalSize);
        update();
    }

    const QList<QRectF> &pageRects() const { return m_pageRects; }

    bool hasSelection() const { return m_selPage >= 0 && m_selRectPx.width() > 3.0 && m_selRectPx.height() > 3.0; }
    int selectionPage() const { return m_selPage; }
    QRectF selectionRectPx() const { return m_selRectPx; }

    void clearSelection()
    {
        if (m_selPage >= 0) {
            m_selPage = -1;
            m_selRectPx = QRectF();
            update();
        }
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        QPainter p(this);
        p.fillRect(event->rect(), m_owner->m_canvasBg);

        if (m_pageRects.isEmpty()) {
            p.setPen(m_owner->m_fgCol);
            const QString msg = !m_owner->m_meta.error.isEmpty()
                ? m_owner->m_meta.error
                : QStringLiteral("Loading PDF…");
            p.drawText(rect(), Qt::AlignCenter | Qt::TextWordWrap, msg);
            return;
        }

        const QRect exposed = event->rect();
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);

        for (int i = 0; i < m_pageRects.size(); ++i) {
            const QRectF pr = m_pageRects.at(i);
            if (!pr.toAlignedRect().intersects(exposed.adjusted(-24, -24, 24, 24))) {
                continue;
            }

            // Soft drop shadow
            p.fillRect(pr.translated(0, 3).adjusted(-2, -1, 2, 3), QColor(0, 0, 0, 58));

            bool exact = false;
            const QPixmap pm = m_owner->cachedPixmapForPage(i, &exact);
            if (!pm.isNull()) {
                p.drawPixmap(pr, pm, QRectF(0, 0, pm.width(), pm.height()));
            } else {
                p.fillRect(pr, m_owner->m_darkMode ? QColor(QStringLiteral("#1b212c")) : Qt::white);
                p.setPen(m_owner->m_darkMode ? QColor(QStringLiteral("#64748b")) : QColor(QStringLiteral("#94a3b8")));
                p.drawText(pr, Qt::AlignCenter, QStringLiteral("Page %1").arg(i + 1));
            }

            // Subtle page border
            p.setPen(QPen(m_owner->m_borderCol, 1.0));
            p.setBrush(Qt::NoBrush);
            p.drawRect(pr.adjusted(-0.5, -0.5, 0.5, 0.5));

            // Search match highlights
            for (int mIdx = 0; mIdx < m_owner->m_matches.size(); ++mIdx) {
                const PdfSearchMatch &match = m_owner->m_matches.at(mIdx);
                if (match.pageIndex != i) {
                    continue;
                }
                const bool active = (mIdx == m_owner->m_activeMatch);
                const QColor fill = active ? QColor(255, 160, 0, 125) : QColor(255, 224, 70, 92);
                const QColor stroke = active ? QColor(255, 120, 0, 220) : QColor(235, 185, 0, 160);
                p.setBrush(fill);
                p.setPen(QPen(stroke, active ? 1.5 : 1.0));
                for (const QRectF &rPts : match.rectsPts) {
                    const QRectF hr = m_owner->pdfRectToPagePixels(i, rPts, pr);
                    if (hr.isValid()) {
                        p.drawRoundedRect(hr.adjusted(-1.5, -1.0, 1.5, 1.0), 2.0, 2.0);
                    }
                }
            }

            // Drag text selection highlight
            if (m_selPage == i && hasSelection() && i < m_owner->m_pageTexts.size()) {
                const QRectF selPts = m_owner->pagePixelsToPdfRect(i, m_selRectPx, pr);
                const auto &words = m_owner->m_pageTexts.at(i).words;
                bool drewWord = false;
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(79, 193, 255, 88));
                for (const PdfWordBox &wb : words) {
                    if (wb.rectPts.intersects(selPts)) {
                        const QRectF wr = m_owner->pdfRectToPagePixels(i, wb.rectPts, pr);
                        p.drawRoundedRect(wr.adjusted(-1.0, -0.5, 1.0, 0.5), 2.0, 2.0);
                        drewWord = true;
                    }
                }
                if (!drewWord) {
                    p.setPen(QPen(QColor(79, 193, 255, 180), 1.0, Qt::DashLine));
                    p.setBrush(QColor(79, 193, 255, 36));
                    p.drawRect(m_selRectPx);
                }
            }
        }
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton) {
            const QPointF pt = event->position();
            int hitPage = -1;
            for (int i = 0; i < m_pageRects.size(); ++i) {
                if (m_pageRects.at(i).contains(pt)) {
                    hitPage = i;
                    break;
                }
            }
            m_dragging = (hitPage >= 0);
            m_selPage = hitPage;
            m_dragStart = pt;
            m_selRectPx = QRectF();
            update();
        }
        QWidget::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (m_dragging && m_selPage >= 0 && m_selPage < m_pageRects.size()) {
            const QRectF pr = m_pageRects.at(m_selPage);
            const QPointF clamped(qBound(pr.left(), event->position().x(), pr.right()),
                                  qBound(pr.top(), event->position().y(), pr.bottom()));
            m_selRectPx = QRectF(m_dragStart, clamped).normalized();
            update();
        }
        QWidget::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton) {
            m_dragging = false;
            if (!hasSelection()) {
                m_selPage = -1;
                m_selRectPx = QRectF();
            }
            update();
        }
        QWidget::mouseReleaseEvent(event);
    }

private:
    PdfViewerWidget *m_owner = nullptr;
    QList<QRectF> m_pageRects;
    bool m_dragging = false;
    int m_selPage = -1;
    QPointF m_dragStart;
    QRectF m_selRectPx;
};

PdfViewerWidget::PdfViewerWidget(const QString &filePath, QWidget *parent)
    : QWidget(parent)
    , m_filePath(filePath)
{
    m_pool.setMaxThreadCount(qBound(2, QThread::idealThreadCount() / 2, 4));
    m_pageCache.setMaxCost(28); // Keep up to 28 rendered pages in memory

    setWindowIcon(QIcon::fromTheme(QStringLiteral("application-pdf")));
    setWindowTitle(QFileInfo(filePath).fileName());

    setupUi();

    m_reloadDebounce.setSingleShot(true);
    m_reloadDebounce.setInterval(300);
    connect(&m_reloadDebounce, &QTimer::timeout, this, [this]() {
        if (QFileInfo::exists(m_filePath)) {
            watchFile(m_filePath);
            loadFile(m_filePath, true);
        }
    });

    m_scrollDebounce.setSingleShot(true);
    m_scrollDebounce.setInterval(45);
    connect(&m_scrollDebounce, &QTimer::timeout, this, [this]() {
        updateCurrentPageFromScroll();
        requestVisiblePages();
    });

    m_statusClearTimer.setSingleShot(true);
    m_statusClearTimer.setInterval(3000);
    connect(&m_statusClearTimer, &QTimer::timeout, this, [this]() {
        if (m_lblStatus) {
            m_lblStatus->clear();
        }
    });

    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this](const QString &) { m_reloadDebounce.start(); });
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this](const QString &) {
        if (QFileInfo::exists(m_filePath) && !m_watcher.files().contains(m_filePath)) {
            m_reloadDebounce.start();
        }
    });

    applyStylesheet(m_canvasBg, m_panelBg, m_borderCol, m_fgCol, m_accentCol);

    if (!filePath.isEmpty()) {
        loadFile(filePath, false);
    }
}

PdfViewerWidget::~PdfViewerWidget()
{
    ++m_generation; // Cancel any pending UI updates from worker tasks
    m_reloadDebounce.stop();
    m_scrollDebounce.stop();
    m_pool.waitForDone(2000);
}

void PdfViewerWidget::setupUi()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ── Top Toolbar ──────────────────────────────────────────────────────────
    m_toolbar = new QWidget(this);
    m_toolbar->setObjectName(QStringLiteral("PdfToolbar"));
    auto *tb = new QHBoxLayout(m_toolbar);
    tb->setContentsMargins(8, 5, 8, 5);
    tb->setSpacing(4);

    auto makeBtn = [this](const QString &iconName, const QString &fallbackText, const QString &tip, bool checkable = false) {
        auto *b = new QToolButton(m_toolbar);
        const QIcon ic = QIcon::fromTheme(iconName);
        if (!ic.isNull()) {
            b->setIcon(ic);
        } else {
            b->setText(fallbackText);
        }
        b->setToolTip(tip);
        b->setCheckable(checkable);
        b->setAutoRaise(true);
        b->setFixedHeight(26);
        b->setMinimumWidth(26);
        return b;
    };

    m_btnThumbs = makeBtn(QStringLiteral("view-sidetree"), QStringLiteral("☰"), QStringLiteral("Toggle thumbnails sidebar"), true);
    connect(m_btnThumbs, &QToolButton::toggled, this, [this](bool on) {
        m_thumbList->setVisible(on);
        if (on) {
            requestVisibleThumbnails();
        }
    });
    tb->addWidget(m_btnThumbs);

    tb->addSpacing(4);
    m_btnPrev = makeBtn(QStringLiteral("go-previous"), QStringLiteral("◀"), QStringLiteral("Previous page"));
    connect(m_btnPrev, &QToolButton::clicked, this, [this]() { goToPage(m_currentPage - 1); });
    tb->addWidget(m_btnPrev);

    m_spinPage = new QSpinBox(m_toolbar);
    m_spinPage->setRange(1, 1);
    m_spinPage->setAlignment(Qt::AlignCenter);
    m_spinPage->setFixedWidth(56);
    m_spinPage->setButtonSymbols(QAbstractSpinBox::NoButtons);
    m_spinPage->setToolTip(QStringLiteral("Jump to page"));
    connect(m_spinPage, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int val) {
        goToPage(val - 1);
    });
    tb->addWidget(m_spinPage);

    m_lblPageCount = new QLabel(QStringLiteral("/ 0"), m_toolbar);
    tb->addWidget(m_lblPageCount);

    m_btnNext = makeBtn(QStringLiteral("go-next"), QStringLiteral("▶"), QStringLiteral("Next page"));
    connect(m_btnNext, &QToolButton::clicked, this, [this]() { goToPage(m_currentPage + 1); });
    tb->addWidget(m_btnNext);

    tb->addSpacing(8);
    m_btnZoomOut = makeBtn(QStringLiteral("zoom-out"), QStringLiteral("−"), QStringLiteral("Zoom out (Ctrl+-)"));
    connect(m_btnZoomOut, &QToolButton::clicked, this, [this]() { setZoom(m_zoom / 1.18, FitMode::Custom); });
    tb->addWidget(m_btnZoomOut);

    m_zoomCombo = new QComboBox(m_toolbar);
    m_zoomCombo->setEditable(false);
    m_zoomCombo->setFixedWidth(96);
    m_zoomCombo->addItem(QStringLiteral("Fit Width"), -1.0);
    m_zoomCombo->addItem(QStringLiteral("Fit Page"), -2.0);
    for (int pct : {50, 75, 100, 125, 150, 175, 200, 250, 300}) {
        m_zoomCombo->addItem(QStringLiteral("%1%").arg(pct), static_cast<double>(pct) / 100.0);
    }
    connect(m_zoomCombo, QOverload<int>::of(&QComboBox::activated), this, [this](int idx) {
        const double val = m_zoomCombo->itemData(idx).toDouble();
        if (val == -1.0) {
            setFitMode(FitMode::FitWidth);
        } else if (val == -2.0) {
            setFitMode(FitMode::FitPage);
        } else if (val > 0.0) {
            setZoom(val, FitMode::Custom);
        }
    });
    tb->addWidget(m_zoomCombo);

    m_btnZoomIn = makeBtn(QStringLiteral("zoom-in"), QStringLiteral("+"), QStringLiteral("Zoom in (Ctrl++)"));
    connect(m_btnZoomIn, &QToolButton::clicked, this, [this]() { setZoom(m_zoom * 1.18, FitMode::Custom); });
    tb->addWidget(m_btnZoomIn);

    m_btnFitWidth = makeBtn(QStringLiteral("zoom-fit-width"), QStringLiteral("↔"), QStringLiteral("Fit width"), true);
    m_btnFitWidth->setChecked(true);
    connect(m_btnFitWidth, &QToolButton::clicked, this, [this]() { setFitMode(FitMode::FitWidth); });
    tb->addWidget(m_btnFitWidth);

    m_btnFitPage = makeBtn(QStringLiteral("zoom-fit-best"), QStringLiteral("⊡"), QStringLiteral("Fit page"), true);
    connect(m_btnFitPage, &QToolButton::clicked, this, [this]() { setFitMode(FitMode::FitPage); });
    tb->addWidget(m_btnFitPage);

    tb->addSpacing(8);
    m_btnRotLeft = makeBtn(QStringLiteral("object-rotate-left"), QStringLiteral("↺"), QStringLiteral("Rotate 90° counter-clockwise"));
    connect(m_btnRotLeft, &QToolButton::clicked, this, [this]() { rotateBy(-90); });
    tb->addWidget(m_btnRotLeft);

    m_btnRotRight = makeBtn(QStringLiteral("object-rotate-right"), QStringLiteral("↻"), QStringLiteral("Rotate 90° clockwise"));
    connect(m_btnRotRight, &QToolButton::clicked, this, [this]() { rotateBy(90); });
    tb->addWidget(m_btnRotRight);

    m_btnDark = makeBtn(QStringLiteral("weather-clear-night"), QStringLiteral("☾"), QStringLiteral("Dark reading mode (invert page colors)"), true);
    connect(m_btnDark, &QToolButton::toggled, this, &PdfViewerWidget::setDarkMode);
    tb->addWidget(m_btnDark);

    tb->addSpacing(8);
    m_btnSearch = makeBtn(QStringLiteral("edit-find"), QStringLiteral("🔍"), QStringLiteral("Find in PDF (Ctrl+F)"), true);
    connect(m_btnSearch, &QToolButton::toggled, this, [this](bool on) {
        m_searchBar->setVisible(on);
        if (on) {
            m_searchEdit->setFocus();
            m_searchEdit->selectAll();
        } else {
            setSearchQuery(QString());
            m_canvas->setFocus();
        }
    });
    tb->addWidget(m_btnSearch);

    m_btnCopy = makeBtn(QStringLiteral("edit-copy"), QStringLiteral("📋"), QStringLiteral("Copy selected text or current page text (Ctrl+C)"));
    connect(m_btnCopy, &QToolButton::clicked, this, &PdfViewerWidget::copySelectionOrPage);
    tb->addWidget(m_btnCopy);

    m_btnReload = makeBtn(QStringLiteral("view-refresh"), QStringLiteral("⟳"), QStringLiteral("Reload PDF (F5)"));
    connect(m_btnReload, &QToolButton::clicked, this, &PdfViewerWidget::reload);
    tb->addWidget(m_btnReload);

    m_btnExternal = makeBtn(QStringLiteral("document-open-remote"), QStringLiteral("↗"), QStringLiteral("Open in external PDF viewer"));
    connect(m_btnExternal, &QToolButton::clicked, this, &PdfViewerWidget::openExternal);
    tb->addWidget(m_btnExternal);

    tb->addStretch(1);

    m_lblStatus = new QLabel(m_toolbar);
    m_lblStatus->setObjectName(QStringLiteral("PdfStatusLabel"));
    tb->addWidget(m_lblStatus);

    root->addWidget(m_toolbar);

    // ── Inline Search Bar ────────────────────────────────────────────────────
    m_searchBar = new QWidget(this);
    m_searchBar->setObjectName(QStringLiteral("PdfSearchBar"));
    m_searchBar->setVisible(false);
    auto *sb = new QHBoxLayout(m_searchBar);
    sb->setContentsMargins(10, 4, 10, 4);
    sb->setSpacing(6);

    m_searchEdit = new QLineEdit(m_searchBar);
    m_searchEdit->setPlaceholderText(QStringLiteral("Find in document… (Enter: next, Shift+Enter: previous, Esc: close)"));
    m_searchEdit->setClearButtonEnabled(true);
    connect(m_searchEdit, &QLineEdit::textChanged, this, &PdfViewerWidget::setSearchQuery);
    connect(m_searchEdit, &QLineEdit::returnPressed, this, [this]() {
        if (QApplication::keyboardModifiers() & Qt::ShiftModifier) {
            prevMatch();
        } else {
            nextMatch();
        }
    });
    sb->addWidget(m_searchEdit, 1);

    m_searchCountLbl = new QLabel(QStringLiteral("0 / 0"), m_searchBar);
    m_searchCountLbl->setMinimumWidth(56);
    m_searchCountLbl->setAlignment(Qt::AlignCenter);
    sb->addWidget(m_searchCountLbl);

    auto *prevMatchBtn = makeBtn(QStringLiteral("go-up-search"), QStringLiteral("↑"), QStringLiteral("Previous match"));
    connect(prevMatchBtn, &QToolButton::clicked, this, &PdfViewerWidget::prevMatch);
    sb->addWidget(prevMatchBtn);

    auto *nextMatchBtn = makeBtn(QStringLiteral("go-down-search"), QStringLiteral("↓"), QStringLiteral("Next match"));
    connect(nextMatchBtn, &QToolButton::clicked, this, &PdfViewerWidget::nextMatch);
    sb->addWidget(nextMatchBtn);

    auto *closeSearchBtn = makeBtn(QStringLiteral("dialog-close"), QStringLiteral("✕"), QStringLiteral("Close search (Esc)"));
    connect(closeSearchBtn, &QToolButton::clicked, this, [this]() { m_btnSearch->setChecked(false); });
    sb->addWidget(closeSearchBtn);

    root->addWidget(m_searchBar);

    // ── Main Content Splitter (Thumbnails + Continuous Canvas) ───────────────
    m_splitter = new QSplitter(Qt::Horizontal, this);
    m_splitter->setChildrenCollapsible(false);

    m_thumbList = new QListWidget(m_splitter);
    m_thumbList->setObjectName(QStringLiteral("PdfThumbList"));
    m_thumbList->setViewMode(QListView::IconMode);
    m_thumbList->setFlow(QListView::TopToBottom);
    m_thumbList->setWrapping(false);
    m_thumbList->setResizeMode(QListView::Adjust);
    m_thumbList->setMovement(QListView::Static);
    m_thumbList->setIconSize(QSize(136, 176));
    m_thumbList->setSpacing(10);
    m_thumbList->setUniformItemSizes(false);
    m_thumbList->setMinimumWidth(165);
    m_thumbList->setMaximumWidth(240);
    m_thumbList->setVisible(false);
    connect(m_thumbList, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0 && row < m_meta.pageCount && row != m_currentPage) {
            goToPage(row);
        }
    });
    connect(m_thumbList->verticalScrollBar(), &QScrollBar::valueChanged, this, [this]() {
        requestVisibleThumbnails();
    });

    m_scrollArea = new QScrollArea(m_splitter);
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    m_scrollArea->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
    m_scrollArea->setWidgetResizable(false);
    m_scrollArea->viewport()->installEventFilter(this);

    m_canvas = new PdfCanvasWidget(this);
    m_scrollArea->setWidget(m_canvas);

    connect(m_scrollArea->verticalScrollBar(), &QScrollBar::valueChanged, this, [this]() {
        m_scrollDebounce.start();
    });
    connect(m_scrollArea->horizontalScrollBar(), &QScrollBar::valueChanged, this, [this]() {
        m_scrollDebounce.start();
    });

    m_splitter->addWidget(m_thumbList);
    m_splitter->addWidget(m_scrollArea);
    m_splitter->setStretchFactor(0, 0);
    m_splitter->setStretchFactor(1, 1);

    root->addWidget(m_splitter, 1);
}

void PdfViewerWidget::applyTheme(const KSyntaxHighlighting::Theme &theme)
{
    if (!theme.isValid()) {
        return;
    }
    const QColor editorBg(theme.editorColor(KSyntaxHighlighting::Theme::BackgroundColor));
    const QColor curLine(theme.editorColor(KSyntaxHighlighting::Theme::CurrentLine));
    const QColor fg(theme.textColor(KSyntaxHighlighting::Theme::Normal));
    const QColor accent(theme.textColor(KSyntaxHighlighting::Theme::Keyword));

    const bool dark = editorBg.isValid() ? (editorBg.lightness() < 128) : true;
    const QColor canvas = editorBg.isValid() ? (dark ? editorBg.darker(115) : editorBg.darker(108)) : m_canvasBg;
    const QColor panel = curLine.isValid() ? curLine : (dark ? QColor(QStringLiteral("#1b2029")) : QColor(QStringLiteral("#eef1f5")));
    const QColor border = dark ? panel.lighter(145) : panel.darker(120);
    applyStylesheet(canvas, panel, border, fg.isValid() ? fg : m_fgCol, accent.isValid() ? accent : m_accentCol);
}

void PdfViewerWidget::applyStylesheet(const QColor &bg, const QColor &panel, const QColor &border, const QColor &fg, const QColor &accent)
{
    m_canvasBg = bg;
    m_panelBg = panel;
    m_borderCol = border;
    m_fgCol = fg;
    m_accentCol = accent;

    const QString ss = QStringLiteral(
                           "#PdfToolbar, #PdfSearchBar { background-color: %1; border-bottom: 1px solid %2; color: %3; }"
                           "#PdfToolbar QToolButton, #PdfSearchBar QToolButton { color: %3; border: 1px solid transparent; border-radius: 4px; padding: 2px 5px; }"
                           "#PdfToolbar QToolButton:hover, #PdfSearchBar QToolButton:hover { background-color: rgba(128,128,128,0.18); border-color: %2; }"
                           "#PdfToolbar QToolButton:checked { background-color: rgba(%5,%6,%7,0.25); border-color: %4; }"
                           "#PdfToolbar QSpinBox, #PdfToolbar QComboBox, #PdfSearchBar QLineEdit { background-color: %8; color: %3; border: 1px solid %2; border-radius: 4px; padding: 2px 6px; }"
                           "#PdfThumbList { background-color: %1; border-right: 1px solid %2; color: %3; }"
                           "#PdfThumbList::item { padding: 6px; border-radius: 6px; }"
                           "#PdfThumbList::item:selected { background-color: rgba(%5,%6,%7,0.26); color: %3; }"
                           "QScrollArea { background-color: %8; }")
                           .arg(panel.name(),
                                border.name(),
                                fg.name(),
                                accent.name(),
                                QString::number(accent.red()),
                                QString::number(accent.green()),
                                QString::number(accent.blue()),
                                bg.name());
    setStyleSheet(ss);
    if (m_canvas) {
        m_canvas->update();
    }
}

void PdfViewerWidget::watchFile(const QString &path)
{
    if (!m_watcher.files().isEmpty()) {
        m_watcher.removePaths(m_watcher.files());
    }
    if (!m_watcher.directories().isEmpty()) {
        m_watcher.removePaths(m_watcher.directories());
    }
    const QFileInfo fi(path);
    if (fi.exists()) {
        m_watcher.addPath(fi.absoluteFilePath());
    }
    const QString dir = fi.absolutePath();
    if (!dir.isEmpty() && QDir(dir).exists()) {
        m_watcher.addPath(dir);
    }
}

void PdfViewerWidget::loadFile(const QString &filePath, bool preservePosition)
{
    m_filePath = filePath;
    setWindowTitle(QFileInfo(filePath).fileName());
    watchFile(filePath);

    const quint64 gen = ++m_generation;
    m_inFlightRenders.clear();
    m_requestedThumbs.clear();
    if (!preservePosition) {
        m_pageCache.clear();
        m_fallbackPixmaps.clear();
        m_pageTexts.clear();
        m_matches.clear();
        m_activeMatch = -1;
        m_currentPage = 0;
    }

    QPointer<PdfViewerWidget> self(this);
    (void)QtConcurrent::run(&m_pool, [self, gen, filePath, preservePosition]() {
        const PdfMetadata meta = PdfBackend::loadMetadata(filePath);
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, gen, meta, preservePosition]() {
                if (self) {
                    self->onMetadataLoaded(gen, meta, preservePosition);
                }
            },
            Qt::QueuedConnection);
    });
}

void PdfViewerWidget::reload()
{
    if (m_filePath.isEmpty()) {
        return;
    }
    m_pageCache.clear();
    loadFile(m_filePath, true);
    showStatusNotice(QStringLiteral("Reloaded PDF"));
}

void PdfViewerWidget::onMetadataLoaded(quint64 gen, const PdfMetadata &meta, bool preservePosition)
{
    if (gen != m_generation) {
        return;
    }

    m_meta = meta;
    if (!meta.valid) {
        m_canvas->setPageRects({}, QSize(400, 260));
        updatePageControls();
        showStatusNotice(meta.error, true);
        return;
    }

    if (preservePosition) {
        m_currentPage = qBound(0, m_currentPage, m_meta.pageCount - 1);
    } else {
        m_currentPage = 0;
    }

    // Build rich document tooltip on page count label
    QStringList tipParts;
    if (!m_meta.title.isEmpty()) {
        tipParts << QStringLiteral("Title: %1").arg(m_meta.title);
    }
    if (!m_meta.author.isEmpty()) {
        tipParts << QStringLiteral("Author: %1").arg(m_meta.author);
    }
    tipParts << QStringLiteral("Pages: %1").arg(m_meta.pageCount);
    if (m_meta.fileSizeBytes > 0) {
        tipParts << QStringLiteral("Size: %1").arg(formatFileSize(m_meta.fileSizeBytes));
    }
    m_lblPageCount->setToolTip(tipParts.join(QLatin1Char('\n')));

    // Populate thumbnail placeholders
    {
        QSignalBlocker b(m_thumbList);
        m_thumbList->clear();
        for (int i = 0; i < m_meta.pageCount; ++i) {
            auto *item = new QListWidgetItem(QStringLiteral("Page %1").arg(i + 1), m_thumbList);
            item->setTextAlignment(Qt::AlignHCenter);
            QPixmap blank(120, 155);
            blank.fill(m_darkMode ? QColor(QStringLiteral("#1f2633")) : QColor(QStringLiteral("#f1f5f9")));
            item->setIcon(QIcon(blank));
        }
        if (m_meta.pageCount > 0) {
            m_thumbList->setCurrentRow(m_currentPage);
        }
    }

    updatePageControls();
    recomputeLayout();
    if (preservePosition) {
        goToPage(m_currentPage);
    }
    requestVisiblePages();
    if (m_thumbList->isVisible()) {
        requestVisibleThumbnails();
    }

    // Extract text bounding boxes asynchronously for search + text selection
    QPointer<PdfViewerWidget> self(this);
    const QString path = m_filePath;
    (void)QtConcurrent::run(&m_pool, [self, gen, path]() {
        const QList<PdfPageText> pages = PdfBackend::extractWordBoxes(path);
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, gen, pages]() {
                if (self) {
                    self->onTextBoxesLoaded(gen, pages);
                }
            },
            Qt::QueuedConnection);
    });
}

void PdfViewerWidget::onTextBoxesLoaded(quint64 gen, const QList<PdfPageText> &pages)
{
    if (gen != m_generation) {
        return;
    }
    m_pageTexts = pages;
    if (m_searchEdit && !m_searchEdit->text().trimmed().isEmpty()) {
        setSearchQuery(m_searchEdit->text());
    }
}

void PdfViewerWidget::recomputeLayout()
{
    if (!m_meta.valid || m_meta.pageSizesPts.isEmpty()) {
        return;
    }

    const int vpW = std::max(240, m_scrollArea->viewport()->width() - kCanvasPadPx * 2);
    const int vpH = std::max(200, m_scrollArea->viewport()->height() - kCanvasPadPx * 2);

    const QSizeF refPts = rotatedPageSizePts(m_meta.pageSizesPts.at(qBound(0, m_currentPage, m_meta.pageSizesPts.size() - 1)), m_rotationDeg);
    const double baseW = refPts.width() * (kBaseDpi / kPdfPointsPerInch);
    const double baseH = refPts.height() * (kBaseDpi / kPdfPointsPerInch);

    if (m_fitMode == FitMode::FitWidth && baseW > 1.0) {
        m_zoom = qBound(0.25, static_cast<double>(vpW) / baseW, 4.0);
    } else if (m_fitMode == FitMode::FitPage && baseW > 1.0 && baseH > 1.0) {
        m_zoom = qBound(0.25, std::min(static_cast<double>(vpW) / baseW, static_cast<double>(vpH) / baseH), 4.0);
    }
    updateZoomControls();

    const double ptsToPx = (kBaseDpi / kPdfPointsPerInch) * m_zoom;
    double maxPageW = 0.0;
    QList<QSizeF> scaledSizes;
    scaledSizes.reserve(m_meta.pageCount);
    for (int i = 0; i < m_meta.pageCount; ++i) {
        const QSizeF rPts = rotatedPageSizePts(m_meta.pageSizesPts.at(i), m_rotationDeg);
        const QSizeF sz(std::max(40.0, rPts.width() * ptsToPx), std::max(40.0, rPts.height() * ptsToPx));
        scaledSizes.append(sz);
        maxPageW = std::max(maxPageW, sz.width());
    }

    const int canvasW = std::max(m_scrollArea->viewport()->width(), qCeil(maxPageW) + kCanvasPadPx * 2);
    double y = kCanvasPadPx;
    QList<QRectF> rects;
    rects.reserve(m_meta.pageCount);
    for (const QSizeF &sz : scaledSizes) {
        const double x = std::max<double>(kCanvasPadPx, (static_cast<double>(canvasW) - sz.width()) * 0.5);
        rects.append(QRectF(x, y, sz.width(), sz.height()));
        y += sz.height() + kPageGapPx;
    }
    const int canvasH = std::max(m_scrollArea->viewport()->height(), qCeil(y - kPageGapPx + kCanvasPadPx));
    m_canvas->setPageRects(rects, QSize(canvasW, canvasH));
}

void PdfViewerWidget::requestVisiblePages()
{
    if (!m_meta.valid || m_canvas->pageRects().isEmpty()) {
        return;
    }

    const int scrollY = m_scrollArea->verticalScrollBar()->value();
    const int vpH = std::max(200, m_scrollArea->viewport()->height());
    const double visTop = scrollY - vpH * 0.75;
    const double visBot = scrollY + vpH * 1.75;

    const auto &rects = m_canvas->pageRects();
    for (int i = 0; i < rects.size(); ++i) {
        const QRectF &r = rects.at(i);
        if (r.bottom() >= visTop && r.top() <= visBot) {
            requestPageRender(i);
        }
    }
}

void PdfViewerWidget::requestPageRender(int pageIndex)
{
    if (pageIndex < 0 || pageIndex >= m_meta.pageCount) {
        return;
    }

    const double dpr = std::max(1.0, devicePixelRatioF());
    const double dpi = qBound(48.0, kBaseDpi * m_zoom * dpr, 360.0);
    const int dpiKey = qRound(dpi);
    const QString key = renderCacheKey(m_generation, pageIndex, dpiKey, m_rotationDeg, m_darkMode);

    if (m_pageCache.contains(key) || m_inFlightRenders.contains(key)) {
        return;
    }
    m_inFlightRenders.insert(key);

    QPointer<PdfViewerWidget> self(this);
    const quint64 gen = m_generation;
    const QString path = m_filePath;
    const int rot = m_rotationDeg;
    const bool dark = m_darkMode;

    (void)QtConcurrent::run(&m_pool, [self, gen, path, pageIndex, dpi, dpiKey, rot, dark]() {
        const QImage img = PdfBackend::renderPage(path, pageIndex, dpi, rot, dark);
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, gen, pageIndex, dpiKey, rot, dark, img]() {
                if (self) {
                    self->onPageRendered(gen, pageIndex, dpiKey, rot, dark, img);
                }
            },
            Qt::QueuedConnection);
    });
}

void PdfViewerWidget::onPageRendered(quint64 gen, int pageIndex, int dpiKey, int rot, bool dark, const QImage &img)
{
    const QString key = renderCacheKey(gen, pageIndex, dpiKey, rot, dark);
    m_inFlightRenders.remove(key);

    if (gen != m_generation || img.isNull()) {
        return;
    }

    QPixmap pm = QPixmap::fromImage(img);
    m_pageCache.insert(key, new QPixmap(pm), 1);
    if (rot == m_rotationDeg && dark == m_darkMode) {
        m_fallbackPixmaps.insert(pageIndex, pm);
    }

    if (pageIndex >= 0 && pageIndex < m_canvas->pageRects().size()) {
        m_canvas->update(m_canvas->pageRects().at(pageIndex).toAlignedRect().adjusted(-4, -4, 4, 4));
    } else {
        m_canvas->update();
    }
}

void PdfViewerWidget::requestVisibleThumbnails()
{
    if (!m_meta.valid || !m_thumbList->isVisible()) {
        return;
    }

    const int count = m_thumbList->count();
    for (int i = 0; i < count; ++i) {
        QListWidgetItem *item = m_thumbList->item(i);
        const QRect r = m_thumbList->visualItemRect(item);
        if (!r.intersects(m_thumbList->viewport()->rect().adjusted(0, -250, 0, 250))) {
            continue;
        }
        if (m_requestedThumbs.contains(i)) {
            continue;
        }
        m_requestedThumbs.insert(i);

        QPointer<PdfViewerWidget> self(this);
        const quint64 gen = m_generation;
        const QString path = m_filePath;
        const int rot = m_rotationDeg;
        (void)QtConcurrent::run(&m_pool, [self, gen, path, i, rot]() {
            const QImage img = PdfBackend::renderThumbnail(path, i, 150, rot);
            if (!self) {
                return;
            }
            QMetaObject::invokeMethod(
                self,
                [self, gen, i, rot, img]() {
                    if (self) {
                        self->onThumbnailRendered(gen, i, rot, img);
                    }
                },
                Qt::QueuedConnection);
        });
    }
}

void PdfViewerWidget::onThumbnailRendered(quint64 gen, int pageIndex, int rot, const QImage &img)
{
    if (gen != m_generation || rot != m_rotationDeg || img.isNull()) {
        return;
    }
    if (pageIndex >= 0 && pageIndex < m_thumbList->count()) {
        m_thumbList->item(pageIndex)->setIcon(QIcon(QPixmap::fromImage(img)));
    }
}

QPixmap PdfViewerWidget::cachedPixmapForPage(int pageIndex, bool *exactOut) const
{
    const double dpr = std::max(1.0, devicePixelRatioF());
    const int dpiKey = qRound(qBound(48.0, kBaseDpi * m_zoom * dpr, 360.0));
    const QString key = renderCacheKey(m_generation, pageIndex, dpiKey, m_rotationDeg, m_darkMode);
    if (const QPixmap *pm = m_pageCache.object(key)) {
        if (exactOut) {
            *exactOut = true;
        }
        return *pm;
    }
    if (exactOut) {
        *exactOut = false;
    }
    return m_fallbackPixmaps.value(pageIndex);
}

QRectF PdfViewerWidget::pdfRectToPagePixels(int pageIndex, const QRectF &rectPts, const QRectF &pageCanvasRect) const
{
    if (pageIndex < 0 || pageIndex >= m_meta.pageSizesPts.size() || !rectPts.isValid()) {
        return {};
    }
    const QSizeF origPts = m_meta.pageSizesPts.at(pageIndex);
    if (origPts.width() <= 0.0 || origPts.height() <= 0.0) {
        return {};
    }

    // Normalize coordinates [0..1] in unrotated PDF space
    const double nx1 = rectPts.left() / origPts.width();
    const double ny1 = rectPts.top() / origPts.height();
    const double nx2 = rectPts.right() / origPts.width();
    const double ny2 = rectPts.bottom() / origPts.height();

    double rx1 = nx1, ry1 = ny1, rx2 = nx2, ry2 = ny2;
    const int rot = ((m_rotationDeg % 360) + 360) % 360;
    if (rot == 90) {
        rx1 = 1.0 - ny2;
        ry1 = nx1;
        rx2 = 1.0 - ny1;
        ry2 = nx2;
    } else if (rot == 180) {
        rx1 = 1.0 - nx2;
        ry1 = 1.0 - ny2;
        rx2 = 1.0 - nx1;
        ry2 = 1.0 - ny1;
    } else if (rot == 270) {
        rx1 = ny1;
        ry1 = 1.0 - nx2;
        rx2 = ny2;
        ry2 = 1.0 - nx1;
    }

    return QRectF(pageCanvasRect.left() + rx1 * pageCanvasRect.width(),
                  pageCanvasRect.top() + ry1 * pageCanvasRect.height(),
                  (rx2 - rx1) * pageCanvasRect.width(),
                  (ry2 - ry1) * pageCanvasRect.height());
}

QRectF PdfViewerWidget::pagePixelsToPdfRect(int pageIndex, const QRectF &rectPx, const QRectF &pageCanvasRect) const
{
    if (pageIndex < 0 || pageIndex >= m_meta.pageSizesPts.size() || !rectPx.isValid()
        || pageCanvasRect.width() <= 0.0 || pageCanvasRect.height() <= 0.0) {
        return {};
    }
    const QSizeF origPts = m_meta.pageSizesPts.at(pageIndex);
    const double rx1 = (rectPx.left() - pageCanvasRect.left()) / pageCanvasRect.width();
    const double ry1 = (rectPx.top() - pageCanvasRect.top()) / pageCanvasRect.height();
    const double rx2 = (rectPx.right() - pageCanvasRect.left()) / pageCanvasRect.width();
    const double ry2 = (rectPx.bottom() - pageCanvasRect.top()) / pageCanvasRect.height();

    double nx1 = rx1, ny1 = ry1, nx2 = rx2, ny2 = ry2;
    const int rot = ((m_rotationDeg % 360) + 360) % 360;
    if (rot == 90) {
        nx1 = ry1;
        ny1 = 1.0 - rx2;
        nx2 = ry2;
        ny2 = 1.0 - rx1;
    } else if (rot == 180) {
        nx1 = 1.0 - rx2;
        ny1 = 1.0 - ry2;
        nx2 = 1.0 - rx1;
        ny2 = 1.0 - ry1;
    } else if (rot == 270) {
        nx1 = 1.0 - ry2;
        ny1 = rx1;
        nx2 = 1.0 - ry1;
        ny2 = rx2;
    }

    return QRectF(nx1 * origPts.width(),
                  ny1 * origPts.height(),
                  (nx2 - nx1) * origPts.width(),
                  (ny2 - ny1) * origPts.height())
        .normalized();
}

void PdfViewerWidget::goToPage(int pageIndex)
{
    if (!m_meta.valid || m_meta.pageCount <= 0) {
        return;
    }
    const int target = qBound(0, pageIndex, m_meta.pageCount - 1);
    m_currentPage = target;
    updatePageControls();

    if (target < m_canvas->pageRects().size()) {
        const int y = std::max(0, qRound(m_canvas->pageRects().at(target).top()) - kCanvasPadPx / 2);
        m_scrollArea->verticalScrollBar()->setValue(y);
    }
    requestVisiblePages();
}

void PdfViewerWidget::updateCurrentPageFromScroll()
{
    const auto &rects = m_canvas->pageRects();
    if (rects.isEmpty()) {
        return;
    }
    const double midY = m_scrollArea->verticalScrollBar()->value() + m_scrollArea->viewport()->height() * 0.35;
    int best = m_currentPage;
    double bestDist = 1e18;
    for (int i = 0; i < rects.size(); ++i) {
        const QRectF &r = rects.at(i);
        if (midY >= r.top() && midY <= r.bottom()) {
            best = i;
            break;
        }
        const double d = std::min(std::abs(midY - r.top()), std::abs(midY - r.bottom()));
        if (d < bestDist) {
            bestDist = d;
            best = i;
        }
    }
    if (best != m_currentPage) {
        m_currentPage = best;
        updatePageControls();
    }
}

void PdfViewerWidget::updatePageControls()
{
    const int count = std::max(0, m_meta.pageCount);
    QSignalBlocker bSpin(m_spinPage);
    m_spinPage->setRange(count > 0 ? 1 : 0, std::max(1, count));
    m_spinPage->setValue(count > 0 ? (m_currentPage + 1) : 0);
    m_lblPageCount->setText(QStringLiteral("/ %1").arg(count));
    m_btnPrev->setEnabled(count > 0 && m_currentPage > 0);
    m_btnNext->setEnabled(count > 0 && m_currentPage + 1 < count);

    if (m_thumbList && m_thumbList->count() == count && count > 0) {
        QSignalBlocker bThumb(m_thumbList);
        m_thumbList->setCurrentRow(m_currentPage);
    }
}

void PdfViewerWidget::updateZoomControls()
{
    QSignalBlocker bFitW(m_btnFitWidth);
    QSignalBlocker bFitP(m_btnFitPage);
    m_btnFitWidth->setChecked(m_fitMode == FitMode::FitWidth);
    m_btnFitPage->setChecked(m_fitMode == FitMode::FitPage);

    QSignalBlocker bCombo(m_zoomCombo);
    if (m_fitMode == FitMode::FitWidth) {
        m_zoomCombo->setCurrentIndex(0);
    } else if (m_fitMode == FitMode::FitPage) {
        m_zoomCombo->setCurrentIndex(1);
    } else {
        const int pct = qRound(m_zoom * 100.0);
        const QString label = QStringLiteral("%1%").arg(pct);
        int idx = m_zoomCombo->findText(label);
        if (idx < 0) {
            m_zoomCombo->setCurrentIndex(4); // 100% fallback
        } else {
            m_zoomCombo->setCurrentIndex(idx);
        }
    }
    m_zoomCombo->setToolTip(QStringLiteral("Zoom: %1%").arg(qRound(m_zoom * 100.0)));
}

void PdfViewerWidget::setZoom(double zoom, FitMode mode)
{
    m_fitMode = mode;
    m_zoom = qBound(0.25, zoom, 4.0);
    const int prevPage = m_currentPage;
    recomputeLayout();
    goToPage(prevPage);
}

void PdfViewerWidget::setFitMode(FitMode mode)
{
    m_fitMode = mode;
    const int prevPage = m_currentPage;
    recomputeLayout();
    goToPage(prevPage);
}

void PdfViewerWidget::rotateBy(int deltaDeg)
{
    m_rotationDeg = ((m_rotationDeg + deltaDeg) % 360 + 360) % 360;
    m_fallbackPixmaps.clear();
    m_requestedThumbs.clear();
    const int prevPage = m_currentPage;
    recomputeLayout();
    goToPage(prevPage);
    if (m_thumbList->isVisible()) {
        requestVisibleThumbnails();
    }
}

void PdfViewerWidget::setDarkMode(bool enabled)
{
    if (m_darkMode == enabled) {
        return;
    }
    m_darkMode = enabled;
    m_fallbackPixmaps.clear();
    if (m_btnDark && m_btnDark->isChecked() != enabled) {
        QSignalBlocker b(m_btnDark);
        m_btnDark->setChecked(enabled);
    }
    m_canvas->update();
    requestVisiblePages();
}

void PdfViewerWidget::setSearchQuery(const QString &query)
{
    m_matches = PdfBackend::searchMatches(m_pageTexts, query);
    m_activeMatch = m_matches.isEmpty() ? -1 : 0;
    updateSearchUi();
    if (m_activeMatch >= 0) {
        scrollToMatch(m_activeMatch);
    }
    m_canvas->update();
}

void PdfViewerWidget::nextMatch()
{
    if (m_matches.isEmpty()) {
        return;
    }
    m_activeMatch = (m_activeMatch + 1) % m_matches.size();
    updateSearchUi();
    scrollToMatch(m_activeMatch);
    m_canvas->update();
}

void PdfViewerWidget::prevMatch()
{
    if (m_matches.isEmpty()) {
        return;
    }
    m_activeMatch = (m_activeMatch - 1 + m_matches.size()) % m_matches.size();
    updateSearchUi();
    scrollToMatch(m_activeMatch);
    m_canvas->update();
}

void PdfViewerWidget::updateSearchUi()
{
    if (!m_searchCountLbl) {
        return;
    }
    if (m_matches.isEmpty()) {
        m_searchCountLbl->setText(QStringLiteral("0 / 0"));
    } else {
        m_searchCountLbl->setText(QStringLiteral("%1 / %2").arg(m_activeMatch + 1).arg(m_matches.size()));
    }
}

void PdfViewerWidget::scrollToMatch(int matchIdx)
{
    if (matchIdx < 0 || matchIdx >= m_matches.size()) {
        return;
    }
    const PdfSearchMatch &m = m_matches.at(matchIdx);
    if (m.pageIndex < 0 || m.pageIndex >= m_canvas->pageRects().size()) {
        return;
    }
    const QRectF pr = m_canvas->pageRects().at(m.pageIndex);
    double targetY = pr.top();
    if (!m.rectsPts.isEmpty()) {
        const QRectF hr = pdfRectToPagePixels(m.pageIndex, m.rectsPts.first(), pr);
        if (hr.isValid()) {
            targetY = hr.center().y() - m_scrollArea->viewport()->height() * 0.4;
        }
    }
    m_scrollArea->verticalScrollBar()->setValue(std::max(0, qRound(targetY)));
    m_currentPage = m.pageIndex;
    updatePageControls();
    requestVisiblePages();
}

QString PdfViewerWidget::currentPageText() const
{
    if (m_currentPage >= 0 && m_currentPage < m_pageTexts.size()) {
        return PdfBackend::pagePlainText(m_pageTexts.at(m_currentPage));
    }
    return {};
}

void PdfViewerWidget::copySelectionOrPage()
{
    QString copied;
    if (m_canvas->hasSelection()) {
        const int p = m_canvas->selectionPage();
        if (p >= 0 && p < m_pageTexts.size() && p < m_canvas->pageRects().size()) {
            const QRectF selPts = pagePixelsToPdfRect(p, m_canvas->selectionRectPx(), m_canvas->pageRects().at(p));
            copied = PdfBackend::selectedPlainText(m_pageTexts.at(p), selPts);
        }
    }
    if (copied.isEmpty()) {
        copied = currentPageText();
    }
    if (!copied.isEmpty()) {
        QApplication::clipboard()->setText(copied);
        showStatusNotice(m_canvas->hasSelection() ? QStringLiteral("Copied selection") : QStringLiteral("Copied page text"));
    } else {
        showStatusNotice(QStringLiteral("No selectable text on this page"), true);
    }
}

void PdfViewerWidget::openExternal()
{
    if (!m_filePath.isEmpty()) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(m_filePath));
    }
}

void PdfViewerWidget::showStatusNotice(const QString &msg, bool isError)
{
    if (!m_lblStatus) {
        return;
    }
    m_lblStatus->setStyleSheet(isError ? QStringLiteral("color: #f87171;") : QString());
    m_lblStatus->setText(msg);
    if (!isError) {
        m_statusClearTimer.start();
    }
}

void PdfViewerWidget::keyPressEvent(QKeyEvent *event)
{
    if (event->matches(QKeySequence::Find)) {
        m_btnSearch->setChecked(true);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Escape && m_searchBar->isVisible()) {
        m_btnSearch->setChecked(false);
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Copy)) {
        copySelectionOrPage();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_F5 || (event->modifiers() == Qt::ControlModifier && event->key() == Qt::Key_R)) {
        reload();
        event->accept();
        return;
    }
    if (event->modifiers() == Qt::ControlModifier) {
        if (event->key() == Qt::Key_Plus || event->key() == Qt::Key_Equal) {
            setZoom(m_zoom * 1.18, FitMode::Custom);
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Minus) {
            setZoom(m_zoom / 1.18, FitMode::Custom);
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_0) {
            setZoom(1.0, FitMode::Custom);
            event->accept();
            return;
        }
    }
    QWidget::keyPressEvent(event);
}

bool PdfViewerWidget::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_scrollArea->viewport()) {
        if (event->type() == QEvent::Resize) {
            if (m_fitMode != FitMode::Custom && m_meta.valid) {
                recomputeLayout();
            }
            requestVisiblePages();
        } else if (event->type() == QEvent::Wheel) {
            auto *we = static_cast<QWheelEvent *>(event);
            if (we->modifiers() & Qt::ControlModifier) {
                const int dy = we->angleDelta().y();
                if (dy > 0) {
                    setZoom(m_zoom * 1.12, FitMode::Custom);
                } else if (dy < 0) {
                    setZoom(m_zoom / 1.12, FitMode::Custom);
                }
                return true;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}
