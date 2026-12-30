#include "sqliteviewerwidget.h"

#include <KSyntaxHighlighting/Definition>
#include <KSyntaxHighlighting/SyntaxHighlighter>
#include <KTextEditor/Editor>

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTabWidget>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace {

enum SchemaRoles {
    ObjTypeRole = Qt::UserRole + 1,
    ObjNameRole,
    ObjDdlRole,
};

QColor blendColors(const QColor &a, const QColor &b, qreal t)
{
    const qreal k = qBound<qreal>(0.0, t, 1.0);
    return QColor::fromRgbF(a.redF() * (1.0 - k) + b.redF() * k,
                            a.greenF() * (1.0 - k) + b.greenF() * k,
                            a.blueF() * (1.0 - k) + b.blueF() * k);
}

QFont resolveEditorMonoFont()
{
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (auto *ed = KTextEditor::Editor::instance()) {
        const QFont f = ed->font();
        if (!f.family().isEmpty()) {
            mono = f;
        }
    }
    return mono;
}

bool isNumericVariant(const QVariant &v)
{
    const int id = v.typeId();
    return id == QMetaType::Int || id == QMetaType::UInt || id == QMetaType::LongLong
        || id == QMetaType::ULongLong || id == QMetaType::Double || id == QMetaType::Float;
}

} // namespace

SqliteViewerWidget::SqliteViewerWidget(const QString &filePath, QWidget *parent)
    : QWidget(parent)
    , m_filePath(filePath)
{
    setObjectName(QStringLiteral("KateSqliteViewer"));
    const QString base = QFileInfo(filePath).fileName();
    setWindowTitle(base.isEmpty() ? QStringLiteral("SQLite Viewer") : base);
    QIcon ic = QIcon::fromTheme(QStringLiteral("server-database"));
    if (ic.isNull()) {
        ic = QIcon::fromTheme(QStringLiteral("application-vnd.sqlite3"));
    }
    if (ic.isNull()) {
        ic = QIcon::fromTheme(QStringLiteral("database"));
    }
    setWindowIcon(ic);

    setupUi();

    m_watchDebounce.setSingleShot(true);
    m_watchDebounce.setInterval(450);
    connect(&m_watchDebounce, &QTimer::timeout, this, &SqliteViewerWidget::reload);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this]() {
        watchDatabaseFiles();
        m_watchDebounce.start();
    });

    m_filterDebounce.setSingleShot(true);
    m_filterDebounce.setInterval(220);
    connect(&m_filterDebounce, &QTimer::timeout, this, [this]() {
        m_currentPage = 0;
        loadCurrentTablePage();
    });

    m_toastTimer.setSingleShot(true);
    m_toastTimer.setInterval(3600);
    connect(&m_toastTimer, &QTimer::timeout, this, [this]() {
        if (m_toastLbl) {
            m_toastLbl->clear();
            m_toastLbl->setVisible(false);
        }
    });

    if (auto *ed = KTextEditor::Editor::instance()) {
        m_editorTheme = ed->theme();
    }
    applyNativeStylesheet();
    applySqlCodeColors();

    watchDatabaseFiles();
    openAndLoad(true);
}

SqliteViewerWidget::~SqliteViewerWidget()
{
    m_backend.close();
}

void SqliteViewerWidget::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (!m_applyingStyle && event
        && (event->type() == QEvent::ApplicationPaletteChange || event->type() == QEvent::FontChange)) {
        QTimer::singleShot(0, this, [this]() {
            applyNativeStylesheet();
            applySqlCodeColors();
        });
    }
}

