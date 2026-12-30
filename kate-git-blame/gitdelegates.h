#pragma once

#include "gitengine.h"
#include "gitgraph.h"

#include <QColor>
#include <QIcon>
#include <QList>
#include <QMimeDatabase>
#include <QStyledItemDelegate>

namespace GitLensRoles {
constexpr int CommitIndex = Qt::UserRole + 10;
constexpr int ItemKind = Qt::UserRole + 20;     // "group", "folder", "file", "branch", "remote", "tag", "stash"
constexpr int ItemPath = Qt::UserRole + 21;     // Repo-relative path
constexpr int ItemDisplay = Qt::UserRole + 22;  // Primary label (filename or compact folder)
constexpr int ItemSubtext = Qt::UserRole + 23;  // Dimmed dir path or subtitle
constexpr int ItemStatus = Qt::UserRole + 24;   // "M", "A", "D", "R", "U"
constexpr int ItemCount = Qt::UserRole + 25;    // Badge count for groups/folders
constexpr int ItemStaged = Qt::UserRole + 26;
constexpr int ItemUntracked = Qt::UserRole + 27;
constexpr int ItemIns = Qt::UserRole + 28;
constexpr int ItemDel = Qt::UserRole + 29;
constexpr int RefName = Qt::UserRole + 30;
constexpr int RefHash = Qt::UserRole + 31;
} // namespace GitLensRoles

// Clean VS Code-style delegate for Changes tree & Commit Changed Files tree:
// - Styled section headers with rounded count pills
// - Compact folder rows with folder icon & file count
// - File rows with MIME file icon, bright filename, muted directory path,
//   colored status badge pill (U/M/A/D/R), optional +ins/-del stat chips,
//   and interactive hover quick-action buttons (👁 View Diff, + Stage, - Unstage, ↶ Discard).
class GitFileRowDelegate : public QStyledItemDelegate {
    Q_OBJECT
public:
    explicit GitFileRowDelegate(bool enableStagingActions, QObject *parent = nullptr);

    void setThemeColors(const QColor &fg, const QColor &bg, const QColor &panel, const QColor &border, const QColor &accent, bool isDark);

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    bool editorEvent(QEvent *event, QAbstractItemModel *model, const QStyleOptionViewItem &option, const QModelIndex &index) override;
    bool helpEvent(QHelpEvent *event, QAbstractItemView *view, const QStyleOptionViewItem &option, const QModelIndex &index) override;
    bool consumeHandledClick();

Q_SIGNALS:
    void viewDiffClicked(const QString &relPath, bool staged);
    void stageClicked(const QString &relPath);
    void unstageClicked(const QString &relPath);
    void discardClicked(const QString &relPath, bool isUntracked);

private:
    QIcon iconForFile(const QString &fileName) const;
    static QColor colorForStatus(const QString &status);
    QRect primaryActionRect(const QRect &rowRect) const;
    QRect secondaryActionRect(const QRect &rowRect) const;
    QRect viewDiffActionRect(const QRect &rowRect, bool staged) const;

    bool m_enableStagingActions = false;
    bool m_handledActionClick = false;
    mutable QMimeDatabase m_mimeDb;
    QColor m_fg = QColor(QStringLiteral("#dbe4f0"));
    QColor m_bg = QColor(QStringLiteral("#0f1419"));
    QColor m_panel = QColor(QStringLiteral("#171d26"));
    QColor m_border = QColor(QStringLiteral("#2a3444"));
    QColor m_accent = QColor(QStringLiteral("#4fc1ff"));
    bool m_isDark = true;
};

// Modern two-row delegate for File / Line History list (colored timeline dot + summary + author/age + SHA pill)
class GitHistoryDelegate : public QStyledItemDelegate {
public:
    explicit GitHistoryDelegate(const QList<GitCommit> *commits, QObject *parent = nullptr);

    void setThemeColors(const QColor &fg, const QColor &bg, const QColor &accent, bool isDark);

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;

private:
    const QList<GitCommit> *m_commits = nullptr;
    QColor m_fg = QColor(QStringLiteral("#dbe4f0"));
    QColor m_bg = QColor(QStringLiteral("#0f1419"));
    QColor m_accent = QColor(QStringLiteral("#4fc1ff"));
    bool m_isDark = true;
};
