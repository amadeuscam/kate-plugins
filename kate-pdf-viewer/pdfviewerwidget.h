#pragma once

#include "pdfbackend.h"

#include <KSyntaxHighlighting/Theme>
#include <QCache>
#include <QFileSystemWatcher>
#include <QHash>
#include <QPixmap>
#include <QSet>
#include <QThreadPool>
#include <QTimer>
#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QScrollArea;
class QSpinBox;
class QSplitter;
class QToolButton;
class PdfCanvasWidget;

class PdfViewerWidget : public QWidget {
    Q_OBJECT
public:
    enum class FitMode {
        FitWidth = 0,
        FitPage = 1,
        Custom = 2,
    };

    explicit PdfViewerWidget(const QString &filePath, QWidget *parent = nullptr);
    ~PdfViewerWidget() override;

    QString filePath() const { return m_filePath; }
    int pageCount() const { return m_meta.pageCount; }
    int currentPage() const { return m_currentPage; } // 0-based
    double zoomFactor() const { return m_zoom; }
    int rotationDegrees() const { return m_rotationDeg; }
    bool darkModeEnabled() const { return m_darkMode; }
    int searchMatchCount() const { return m_matches.size(); }
    int activeMatchIndex() const { return m_activeMatch; }

    void loadFile(const QString &filePath, bool preservePosition = false);
    void reload();
    void applyTheme(const KSyntaxHighlighting::Theme &theme);

    void goToPage(int pageIndex);
    void setZoom(double zoom, FitMode mode = FitMode::Custom);
    void setFitMode(FitMode mode);
    void rotateBy(int deltaDeg);
    void setDarkMode(bool enabled);
    void setSearchQuery(const QString &query);
    void nextMatch();
    void prevMatch();
    QString currentPageText() const;

protected:
    void keyPressEvent(QKeyEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    friend class PdfCanvasWidget;

    void setupUi();
    void applyStylesheet(const QColor &bg, const QColor &panel, const QColor &border, const QColor &fg, const QColor &accent);
    void watchFile(const QString &path);
    void onMetadataLoaded(quint64 gen, const PdfMetadata &meta, bool preservePosition);
    void onTextBoxesLoaded(quint64 gen, const QList<PdfPageText> &pages);
    void onPageRendered(quint64 gen, int pageIndex, int dpiKey, int rot, bool dark, const QImage &img);
    void onThumbnailRendered(quint64 gen, int pageIndex, int rot, const QImage &img);

    void recomputeLayout();
    void requestVisiblePages();
    void requestPageRender(int pageIndex);
    void requestVisibleThumbnails();
    void updateCurrentPageFromScroll();
    void updatePageControls();
    void updateZoomControls();
    void updateSearchUi();
    void scrollToMatch(int matchIdx);
    void copySelectionOrPage();
    void openExternal();
    void showStatusNotice(const QString &msg, bool isError = false);

    QPixmap cachedPixmapForPage(int pageIndex, bool *exactOut = nullptr) const;
    QRectF pdfRectToPagePixels(int pageIndex, const QRectF &rectPts, const QRectF &pageCanvasRect) const;
    QRectF pagePixelsToPdfRect(int pageIndex, const QRectF &rectPx, const QRectF &pageCanvasRect) const;

    QString m_filePath;
    PdfMetadata m_meta;
    QList<PdfPageText> m_pageTexts;
    QList<PdfSearchMatch> m_matches;
    int m_activeMatch = -1;

    quint64 m_generation = 0;
    int m_currentPage = 0;
    double m_zoom = 1.0;
    FitMode m_fitMode = FitMode::FitWidth;
    int m_rotationDeg = 0;
    bool m_darkMode = false;

    QThreadPool m_pool;
    QCache<QString, QPixmap> m_pageCache;
    QHash<int, QPixmap> m_fallbackPixmaps; // Last rendered pixmap per page for flicker-free zoom
    QSet<QString> m_inFlightRenders;
    QSet<int> m_requestedThumbs;

    QFileSystemWatcher m_watcher;
    QTimer m_reloadDebounce;
    QTimer m_scrollDebounce;
    QTimer m_statusClearTimer;

    // UI widgets
    QWidget *m_toolbar = nullptr;
    QWidget *m_searchBar = nullptr;
    QSplitter *m_splitter = nullptr;
    QListWidget *m_thumbList = nullptr;
    QScrollArea *m_scrollArea = nullptr;
    PdfCanvasWidget *m_canvas = nullptr;

    QToolButton *m_btnThumbs = nullptr;
    QToolButton *m_btnPrev = nullptr;
    QSpinBox *m_spinPage = nullptr;
    QLabel *m_lblPageCount = nullptr;
    QToolButton *m_btnNext = nullptr;

    QToolButton *m_btnZoomOut = nullptr;
    QComboBox *m_zoomCombo = nullptr;
    QToolButton *m_btnZoomIn = nullptr;
    QToolButton *m_btnFitWidth = nullptr;
    QToolButton *m_btnFitPage = nullptr;
    QToolButton *m_btnRotLeft = nullptr;
    QToolButton *m_btnRotRight = nullptr;
    QToolButton *m_btnDark = nullptr;
    QToolButton *m_btnSearch = nullptr;
    QToolButton *m_btnCopy = nullptr;
    QToolButton *m_btnReload = nullptr;
    QToolButton *m_btnExternal = nullptr;
    QLabel *m_lblStatus = nullptr;

    QLineEdit *m_searchEdit = nullptr;
    QLabel *m_searchCountLbl = nullptr;

    // Theme colors
    QColor m_canvasBg = QColor(QStringLiteral("#141820"));
    QColor m_panelBg = QColor(QStringLiteral("#1b2029"));
    QColor m_borderCol = QColor(QStringLiteral("#2c3442"));
    QColor m_fgCol = QColor(QStringLiteral("#dbe4f0"));
    QColor m_accentCol = QColor(QStringLiteral("#4fc1ff"));
};