bool SqliteViewerWidget::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_sqlEdit && event && event->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(event);
        if ((ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter)
            && ke->modifiers().testFlag(Qt::ControlModifier)) {
            runSqlConsole();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void SqliteViewerWidget::watchDatabaseFiles()
{
    if (!m_watcher.files().isEmpty()) {
        m_watcher.removePaths(m_watcher.files());
    }
    if (m_filePath.isEmpty()) {
        return;
    }
    if (QFileInfo::exists(m_filePath)) {
        m_watcher.addPath(m_filePath);
    }
    const QString wal = m_filePath + QStringLiteral("-wal");
    if (QFileInfo::exists(wal)) {
        m_watcher.addPath(wal);
    }
}

void SqliteViewerWidget::setupUi()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ── Top Toolbar ──────────────────────────────────────────────────────────
    auto *hdr = new QWidget(this);
    hdr->setObjectName(QStringLiteral("SqliteHeader"));
    auto *hl = new QHBoxLayout(hdr);
    hl->setContentsMargins(10, 6, 10, 6);
    hl->setSpacing(8);

    auto *dbIcon = new QLabel(hdr);
    dbIcon->setPixmap(windowIcon().pixmap(18, 18));
    hl->addWidget(dbIcon);

    m_titleLbl = new QLabel(QFileInfo(m_filePath).fileName(), hdr);
    QFont tf = font();
    tf.setBold(true);
    m_titleLbl->setFont(tf);
    hl->addWidget(m_titleLbl);

    m_metaLbl = new QLabel(hdr);
    m_metaLbl->setObjectName(QStringLiteral("SqliteMetaLbl"));
    hl->addWidget(m_metaLbl, 1);

    m_modeBtn = new QToolButton(hdr);
    m_modeBtn->setObjectName(QStringLiteral("SqliteModeBtn"));
    m_modeBtn->setCheckable(true);
    m_modeBtn->setChecked(false);
    m_modeBtn->setText(QStringLiteral("Read-Only"));
    m_modeBtn->setIcon(QIcon::fromTheme(QStringLiteral("object-locked")));
    m_modeBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_modeBtn->setToolTip(QStringLiteral("Click to toggle between safe Read-Only mode and Read-Write mode"));
    m_modeBtn->setCursor(Qt::PointingHandCursor);
    connect(m_modeBtn, &QToolButton::toggled, this, [this](bool writeMode) {
        openAndLoad(!writeMode);
    });
    hl->addWidget(m_modeBtn);

    m_reloadBtn = new QToolButton(hdr);
    m_reloadBtn->setObjectName(QStringLiteral("SqliteToolBtn"));
    m_reloadBtn->setIcon(QIcon::fromTheme(QStringLiteral("view-refresh")));
    m_reloadBtn->setText(QStringLiteral("Reload"));
    m_reloadBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_reloadBtn->setCursor(Qt::PointingHandCursor);
    connect(m_reloadBtn, &QToolButton::clicked, this, &SqliteViewerWidget::reload);
    hl->addWidget(m_reloadBtn);

    root->addWidget(hdr);

    m_toastLbl = new QLabel(this);
    m_toastLbl->setWordWrap(true);
    m_toastLbl->setVisible(false);
    root->addWidget(m_toastLbl);

    // ── Main Horizontal Splitter (Schema Sidebar | Data / SQL / DDL Tabs) ────
    auto *mainSplit = new QSplitter(Qt::Horizontal, this);

    // Left Sidebar
    auto *sideWidget = new QWidget(mainSplit);
    sideWidget->setObjectName(QStringLiteral("SqliteSidebar"));
    sideWidget->setMinimumWidth(190);
    sideWidget->setMaximumWidth(380);
    auto *sideLay = new QVBoxLayout(sideWidget);
    sideLay->setContentsMargins(6, 6, 6, 6);
    sideLay->setSpacing(6);

    m_schemaFilter = new QLineEdit(sideWidget);
    m_schemaFilter->setPlaceholderText(QStringLiteral("Filter tables & objects…"));
    m_schemaFilter->setClearButtonEnabled(true);
    connect(m_schemaFilter, &QLineEdit::textChanged, this, [this]() { populateSchemaTree(); });
    sideLay->addWidget(m_schemaFilter);

    m_schemaTree = new QTreeWidget(sideWidget);
    m_schemaTree->setObjectName(QStringLiteral("SqliteSchemaTree"));
    m_schemaTree->setHeaderHidden(true);
    m_schemaTree->setColumnCount(2);
    m_schemaTree->header()->setStretchLastSection(false);
    m_schemaTree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_schemaTree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_schemaTree->setFrameShape(QFrame::NoFrame);
    m_schemaTree->setIndentation(14);
    m_schemaTree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_schemaTree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *item) {
        if (!item) {
            return;
        }
        const QString kind = item->data(0, ObjTypeRole).toString();
        const QString name = item->data(0, ObjNameRole).toString();
        if (kind == QLatin1String("table") || kind == QLatin1String("view")) {
            selectTableOrView(name, kind);
        } else if (kind == QLatin1String("index") || kind == QLatin1String("trigger")) {
            const QString ddl = item->data(0, ObjDdlRole).toString();
            if (m_ddlEdit) {
                m_ddlEdit->setPlainText(ddl.isEmpty() ? QStringLiteral("-- No DDL available for %1").arg(name) : ddl);
            }
            if (m_structTable) {
                m_structTable->setRowCount(0);
            }
            if (m_tabs) {
                m_tabs->setCurrentIndex(2);
            }
        }
    });
    connect(m_schemaTree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item) {
        if (!item) {
            return;
        }
        const QString kind = item->data(0, ObjTypeRole).toString();
        const QString name = item->data(0, ObjNameRole).toString();
        if ((kind == QLatin1String("table") || kind == QLatin1String("view")) && m_sqlEdit && m_tabs && m_tabs->currentIndex() == 1) {
            const QString autoSql = QStringLiteral("SELECT *\nFROM %1\nLIMIT 100;").arg(SqliteBackend::quoteIdent(name));
            m_lastAutoSql = autoSql;
            m_sqlEdit->setPlainText(autoSql);
            runSqlConsole();
        }
    });
    connect(m_schemaTree, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QTreeWidgetItem *item = m_schemaTree->itemAt(pos);
        if (!item) {
            return;
        }
        const QString kind = item->data(0, ObjTypeRole).toString();
        const QString name = item->data(0, ObjNameRole).toString();
        const QString ddl = item->data(0, ObjDdlRole).toString();
        if (name.isEmpty()) {
            return;
        }
        QMenu menu(this);
        if (kind == QLatin1String("table") || kind == QLatin1String("view")) {
            menu.addAction(QIcon::fromTheme(QStringLiteral("table")), QStringLiteral("Browse Data"), this, [this, name, kind]() {
                selectTableOrView(name, kind);
                m_tabs->setCurrentIndex(0);
            });
            menu.addAction(QIcon::fromTheme(QStringLiteral("system-run")), QStringLiteral("Query in SQL Console"), this, [this, name]() {
                if (m_sqlEdit) {
                    const QString autoSql = QStringLiteral("SELECT *\nFROM %1\nLIMIT 100;").arg(SqliteBackend::quoteIdent(name));
                    m_lastAutoSql = autoSql;
                    m_sqlEdit->setPlainText(autoSql);
                    m_tabs->setCurrentIndex(1);
                    runSqlConsole();
                }
            });
            menu.addSeparator();
        }
        menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy")), QStringLiteral("Copy Name"), this, [name]() {
            QApplication::clipboard()->setText(name);
        });
        if (!ddl.isEmpty()) {
            menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy")), QStringLiteral("Copy DDL"), this, [ddl]() {
                QApplication::clipboard()->setText(ddl);
            });
        }
        menu.exec(m_schemaTree->viewport()->mapToGlobal(pos));
    });
    sideLay->addWidget(m_schemaTree, 1);

    // Right Tabs
    m_tabs = new QTabWidget(mainSplit);
    m_tabs->setDocumentMode(true);

    // ── Tab 0: Data Browser ──────────────────────────────────────────────────
    auto *dataTab = new QWidget(m_tabs);
    auto *dataLay = new QVBoxLayout(dataTab);
    dataLay->setContentsMargins(6, 6, 6, 6);
    dataLay->setSpacing(6);

    auto *dataBar = new QHBoxLayout();
    dataBar->setSpacing(6);
    m_dataFilterEdit = new QLineEdit(dataTab);
    m_dataFilterEdit->setPlaceholderText(QStringLiteral("Filter rows across all columns…"));
    m_dataFilterEdit->setClearButtonEnabled(true);
    connect(m_dataFilterEdit, &QLineEdit::textChanged, this, [this]() { m_filterDebounce.start(); });
    dataBar->addWidget(m_dataFilterEdit, 1);

    m_clearSortBtn = new QToolButton(dataTab);
    m_clearSortBtn->setObjectName(QStringLiteral("SqliteToolBtn"));
    m_clearSortBtn->setText(QStringLiteral("Clear Sort"));
    m_clearSortBtn->setVisible(false);
    m_clearSortBtn->setCursor(Qt::PointingHandCursor);
    connect(m_clearSortBtn, &QToolButton::clicked, this, [this]() {
        m_sortColumn.clear();
        m_sortDesc = false;
        m_clearSortBtn->setVisible(false);
        m_dataTable->horizontalHeader()->setSortIndicatorShown(false);
        loadCurrentTablePage();
    });
    dataBar->addWidget(m_clearSortBtn);

    auto *expCsvBtn = new QToolButton(dataTab);
    expCsvBtn->setObjectName(QStringLiteral("SqliteToolBtn"));
    expCsvBtn->setIcon(QIcon::fromTheme(QStringLiteral("document-export")));
    expCsvBtn->setText(QStringLiteral("CSV"));
    expCsvBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    expCsvBtn->setToolTip(QStringLiteral("Export current page to CSV"));
    expCsvBtn->setCursor(Qt::PointingHandCursor);
    connect(expCsvBtn, &QToolButton::clicked, this, [this]() { exportData(m_dataCols, m_dataRows, false); });
    dataBar->addWidget(expCsvBtn);

    auto *expJsonBtn = new QToolButton(dataTab);
    expJsonBtn->setObjectName(QStringLiteral("SqliteToolBtn"));
    expJsonBtn->setIcon(QIcon::fromTheme(QStringLiteral("document-export")));
    expJsonBtn->setText(QStringLiteral("JSON"));
    expJsonBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    expJsonBtn->setToolTip(QStringLiteral("Export current page to JSON"));
    expJsonBtn->setCursor(Qt::PointingHandCursor);
    connect(expJsonBtn, &QToolButton::clicked, this, [this]() { exportData(m_dataCols, m_dataRows, true); });
    dataBar->addWidget(expJsonBtn);
    dataLay->addLayout(dataBar);

    auto *dataSplit = new QSplitter(Qt::Vertical, dataTab);

    m_dataTable = new QTableWidget(dataSplit);
    m_dataTable->setObjectName(QStringLiteral("SqliteDataTable"));
    m_dataTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_dataTable->setSelectionBehavior(QAbstractItemView::SelectItems);
    m_dataTable->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_dataTable->setAlternatingRowColors(false);
    m_dataTable->setWordWrap(false);
    m_dataTable->verticalHeader()->setDefaultSectionSize(25);
    m_dataTable->horizontalHeader()->setSectionsClickable(true);
    m_dataTable->horizontalHeader()->setStretchLastSection(true);
    m_dataTable->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_dataTable->horizontalHeader(), &QHeaderView::sectionClicked, this, [this](int colIdx) {
        if (colIdx < 0 || colIdx >= m_dataCols.size()) {
            return;
        }
        const QString colName = m_dataCols.at(colIdx);
        if (m_sortColumn == colName) {
            m_sortDesc = !m_sortDesc;
        } else {
            m_sortColumn = colName;
            m_sortDesc = false;
        }
        m_dataTable->horizontalHeader()->setSortIndicatorShown(true);
        m_dataTable->horizontalHeader()->setSortIndicator(colIdx, m_sortDesc ? Qt::DescendingOrder : Qt::AscendingOrder);
        m_clearSortBtn->setVisible(true);
        m_currentPage = 0;
        loadCurrentTablePage();
    });
    connect(m_dataTable, &QTableWidget::currentCellChanged, this, [this](int row, int col, int, int) {
        if (row >= 0 && row < m_dataRows.size() && col >= 0 && col < m_dataCols.size() && col < m_dataRows.at(row).size()) {
            updateCellInspector(m_dataRows.at(row).at(col), m_dataCols.at(col));
        }
    });
    connect(m_dataTable, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        showTableContextMenu(m_dataTable, m_dataCols, m_dataRows, pos);
    });

    // Cell Inspector drawer (auto-formats JSON & long text/BLOBs)
    auto *inspWidget = new QWidget(dataSplit);
    inspWidget->setObjectName(QStringLiteral("SqliteInspector"));
    auto *inspLay = new QVBoxLayout(inspWidget);
    inspLay->setContentsMargins(0, 4, 0, 0);
    inspLay->setSpacing(3);
    auto *inspHdr = new QHBoxLayout();
    m_inspectorTitleLbl = new QLabel(QStringLiteral("Cell Inspector — click any cell to inspect full text / JSON / BLOB"), inspWidget);
    m_inspectorTitleLbl->setObjectName(QStringLiteral("SqliteMetaLbl"));
    inspHdr->addWidget(m_inspectorTitleLbl, 1);
    auto *copyInspBtn = new QToolButton(inspWidget);
    copyInspBtn->setObjectName(QStringLiteral("SqliteToolBtn"));
    copyInspBtn->setIcon(QIcon::fromTheme(QStringLiteral("edit-copy")));
    copyInspBtn->setText(QStringLiteral("Copy"));
    copyInspBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    copyInspBtn->setCursor(Qt::PointingHandCursor);
    connect(copyInspBtn, &QToolButton::clicked, this, [this]() {
        if (m_inspectorEdit && !m_inspectorEdit->toPlainText().isEmpty()) {
            QApplication::clipboard()->setText(m_inspectorEdit->toPlainText());
            showToast(QStringLiteral("Copied cell value"));
        }
    });
    inspHdr->addWidget(copyInspBtn);
    inspLay->addLayout(inspHdr);

    m_inspectorEdit = new QPlainTextEdit(inspWidget);
    m_inspectorEdit->setObjectName(QStringLiteral("SqliteInspectorEdit"));
    m_inspectorEdit->setReadOnly(true);
    m_inspectorEdit->setMaximumHeight(140);
    m_inspectorEdit->setMinimumHeight(48);
    inspLay->addWidget(m_inspectorEdit);

    dataSplit->addWidget(m_dataTable);
    dataSplit->addWidget(inspWidget);
    dataSplit->setStretchFactor(0, 5);
    dataSplit->setStretchFactor(1, 1);
    dataLay->addWidget(dataSplit, 1);

    // Pagination bar
    auto *pageBar = new QHBoxLayout();
    pageBar->setSpacing(4);
    auto makeNavBtn = [dataTab](const QString &text, const QString &tip) {
        auto *b = new QToolButton(dataTab);
        b->setObjectName(QStringLiteral("SqliteToolBtn"));
        b->setText(text);
        b->setToolTip(tip);
        b->setCursor(Qt::PointingHandCursor);
        return b;
    };
    m_firstPageBtn = makeNavBtn(QStringLiteral("⏮"), QStringLiteral("First page"));
    m_prevPageBtn = makeNavBtn(QStringLiteral("◀"), QStringLiteral("Previous page"));
    m_nextPageBtn = makeNavBtn(QStringLiteral("▶"), QStringLiteral("Next page"));
    m_lastPageBtn = makeNavBtn(QStringLiteral("⏭"), QStringLiteral("Last page"));
    connect(m_firstPageBtn, &QToolButton::clicked, this, [this]() {
        m_currentPage = 0;
        loadCurrentTablePage();
    });
    connect(m_prevPageBtn, &QToolButton::clicked, this, [this]() {
        if (m_currentPage > 0) {
            --m_currentPage;
            loadCurrentTablePage();
        }
    });
    connect(m_nextPageBtn, &QToolButton::clicked, this, [this]() {
        const int totalPages = std::max(1, static_cast<int>((m_totalMatchingRows + m_pageSize - 1) / m_pageSize));
        if (m_currentPage + 1 < totalPages) {
            ++m_currentPage;
            loadCurrentTablePage();
        }
    });
    connect(m_lastPageBtn, &QToolButton::clicked, this, [this]() {
        const int totalPages = std::max(1, static_cast<int>((m_totalMatchingRows + m_pageSize - 1) / m_pageSize));
        m_currentPage = totalPages - 1;
        loadCurrentTablePage();
    });

    m_pageInfoLbl = new QLabel(QStringLiteral("Select a table"), dataTab);
    m_pageInfoLbl->setObjectName(QStringLiteral("SqliteMetaLbl"));

    m_pageSizeCombo = new QComboBox(dataTab);
    for (int sz : {50, 100, 200, 500, 1000}) {
        m_pageSizeCombo->addItem(QStringLiteral("%1 / page").arg(sz), sz);
    }
    m_pageSizeCombo->setCurrentIndex(2); // 200
    connect(m_pageSizeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (idx >= 0) {
            m_pageSize = m_pageSizeCombo->itemData(idx).toInt();
            m_currentPage = 0;
            loadCurrentTablePage();
        }
    });

    pageBar->addWidget(m_firstPageBtn);
    pageBar->addWidget(m_prevPageBtn);
    pageBar->addWidget(m_pageInfoLbl);
    pageBar->addWidget(m_nextPageBtn);
    pageBar->addWidget(m_lastPageBtn);
    pageBar->addStretch(1);
    pageBar->addWidget(m_pageSizeCombo);
    dataLay->addLayout(pageBar);

    m_tabs->addTab(dataTab, QIcon::fromTheme(QStringLiteral("table")), QStringLiteral("Data"));

    // ── Tab 1: SQL Console ───────────────────────────────────────────────────
    auto *sqlTab = new QWidget(m_tabs);
    auto *sqlLay = new QVBoxLayout(sqlTab);
    sqlLay->setContentsMargins(6, 6, 6, 6);
    sqlLay->setSpacing(6);

    auto *sqlBar = new QHBoxLayout();
    sqlBar->setSpacing(6);
    m_runSqlBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("media-playback-start")), QStringLiteral("Run (Ctrl+Enter)"), sqlTab);
    m_runSqlBtn->setObjectName(QStringLiteral("SqliteRunBtn"));
    m_runSqlBtn->setCursor(Qt::PointingHandCursor);
    connect(m_runSqlBtn, &QPushButton::clicked, this, &SqliteViewerWidget::runSqlConsole);
    sqlBar->addWidget(m_runSqlBtn);

    m_historyCombo = new QComboBox(sqlTab);
    m_historyCombo->setPlaceholderText(QStringLiteral("Query history…"));
    m_historyCombo->setMinimumWidth(180);
    m_historyCombo->setMaximumWidth(320);
    connect(m_historyCombo, QOverload<int>::of(&QComboBox::activated), this, [this](int idx) {
        if (idx >= 0 && idx < m_sqlHistory.size()) {
            m_sqlEdit->setPlainText(m_sqlHistory.at(idx));
        }
    });
    sqlBar->addWidget(m_historyCombo);

    m_sqlStatusLbl = new QLabel(sqlTab);
    m_sqlStatusLbl->setObjectName(QStringLiteral("SqliteMetaLbl"));
    sqlBar->addWidget(m_sqlStatusLbl, 1);

    auto *sqlCsvBtn = new QToolButton(sqlTab);
    sqlCsvBtn->setObjectName(QStringLiteral("SqliteToolBtn"));
    sqlCsvBtn->setText(QStringLiteral("CSV"));
    sqlCsvBtn->setCursor(Qt::PointingHandCursor);
    connect(sqlCsvBtn, &QToolButton::clicked, this, [this]() { exportData(m_sqlCols, m_sqlRows, false); });
    sqlBar->addWidget(sqlCsvBtn);

    auto *sqlJsonBtn = new QToolButton(sqlTab);
    sqlJsonBtn->setObjectName(QStringLiteral("SqliteToolBtn"));
    sqlJsonBtn->setText(QStringLiteral("JSON"));
    sqlJsonBtn->setCursor(Qt::PointingHandCursor);
    connect(sqlJsonBtn, &QToolButton::clicked, this, [this]() { exportData(m_sqlCols, m_sqlRows, true); });
    sqlBar->addWidget(sqlJsonBtn);
    sqlLay->addLayout(sqlBar);

    auto *sqlSplit = new QSplitter(Qt::Vertical, sqlTab);
    m_sqlEdit = new QPlainTextEdit(sqlSplit);
    m_sqlEdit->setObjectName(QStringLiteral("SqliteSqlEditor"));
    m_sqlEdit->setPlaceholderText(QStringLiteral("-- Write SQL here and press Ctrl+Enter to run\nSELECT name, type FROM sqlite_master;"));
    m_sqlEdit->installEventFilter(this);

    m_sqlHighlighter = new KSyntaxHighlighting::SyntaxHighlighter(m_sqlEdit->document());
    KSyntaxHighlighting::Definition sqlDef = m_hlRepo.definitionForName(QStringLiteral("SQL (SQLite)"));
    if (!sqlDef.isValid()) {
        sqlDef = m_hlRepo.definitionForName(QStringLiteral("SQL"));
    }
    if (sqlDef.isValid()) {
        m_sqlHighlighter->setDefinition(sqlDef);
    }

    m_sqlResultTable = new QTableWidget(sqlSplit);
    m_sqlResultTable->setObjectName(QStringLiteral("SqliteDataTable"));
    m_sqlResultTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_sqlResultTable->setAlternatingRowColors(false);
    m_sqlResultTable->setWordWrap(false);
    m_sqlResultTable->verticalHeader()->setDefaultSectionSize(25);
    m_sqlResultTable->horizontalHeader()->setStretchLastSection(true);
    m_sqlResultTable->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_sqlResultTable, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        showTableContextMenu(m_sqlResultTable, m_sqlCols, m_sqlRows, pos);
    });

    sqlSplit->addWidget(m_sqlEdit);
    sqlSplit->addWidget(m_sqlResultTable);
    sqlSplit->setStretchFactor(0, 1);
    sqlSplit->setStretchFactor(1, 2);
    sqlLay->addWidget(sqlSplit, 1);

    m_tabs->addTab(sqlTab, QIcon::fromTheme(QStringLiteral("utilities-terminal")), QStringLiteral("SQL Console"));

    // ── Tab 2: Structure & DDL ───────────────────────────────────────────────
    auto *structTab = new QWidget(m_tabs);
    auto *structLay = new QVBoxLayout(structTab);
    structLay->setContentsMargins(6, 6, 6, 6);
    structLay->setSpacing(6);

    auto *structSplit = new QSplitter(Qt::Vertical, structTab);
    m_structTable = new QTableWidget(structSplit);
    m_structTable->setObjectName(QStringLiteral("SqliteDataTable"));
    m_structTable->setColumnCount(6);
    m_structTable->setHorizontalHeaderLabels({QStringLiteral("#"),
                                              QStringLiteral("Column"),
                                              QStringLiteral("Type"),
                                              QStringLiteral("PK"),
                                              QStringLiteral("Not Null"),
                                              QStringLiteral("Default")});
    m_structTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_structTable->verticalHeader()->setVisible(false);
    m_structTable->horizontalHeader()->setStretchLastSection(true);

    m_ddlEdit = new QPlainTextEdit(structSplit);
    m_ddlEdit->setObjectName(QStringLiteral("SqliteSqlEditor"));
    m_ddlEdit->setReadOnly(true);
    m_ddlHighlighter = new KSyntaxHighlighting::SyntaxHighlighter(m_ddlEdit->document());
    if (sqlDef.isValid()) {
        m_ddlHighlighter->setDefinition(sqlDef);
    }

    structSplit->addWidget(m_structTable);
    structSplit->addWidget(m_ddlEdit);
    structSplit->setStretchFactor(0, 2);
    structSplit->setStretchFactor(1, 1);
    structLay->addWidget(structSplit, 1);

    m_tabs->addTab(structTab, QIcon::fromTheme(QStringLiteral("code-class")), QStringLiteral("Structure && DDL"));

    mainSplit->addWidget(sideWidget);
    mainSplit->addWidget(m_tabs);
    mainSplit->setStretchFactor(0, 0);
    mainSplit->setStretchFactor(1, 1);
    mainSplit->setSizes({245, 860});

    root->addWidget(mainSplit, 1);
}

