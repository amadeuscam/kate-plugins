#pragma once

#include "gitdiffparser.h"
#include "gitengine.h"

#include <KSyntaxHighlighting/Theme>
#include <QColor>
#include <QFont>
#include <QList>
#include <QWidget>

class DiffCanvasWidget;
class QLabel;
class QScrollArea;
class QToolButton;

class GitDiffWidget : public QWidget {
    Q_OBJECT
public:
    explicit GitDiffWidget(bool compactMode = false, QWidget *parent = nullptr);

    void setDiffContent(const QString &title,
                        const QString &subtitle,
                        const QString &diffText,
                        const QString &commitHash = {});
    void setCommitDetails(const GitCommitDetails &details, const QString &focusedFile = {});
    void clearDiff(const QString &placeholder = QStringLiteral("Select a commit or changed file to inspect its diff."));
    void applyTheme(const KSyntaxHighlighting::Theme &theme);

    void setSplitMode(bool split);
    bool isSplitMode() const { return m_splitMode; }

    QString diffText() const { return m_rawDiffText; }
    QString currentHash() const { return m_commitHash; }

Q_SIGNALS:
    void openInFullTabRequested(const QString &title, const QString &subtitle, const QString &diffText, const QString &commitHash);
    void compareWithWorkingRequested(const QString &commitHash, const QString &relPath);

protected:
    void keyPressEvent(QKeyEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    friend class DiffCanvasWidget;

    void rebuildVisualRows();
    void jumpToHunk(int hunkIdx);
    void updateHunkCounter();
    void updateStatBadges();
    void applyStylesheet();

    bool m_compactMode = false;
    bool m_splitMode = false;
    QString m_title;
    QString m_subtitle;
    QString m_commitHash;
    QString m_focusedFile;
    QString m_rawDiffText;
    QString m_placeholder;

    QList<DiffFile> m_files;
    int m_totalIns = 0;
    int m_totalDel = 0;
    int m_currentHunk = -1;
    QList<int> m_hunkRowY;
    bool m_hasOldLines = true;
    int m_oldNumW = 36;
    int m_newNumW = 36;

    QWidget *m_header = nullptr;
    QLabel *m_titleLbl = nullptr;
    QLabel *m_subtitleLbl = nullptr;
    QLabel *m_statInsLbl = nullptr;
    QLabel *m_statDelLbl = nullptr;
    QWidget *m_statBlocks = nullptr;
    QToolButton *m_unifiedBtn = nullptr;
    QToolButton *m_splitBtn = nullptr;
    QToolButton *m_prevHunkBtn = nullptr;
    QLabel *m_hunkCountLbl = nullptr;
    QToolButton *m_nextHunkBtn = nullptr;
    QToolButton *m_copyShaBtn = nullptr;
    QToolButton *m_openTabBtn = nullptr;
    QScrollArea *m_scrollArea = nullptr;
    DiffCanvasWidget *m_canvas = nullptr;

    KSyntaxHighlighting::Theme m_theme;
    QFont m_codeFont;
    QColor m_bgCol = QColor(QStringLiteral("#0f1419"));
    QColor m_panelCol = QColor(QStringLiteral("#171d26"));
    QColor m_gutterCol = QColor(QStringLiteral("#131820"));
    QColor m_borderCol = QColor(QStringLiteral("#2a3444"));
    QColor m_fgCol = QColor(QStringLiteral("#dbe4f0"));
    QColor m_accentCol = QColor(QStringLiteral("#4fc1ff"));
    bool m_isDark = true;
};
