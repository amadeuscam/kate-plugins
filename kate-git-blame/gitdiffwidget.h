#pragma once

#include "gitengine.h"

#include <KSyntaxHighlighting/Theme>
#include <QColor>
#include <QWidget>

class QLabel;
class QPlainTextEdit;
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

    QString diffText() const;
    QString currentHash() const { return m_commitHash; }

Q_SIGNALS:
    void openInFullTabRequested(const QString &title, const QString &subtitle, const QString &diffText, const QString &commitHash);
    void compareWithWorkingRequested(const QString &commitHash, const QString &relPath);

private:
    void applyLineHighlights();
    void applyStylesheet();

    bool m_compactMode = false;
    QString m_title;
    QString m_subtitle;
    QString m_commitHash;
    QString m_focusedFile;

    QWidget *m_header = nullptr;
    QLabel *m_titleLbl = nullptr;
    QLabel *m_subtitleLbl = nullptr;
    QToolButton *m_copyShaBtn = nullptr;
    QToolButton *m_openTabBtn = nullptr;
    QPlainTextEdit *m_editor = nullptr;

    QColor m_bgCol = QColor(QStringLiteral("#0f1419"));
    QColor m_panelCol = QColor(QStringLiteral("#171d26"));
    QColor m_borderCol = QColor(QStringLiteral("#2a3444"));
    QColor m_fgCol = QColor(QStringLiteral("#dbe4f0"));
    QColor m_accentCol = QColor(QStringLiteral("#4fc1ff"));
    bool m_isDark = true;
};