void SqliteViewerWidget::openAndLoad(bool readOnly)
{
    m_readOnly = readOnly;
    if (m_modeBtn) {
        QSignalBlocker blk(m_modeBtn);
        m_modeBtn->setChecked(!m_readOnly);
        m_modeBtn->setText(m_readOnly ? QStringLiteral("Read-Only") : QStringLiteral("Read-Write"));
        m_modeBtn->setIcon(QIcon::fromTheme(m_readOnly ? QStringLiteral("object-locked") : QStringLiteral("object-unlocked")));
    }

    QString err;
    if (!m_backend.open(m_filePath, m_readOnly, &err)) {
        showToast(QStringLiteral("Failed to open SQLite database: %1").arg(err), true);
        return;
    }

    m_schema = m_backend.loadSchema();
    if (!m_schema.valid) {
        showToast(QStringLiteral("Schema error: %1").arg(m_schema.error), true);
        return;
    }

    QStringList metaParts;
    if (!m_schema.sqliteVersion.isEmpty()) {
        metaParts << QStringLiteral("SQLite %1").arg(m_schema.sqliteVersion);
    }
    metaParts << SqliteBackend::formatBytes(m_schema.fileSizeBytes);
    metaParts << QStringLiteral("%1 table%2").arg(m_schema.tables.size()).arg(m_schema.tables.size() == 1 ? QString() : QStringLiteral("s"));
    if (!m_schema.views.isEmpty()) {
        metaParts << QStringLiteral("%1 view%2").arg(m_schema.views.size()).arg(m_schema.views.size() == 1 ? QString() : QStringLiteral("s"));
    }
    if (!m_schema.journalMode.isEmpty()) {
        metaParts << m_schema.journalMode.toUpper();
    }
    if (m_metaLbl) {
        m_metaLbl->setText(metaParts.join(QStringLiteral(" · ")));
    }

    populateSchemaTree();

    // Auto-select previously selected table, or the first table/view
    if (!m_activeObjectName.isEmpty()) {
        selectTableOrView(m_activeObjectName, m_activeObjectType);
    } else if (!m_schema.tables.isEmpty()) {
        selectTableOrView(m_schema.tables.first().name, QStringLiteral("table"));
    } else if (!m_schema.views.isEmpty()) {
        selectTableOrView(m_schema.views.first().name, QStringLiteral("view"));
    }
}

