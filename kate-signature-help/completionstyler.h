#pragma once

#include <QColor>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStyledItemDelegate>

class QAbstractItemDelegate;
class QTreeView;
class QWidget;

namespace KTextEditor {
class MainWindow;
}

class CompletionItemDelegate : public QStyledItemDelegate {
    Q_OBJECT
public:
    struct ParsedEntry {
        QString symbol;
        QString args;
        QString detail;
        bool isKindPill = false;
    };

    explicit CompletionItemDelegate(QObject *parent = nullptr);

    void setPaletteColors(const QColor &fg, const QColor &panelBg, const QColor &border, const QColor &accent, bool isDark);

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;

    static ParsedEntry parseDisplayText(const QString &rawText);
    static QString cleanDetail(const QString &symbolName, const QString &rawDetail, bool *isKindPillOut = nullptr);
    static QColor kindPillColor(const QString &kindTag);

private:
    int paintDetailBadge(QPainter *painter,
                         const QRect &rowRect,
                         const QFont &baseFont,
                         const QString &detail,
                         bool isPill,
                         bool selected,
                         int maxWidth) const;

    QColor m_fg = QColor(QStringLiteral("#eff0f1"));
    QColor m_panelBg = QColor(QStringLiteral("#232629"));
    QColor m_border = QColor(QStringLiteral("#3b4045"));
    QColor m_accent = QColor(QStringLiteral("#3daee9"));
    bool m_isDark = true;
};

class CompletionStyler : public QObject {
    Q_OBJECT
public:
    explicit CompletionStyler(KTextEditor::MainWindow *mainWindow, QObject *parent = nullptr);
    ~CompletionStyler() override;

    void setEnabled(bool enabled);
    bool isEnabled() const { return m_enabled; }
    void scanExistingWidgets();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void styleCompletionWidget(QWidget *cw);
    void styleDocTip(QWidget *tip);
    void restoreAll();
    void refreshPalette();

    QPointer<KTextEditor::MainWindow> m_mainWindow;
    QPointer<QWidget> m_hostWindow;
    bool m_enabled = true;

    struct StyledTree {
        QPointer<QTreeView> tree;
        QPointer<QAbstractItemDelegate> originalDelegate;
        QPointer<CompletionItemDelegate> customDelegate;
        bool originalAltRows = true;
    };
    QHash<QWidget *, StyledTree> m_styledWidgets;
    QList<QPointer<QWidget>> m_styledDocTips;

    QColor m_fgCol = QColor(QStringLiteral("#eff0f1"));
    QColor m_panelCol = QColor(QStringLiteral("#232629"));
    QColor m_bgCol = QColor(QStringLiteral("#1b1e20"));
    QColor m_borderCol = QColor(QStringLiteral("#3b4045"));
    QColor m_accentCol = QColor(QStringLiteral("#3daee9"));
    bool m_isDark = true;
};
