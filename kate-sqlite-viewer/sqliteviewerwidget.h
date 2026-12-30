#pragma once

#include "sqlitebackend.h"

#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/Theme>
#include <QColor>
#include <QFileSystemWatcher>
#include <QTimer>
#include <QWidget>

namespace KSyntaxHighlighting {
class SyntaxHighlighter;
}

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;
class QTabWidget;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

class SqliteViewerWidget : public QWidget {
    Q_OBJECT
public:
    explicit SqliteViewerWidget(const QString &filePath, QWidget *parent = nullptr);
    ~SqliteViewerWidget() override;

    QString filePath() const { return m_filePath; }
    void reload();
    void applyEditorTheme(const KSyntaxHighlighting::Theme &theme);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    void setupUi();
    void applyNativeStylesheet();
    void applySqlCodeColors();
    void watchDatabaseFiles();

    void openAndLoad(bool readOnly);
    void populateSchemaTree();
    void selectTableOrView(const QString &name, const QString &kind);
    void loadCurrentTablePage();
    void populateDataTable(QTableWidget *table, const SqliteQueryResult &res, QList<QVariantList> *storeRows, QStringList *storeCols);
    void updateCellInspector(const QVariant &value, const QString &colName);
    void updatePaginationControls();

    void runSqlConsole();
    void exportData(const QStringList &cols, const QList<QVariantList> &rows, bool asJson);
    void showTableContextMenu(QTableWidget *table, const QStringList &cols, const QList<QVariantList> &rows, const QPoint &pos);
    void showToast(const QString &msg, bool isError = false);

    QString m_filePath;
    SqliteBackend m_backend;
    SqliteSchema m_schema;
    bool m_readOnly = true;

    QString m_activeObjectName;
    QString m_activeObjectType;
    int m_currentPage = 0;
    int m_pageSize = 200;
    qint64 m_totalMatchingRows = 0;
    QString m_sortColumn;
    bool m_sortDesc = false;

    QStringList m_dataCols;
    QList<QVariantList> m_dataRows;
    QStringList m_sqlCols;
    QList<QVariantList> m_sqlRows;
    QStringList m_sqlHistory;
    QString m_lastAutoSql;

    QFileSystemWatcher m_watcher;
    QTimer m_watchDebounce;
    QTimer m_filterDebounce;
    QTimer m_toastTimer;

    // Header
    QLabel *m_titleLbl = nullptr;
    QLabel *m_metaLbl = nullptr;
    QToolButton *m_modeBtn = nullptr;
    QToolButton *m_reloadBtn = nullptr;
    QLabel *m_toastLbl = nullptr;

    // Left Schema Sidebar
    QLineEdit *m_schemaFilter = nullptr;
    QTreeWidget *m_schemaTree = nullptr;

    // Right Tabs
    QTabWidget *m_tabs = nullptr;

    // Tab 0: Data
    QLineEdit *m_dataFilterEdit = nullptr;
    QToolButton *m_clearSortBtn = nullptr;
    QTableWidget *m_dataTable = nullptr;
    QLabel *m_inspectorTitleLbl = nullptr;
    QPlainTextEdit *m_inspectorEdit = nullptr;
    QToolButton *m_prevPageBtn = nullptr;
    QToolButton *m_firstPageBtn = nullptr;
    QToolButton *m_nextPageBtn = nullptr;
    QToolButton *m_lastPageBtn = nullptr;
    QLabel *m_pageInfoLbl = nullptr;
    QComboBox *m_pageSizeCombo = nullptr;

    // Tab 1: SQL Console
    QPlainTextEdit *m_sqlEdit = nullptr;
    QPushButton *m_runSqlBtn = nullptr;
    QComboBox *m_historyCombo = nullptr;
    QLabel *m_sqlStatusLbl = nullptr;
    QTableWidget *m_sqlResultTable = nullptr;

    // Tab 2: Structure / DDL
    QTableWidget *m_structTable = nullptr;
    QPlainTextEdit *m_ddlEdit = nullptr;

    // Syntax highlighting (strictly for SQL editor + DDL viewer)
    KSyntaxHighlighting::Repository m_hlRepo;
    KSyntaxHighlighting::Theme m_editorTheme;
    KSyntaxHighlighting::SyntaxHighlighter *m_sqlHighlighter = nullptr;
    KSyntaxHighlighting::SyntaxHighlighter *m_ddlHighlighter = nullptr;

    // Native Kate QPalette colors
    bool m_applyingStyle = false;
    QColor m_bgCol = QColor(QStringLiteral("#1b1e20"));
    QColor m_panelCol = QColor(QStringLiteral("#232629"));
    QColor m_buttonCol = QColor(QStringLiteral("#31363b"));
    QColor m_borderCol = QColor(QStringLiteral("#3b4045"));
    QColor m_fgCol = QColor(QStringLiteral("#eff0f1"));
    QColor m_accentCol = QColor(QStringLiteral("#3daee9"));
    bool m_isDark = true;
};