void SqliteViewerWidget::reload()
{
    openAndLoad(m_readOnly);
}

void SqliteViewerWidget::populateSchemaTree()
{
    m_schemaTree->clear();
    const QString filter = m_schemaFilter ? m_schemaFilter->text().trimmed() : QString();

    QFont grpFont = font();
    grpFont.setBold(true);

    auto addGroup = [&](const QString &title, const QList<SqliteObjectInfo> &objs, const QString &iconName, bool expandByDefault) {
        QList<SqliteObjectInfo> matched;
        for (const SqliteObjectInfo &o : objs) {
            if (filter.isEmpty() || o.name.contains(filter, Qt::CaseInsensitive)) {
                matched.append(o);
            } else {
                for (const SqliteColumnInfo &c : o.columns) {
                    if (c.name.contains(filter, Qt::CaseInsensitive)) {
                        matched.append(o);
                        break;
                    }
                }
            }
        }
        if (matched.isEmpty() && !filter.isEmpty()) {
            return;
        }
        auto *grp = new QTreeWidgetItem(m_schemaTree, {QStringLiteral("%1 (%2)").arg(title).arg(matched.size()), QString()});
        grp->setFont(0, grpFont);
        grp->setExpanded(expandByDefault || !filter.isEmpty());

        const QIcon objIc = QIcon::fromTheme(iconName);
        for (const SqliteObjectInfo &o : matched) {
            const QString cntStr = (o.rowCount >= 0) ? QString::number(o.rowCount) : QString();
            auto *item = new QTreeWidgetItem(grp, {o.name, cntStr});
            item->setIcon(0, objIc);
            item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
            item->setData(0, ObjTypeRole, o.type);
            item->setData(0, ObjNameRole, o.name);
            item->setData(0, ObjDdlRole, o.ddl);
            item->setToolTip(0, o.ddl.isEmpty() ? o.name : o.ddl);

            for (const SqliteColumnInfo &c : o.columns) {
                QString meta = c.type.isEmpty() ? QStringLiteral("ANY") : c.type;
                if (c.primaryKey) {
                    meta += QStringLiteral(" · PK");
                }
                auto *colItem = new QTreeWidgetItem(item, {c.name, meta});
                colItem->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
                colItem->setData(0, ObjTypeRole, o.type);
                colItem->setData(0, ObjNameRole, o.name);
                QColor muted = m_fgCol;
                muted.setAlpha(155);
                colItem->setForeground(1, muted);
            }
        }
    };

    addGroup(QStringLiteral("TABLES"), m_schema.tables, QStringLiteral("table"), true);
    if (!m_schema.views.isEmpty()) {
        addGroup(QStringLiteral("VIEWS"), m_schema.views, QStringLiteral("view-list-details"), true);
    }
    if (!m_schema.indexes.isEmpty()) {
        addGroup(QStringLiteral("INDEXES"), m_schema.indexes, QStringLiteral("view-sort"), false);
    }
    if (!m_schema.triggers.isEmpty()) {
        addGroup(QStringLiteral("TRIGGERS"), m_schema.triggers, QStringLiteral("system-run"), false);
    }
}

