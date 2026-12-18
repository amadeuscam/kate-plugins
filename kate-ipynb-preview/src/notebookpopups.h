/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#pragma once

#include "markdownrenderer.h"
#include "notebooklsp.h"

#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/Theme>

#include <QColor>
#include <QFont>
#include <QFrame>
#include <QList>
#include <QPoint>
#include <QRect>
#include <QString>
#include <QStyledItemDelegate>
#include <QTimer>

class QLabel;
class QTextBrowser;

namespace KateNotebook
{

constexpr int kCompletionInsertRole = Qt::UserRole + 1;
constexpr int kCompletionLabelRole = Qt::UserRole + 2;
constexpr int kCompletionDetailRole = Qt::UserRole + 3;
constexpr int kCompletionKindRole = Qt::UserRole + 4;
constexpr int kCompletionDocRole = Qt::UserRole + 5;

QString slimScrollbarSheet(const RenderPalette &pal);
QString styledMenuSheet(const RenderPalette &pal);
QString styledCompletionPopupSheet(const RenderPalette &pal);

class CompletionItemDelegate final : public QStyledItemDelegate
{
    Q_OBJECT

public:
    explicit CompletionItemDelegate(QObject *parent = nullptr);

    void setPalette(const RenderPalette &pal);
    void setMatchPrefix(const QString &prefix) { m_prefix = prefix; }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;

private:
    struct KindVisual {
        QString glyph;
        QColor color;
    };

    KindVisual visualForKind(int kind) const;

    RenderPalette m_pal;
    QString m_prefix;
};

class RichInfoPopup final : public QFrame
{
    Q_OBJECT

public:
    enum class Kind {
        Hover,
        Signature,
        Diagnostic,
        CompletionDoc,
    };

    explicit RichInfoPopup(QWidget *parent = nullptr);

    void setAppearance(const RenderPalette &pal,
                       const KSyntaxHighlighting::Theme &theme,
                       const QFont &uiFont,
                       const QFont &monoFont,
                       KSyntaxHighlighting::Repository *repo);

    void showMarkdown(Kind kind,
                      const QString &headerBadge,
                      const QString &markdownText,
                      const QPoint &anchorGlobalPos,
                      const QRect &avoidRect = QRect());

    void showDiagnostics(const QList<LspDiagnostic> &diagnostics,
                         const QPoint &anchorGlobalPos);

    void scheduleHide(int delayMs = 260);
    void cancelHide();

protected:
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    void applyCardChrome(Kind kind, const QString &headerBadge);
    void fitAndPosition(const QPoint &anchorGlobalPos, const QRect &avoidRect);

    RenderPalette m_pal;
    KSyntaxHighlighting::Theme m_theme;
    QFont m_uiFont;
    QFont m_monoFont;
    KSyntaxHighlighting::Repository *m_repo = nullptr;

    QFrame *m_headerFrame = nullptr;
    QLabel *m_badgeDot = nullptr;
    QLabel *m_badgeLabel = nullptr;
    QLabel *m_hintLabel = nullptr;
    QTextBrowser *m_browser = nullptr;
    QTimer m_hideTimer;
    Kind m_currentKind = Kind::Hover;
};

} // namespace KateNotebook