void SqliteViewerWidget::selectTableOrView(const QString &name, const QString &kind)
{
    m_activeObjectName = name;
    m_activeObjectType = kind;
    m_currentPage = 0;
    m_sortColumn.clear();
    m_sortDesc = false;
    if (m_clearSortBtn) {
        m_clearSortBtn->setVisible(false);
    }
    if (m_dataTable) {
        m_dataTable->horizontalHeader()->setSortIndicatorShown(false);
    }
    if (m_dataFilterEdit) {
        m_dataFilterEdit->setPlaceholderText(QStringLiteral("Filter rows in %1…").arg(name));
    }

    // Update Structure & DDL tab
    const auto &list = (kind == QLatin1String("view")) ? m_schema.views : m_schema.tables;
    for (const SqliteObjectInfo &obj : list) {
        if (obj.name == name) {
            m_structTable->setRowCount(obj.columns.size());
            for (int i = 0; i < obj.columns.size(); ++i) {
                const SqliteColumnInfo &c = obj.columns.at(i);
                m_structTable->setItem(i, 0, new QTableWidgetItem(QString::number(c.cid)));
                m_structTable->setItem(i, 1, new QTableWidgetItem(c.name));
                m_structTable->setItem(i, 2, new QTableWidgetItem(c.type));
                m_structTable->setItem(i, 3, new QTableWidgetItem(c.primaryKey ? QStringLiteral("PK") : QString()));
                m_structTable->setItem(i, 4, new QTableWidgetItem(c.notNull ? QStringLiteral("YES") : QString()));
                m_structTable->setItem(i, 5, new QTableWidgetItem(c.defaultValue));
            }
            m_structTable->resizeColumnsToContents();
            m_ddlEdit->setPlainText(obj.ddl);
            break;
        }
    }

    // Sync SQL Console query with the clicked table (unless the user edited a custom query)
    if (m_sqlEdit) {
        const QString curText = m_sqlEdit->toPlainText().trimmed();
        const bool isAutoOrEmpty = curText.isEmpty() || curText == m_lastAutoSql.trimmed();
        if (isAutoOrEmpty) {
            const QString autoSql = QStringLiteral("SELECT *\nFROM %1\nLIMIT 100;").arg(SqliteBackend::quoteIdent(name));
            m_lastAutoSql = autoSql;
            m_sqlEdit->setPlainText(autoSql);
            if (m_tabs && m_tabs->currentIndex() == 1) {
                runSqlConsole();
            }
        }
    }

    loadCurrentTablePage();
}

void SqliteViewerWidget::loadCurrentTablePage()
{
    if (m_activeObjectName.isEmpty() || !m_backend.isOpen()) {
        return;
    }
    const QString filter = m_dataFilterEdit ? m_dataFilterEdit->text() : QString();
    const SqliteQueryResult res = m_backend.loadTablePage(m_activeObjectName, m_currentPage, m_pageSize, filter, m_sortColumn, m_sortDesc);
    if (!res.ok) {
        showToast(res.error, true);
        return;
    }

    m_totalMatchingRows = res.totalMatchingRows >= 0 ? res.totalMatchingRows : res.rows.size();
    populateDataTable(m_dataTable, res, &m_dataRows, &m_dataCols);
    updatePaginationControls();
    if (m_pageInfoLbl) {
        const int totalPages = std::max(1, static_cast<int>((m_totalMatchingRows + m_pageSize - 1) / m_pageSize));
        m_pageInfoLbl->setText(QStringLiteral("Page %1 / %2 · %3 row%4 (%5 ms)")
                                   .arg(m_currentPage + 1)
                                   .arg(totalPages)
                                   .arg(m_totalMatchingRows)
                                   .arg(m_totalMatchingRows == 1 ? QString() : QStringLiteral("s"))
                                   .arg(res.elapsedMs, 0, 'f', 1));
    }
}

void SqliteViewerWidget::populateDataTable(QTableWidget *table,
                                           const SqliteQueryResult &res,
                                           QList<QVariantList> *storeRows,
                                           QStringList *storeCols)
{
    *storeCols = res.columns;
    *storeRows = res.rows;

    table->setUpdatesEnabled(false);
    table->clearContents();
    table->setColumnCount(res.columns.size());
    table->setHorizontalHeaderLabels(res.columns);
    table->setRowCount(res.rows.size());

    QFont nullFont = font();
    nullFont.setItalic(true);
    QColor nullCol = m_fgCol;
    nullCol.setAlpha(115);
    QColor blobCol(QStringLiteral("#a78bfa"));

    for (int r = 0; r < res.rows.size(); ++r) {
        const QVariantList &row = res.rows.at(r);
        for (int c = 0; c < res.columns.size() && c < row.size(); ++c) {
            const QVariant &v = row.at(c);
            auto *item = new QTableWidgetItem(SqliteBackend::formatCellDisplay(v));
            if (!v.isValid() || v.isNull()) {
                item->setFont(nullFont);
                item->setForeground(nullCol);
            } else if (v.typeId() == QMetaType::QByteArray) {
                item->setForeground(blobCol);
            } else if (isNumericVariant(v)) {
                item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            }
            table->setItem(r, c, item);
        }
    }

    table->resizeColumnsToContents();
    for (int c = 0; c < table->columnCount(); ++c) {
        if (table->columnWidth(c) > 280) {
            table->setColumnWidth(c, 280);
        } else if (table->columnWidth(c) < 64) {
            table->setColumnWidth(c, 64);
        }
    }
    table->setUpdatesEnabled(true);
}

void SqliteViewerWidget::updateCellInspector(const QVariant &value, const QString &colName)
{
    if (!m_inspectorEdit || !m_inspectorTitleLbl) {
        return;
    }
    if (!value.isValid() || value.isNull()) {
        m_inspectorTitleLbl->setText(QStringLiteral("Cell Inspector · %1 (NULL)").arg(colName));
        m_inspectorEdit->setPlainText(QStringLiteral("NULL"));
        return;
    }
    if (value.typeId() == QMetaType::QByteArray) {
        const QByteArray ba = value.toByteArray();
        m_inspectorTitleLbl->setText(QStringLiteral("Cell Inspector · %1 (BLOB · %2)").arg(colName, SqliteBackend::formatBytes(ba.size())));
        const QByteArray preview = ba.left(512).toHex(' ');
        m_inspectorEdit->setPlainText(QString::fromLatin1(preview) + (ba.size() > 512 ? QStringLiteral("\n… [truncated]") : QString()));
        return;
    }

    const QString text = value.toString();
    const QString trimmed = text.trimmed();
    if ((trimmed.startsWith(QLatin1Char('{')) && trimmed.endsWith(QLatin1Char('}')))
        || (trimmed.startsWith(QLatin1Char('[')) && trimmed.endsWith(QLatin1Char(']')))) {
        const QJsonDocument doc = QJsonDocument::fromJson(trimmed.toUtf8());
        if (!doc.isNull()) {
            m_inspectorTitleLbl->setText(QStringLiteral("Cell Inspector · %1 (JSON · %2 chars)").arg(colName).arg(text.size()));
            m_inspectorEdit->setPlainText(QString::fromUtf8(doc.toJson(QJsonDocument::Indented)));
            return;
        }
    }
    m_inspectorTitleLbl->setText(QStringLiteral("Cell Inspector · %1 (%2 chars)").arg(colName).arg(text.size()));
    m_inspectorEdit->setPlainText(text);
}

void SqliteViewerWidget::updatePaginationControls()
{
    const int totalPages = std::max(1, static_cast<int>((m_totalMatchingRows + m_pageSize - 1) / m_pageSize));
    if (m_firstPageBtn) {
        m_firstPageBtn->setEnabled(m_currentPage > 0);
    }
    if (m_prevPageBtn) {
        m_prevPageBtn->setEnabled(m_currentPage > 0);
    }
    if (m_nextPageBtn) {
        m_nextPageBtn->setEnabled(m_currentPage + 1 < totalPages);
    }
    if (m_lastPageBtn) {
        m_lastPageBtn->setEnabled(m_currentPage + 1 < totalPages);
    }
}

void SqliteViewerWidget::runSqlConsole()
{
    if (!m_sqlEdit) {
        return;
    }
    const QString sql = m_sqlEdit->textCursor().hasSelection()
        ? m_sqlEdit->textCursor().selectedText().replace(QChar(0x2029), QLatin1Char('\n'))
        : m_sqlEdit->toPlainText();

    const SqliteQueryResult res = m_backend.executeSql(sql, 5000);
    if (!res.ok) {
        m_sqlStatusLbl->setText(QStringLiteral("Error: %1").arg(res.error));
        showToast(res.error, true);
        return;
    }

    const QString compactHist = sql.trimmed().simplified();
    if (!compactHist.isEmpty() && !m_sqlHistory.contains(sql.trimmed())) {
        m_sqlHistory.prepend(sql.trimmed());
        if (m_sqlHistory.size() > 25) {
            m_sqlHistory.removeLast();
        }
        m_historyCombo->clear();
        for (const QString &q : m_sqlHistory) {
            QString label = q.simplified();
            if (label.size() > 60) {
                label = label.left(58) + QStringLiteral("…");
            }
            m_historyCombo->addItem(label);
        }
    }

    if (res.isSelect) {
        populateDataTable(m_sqlResultTable, res, &m_sqlRows, &m_sqlCols);
        m_sqlStatusLbl->setText(QStringLiteral("%1 row%2%3 · %4 ms")
                                    .arg(res.rows.size())
                                    .arg(res.rows.size() == 1 ? QString() : QStringLiteral("s"))
                                    .arg(res.truncated ? QStringLiteral(" (capped at 5000)") : QString())
                                    .arg(res.elapsedMs, 0, 'f', 1));
    } else {
        m_sqlStatusLbl->setText(QStringLiteral("OK · %1 row%2 affected · %3 ms")
                                    .arg(res.affectedRows)
                                    .arg(res.affectedRows == 1 ? QString() : QStringLiteral("s"))
                                    .arg(res.elapsedMs, 0, 'f', 1));
        showToast(QStringLiteral("Statement executed (%1 rows affected)").arg(res.affectedRows));
        // Refresh schema & table view after write statements
        reload();
    }
}

void SqliteViewerWidget::exportData(const QStringList &cols, const QList<QVariantList> &rows, bool asJson)
{
    if (cols.isEmpty()) {
        showToast(QStringLiteral("No data to export."), true);
        return;
    }
    const QString ext = asJson ? QStringLiteral("json") : QStringLiteral("csv");
    const QString suggested = QFileInfo(m_filePath).absolutePath() + QLatin1Char('/')
        + (m_activeObjectName.isEmpty() ? QStringLiteral("query_result") : m_activeObjectName)
        + QLatin1Char('.') + ext;
    const QString outPath = QFileDialog::getSaveFileName(
        this,
        asJson ? QStringLiteral("Export as JSON") : QStringLiteral("Export as CSV"),
        suggested,
        asJson ? QStringLiteral("JSON Files (*.json)") : QStringLiteral("CSV Files (*.csv)"));
    if (outPath.isEmpty()) {
        return;
    }

    QFile f(outPath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        showToast(QStringLiteral("Could not write '%1'.").arg(outPath), true);
        return;
    }
    const QString content = asJson ? SqliteBackend::exportJson(cols, rows) : SqliteBackend::exportCsv(cols, rows);
    f.write(content.toUtf8());
    f.close();
    showToast(QStringLiteral("Exported %1 rows to %2").arg(rows.size()).arg(QFileInfo(outPath).fileName()));
}

void SqliteViewerWidget::showTableContextMenu(QTableWidget *table,
                                              const QStringList &cols,
                                              const QList<QVariantList> &rows,
                                              const QPoint &pos)
{
    const QModelIndex idx = table->indexAt(pos);
    if (!idx.isValid() || idx.row() >= rows.size() || idx.column() >= cols.size()) {
        return;
    }
    const QVariant val = rows.at(idx.row()).at(idx.column());
    const QVariantList rowData = rows.at(idx.row());

    QMenu menu(this);
    menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy")), QStringLiteral("Copy Cell Value"), this, [this, val]() {
        const QString txt = val.isNull() ? QStringLiteral("NULL")
            : (val.typeId() == QMetaType::QByteArray ? QString::fromLatin1(val.toByteArray().toHex()) : val.toString());
        QApplication::clipboard()->setText(txt);
        showToast(QStringLiteral("Copied cell value"));
    });
    menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy")), QStringLiteral("Copy Row as JSON"), this, [this, cols, rowData]() {
        QApplication::clipboard()->setText(SqliteBackend::exportJson(cols, {rowData}));
        showToast(QStringLiteral("Copied row as JSON"));
    });
    menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy")), QStringLiteral("Copy Row as CSV"), this, [this, cols, rowData]() {
        QApplication::clipboard()->setText(SqliteBackend::exportCsv(cols, {rowData}));
        showToast(QStringLiteral("Copied row as CSV"));
    });
    menu.exec(table->viewport()->mapToGlobal(pos));
}

void SqliteViewerWidget::showToast(const QString &msg, bool isError)
{
    if (!m_toastLbl) {
        return;
    }
    m_toastLbl->setStyleSheet(isError
                                  ? QStringLiteral("background-color: rgba(239,68,68,0.22); color: #fca5a5; padding: 5px 10px;")
                                  : QStringLiteral("background-color: rgba(52,211,153,0.18); color: #6ee7b7; padding: 5px 10px;"));
    m_toastLbl->setText(msg);
    m_toastLbl->setVisible(true);
    m_toastTimer.start();
}

void SqliteViewerWidget::applyEditorTheme(const KSyntaxHighlighting::Theme &theme)
{
    if (theme.isValid()) {
        m_editorTheme = theme;
    }
    applyNativeStylesheet();
    applySqlCodeColors();
}

void SqliteViewerWidget::applySqlCodeColors()
{
    const QFont mono = resolveEditorMonoFont();
    const QColor codeBg = m_editorTheme.isValid()
        ? QColor(m_editorTheme.editorColor(KSyntaxHighlighting::Theme::BackgroundColor))
        : m_bgCol;
    const QColor codeFg = m_editorTheme.isValid()
        ? QColor(m_editorTheme.textColor(KSyntaxHighlighting::Theme::Normal))
        : m_fgCol;

    const QString codeQss = QStringLiteral(
                                "QPlainTextEdit { background-color: %1; color: %2; border: 1px solid %3; border-radius: 4px; padding: 6px; }")
                                .arg(codeBg.name(), codeFg.name(), m_borderCol.name());

    if (m_sqlEdit) {
        m_sqlEdit->setFont(mono);
        m_sqlEdit->setStyleSheet(codeQss);
    }
    if (m_ddlEdit) {
        m_ddlEdit->setFont(mono);
        m_ddlEdit->setStyleSheet(codeQss);
    }
    if (m_inspectorEdit) {
        m_inspectorEdit->setFont(mono);
        m_inspectorEdit->setStyleSheet(codeQss);
    }
    if (m_sqlHighlighter && m_editorTheme.isValid()) {
        m_sqlHighlighter->setTheme(m_editorTheme);
        m_sqlHighlighter->rehighlight();
    }
    if (m_ddlHighlighter && m_editorTheme.isValid()) {
        m_ddlHighlighter->setTheme(m_editorTheme);
        m_ddlHighlighter->rehighlight();
    }
}

void SqliteViewerWidget::applyNativeStylesheet()
{
    if (m_applyingStyle) {
        return;
    }
    m_applyingStyle = true;

    const QPalette pal = QApplication::palette();
    const QColor winBg = pal.color(QPalette::Window);
    const QColor baseBg = pal.color(QPalette::Base);
    const QColor btnBg = pal.color(QPalette::Button);
    const QColor midCol = pal.color(QPalette::Mid);
    const QColor txtCol = pal.color(QPalette::WindowText);
    const QColor hiCol = pal.color(QPalette::Highlight);

    m_isDark = winBg.lightness() < 128;
    m_panelCol = winBg.isValid() ? winBg : m_panelCol;
    m_bgCol = baseBg.isValid() ? baseBg : m_bgCol;
    m_buttonCol = btnBg.isValid() ? btnBg : m_buttonCol;
    m_fgCol = txtCol.isValid() ? txtCol : m_fgCol;
    m_borderCol = midCol.isValid() ? blendColors(m_panelCol, midCol, 0.72) : blendColors(m_panelCol, m_fgCol, 0.16);
    m_accentCol = hiCol.isValid() ? hiCol : m_accentCol;

    const QString mutedRgba = QStringLiteral("rgba(%1,%2,%3,0.65)").arg(m_fgCol.red()).arg(m_fgCol.green()).arg(m_fgCol.blue());
    const QString scrollThumb = m_isDark ? QStringLiteral("rgba(239,240,241,0.22)") : QStringLiteral("rgba(35,38,41,0.22)");

    setStyleSheet(QStringLiteral(
                      "#KateSqliteViewer { background-color: %1; color: %2; }"
                      "#SqliteHeader { background-color: %1; border-bottom: 1px solid %3; }"
                      "#SqliteSidebar { background-color: %1; border-right: 1px solid %3; }"
                      "#SqliteMetaLbl { color: %6; }"
                      "#SqliteModeBtn { background-color: %4; color: %2; border: 1px solid %3; border-radius: 5px; padding: 3px 9px; font-weight: 600; }"
                      "#SqliteModeBtn:checked { background-color: rgba(251,191,36,0.18); color: #fbbf24; border-color: rgba(251,191,36,0.45); }"
                      "#SqliteToolBtn { background-color: %4; color: %2; border: 1px solid %3; border-radius: 4px; padding: 3px 8px; }"
                      "#SqliteToolBtn:hover { border-color: %5; background-color: rgba(%7,%8,%9,0.18); }"
                      "#SqliteRunBtn { background-color: rgba(%7,%8,%9,0.22); color: %2; border: 1px solid %5; border-radius: 4px; padding: 4px 12px; font-weight: 600; }"
                      "#SqliteRunBtn:hover { background-color: rgba(%7,%8,%9,0.34); }"
                      "QTabWidget::pane { border: 0; background-color: %1; }"
                      "QTabBar { background-color: %1; border-bottom: 1px solid %3; }"
                      "QTabBar::tab { background: transparent; color: %2; padding: 6px 12px; border: 0; border-bottom: 2px solid transparent; }"
                      "QTabBar::tab:selected { border-bottom: 2px solid %5; font-weight: 600; }"
                      "QTreeWidget#SqliteSchemaTree { background-color: %10; color: %2; border: 1px solid %3; border-radius: 4px; outline: 0; }"
                      "QTableWidget#SqliteDataTable { background-color: %10; color: %2; gridline-color: %3; border: 1px solid %3; border-radius: 4px; selection-background-color: rgba(%7,%8,%9,0.28); selection-color: %2; outline: 0; }"
                      "QHeaderView::section { background-color: %1; color: %2; border: 0; border-right: 1px solid %3; border-bottom: 1px solid %3; padding: 4px 8px; font-weight: 600; }"
                      "QLineEdit, QComboBox { background-color: %10; color: %2; border: 1px solid %3; border-radius: 4px; padding: 3px 7px; }"
                      "QLineEdit:focus, QComboBox:focus { border-color: %5; }"
                      "QSplitter::handle { background-color: %3; width: 2px; height: 2px; }"
                      "QScrollBar:vertical { background: transparent; width: 8px; margin: 2px; }"
                      "QScrollBar::handle:vertical { background: %11; border-radius: 4px; min-height: 24px; }"
                      "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }"
                      "QScrollBar:horizontal { background: transparent; height: 8px; margin: 2px; }"
                      "QScrollBar::handle:horizontal { background: %11; border-radius: 4px; min-width: 24px; }"
                      "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0px; }")
                      .arg(m_panelCol.name(),
                           m_fgCol.name(),
                           m_borderCol.name(),
                           m_buttonCol.name(),
                           m_accentCol.name(),
                           mutedRgba,
                           QString::number(m_accentCol.red()),
                           QString::number(m_accentCol.green()),
                           QString::number(m_accentCol.blue()),
                           m_bgCol.name(),
                           scrollThumb));

    m_applyingStyle = false;
}
