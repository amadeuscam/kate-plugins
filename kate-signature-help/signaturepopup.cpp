#include "signaturepopup.h"

#include <KTextEditor/View>

#include <QFont>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QPalette>
#include <QTextBrowser>
#include <QTextDocument>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>

SignaturePopupWidget::SignaturePopupWidget(QWidget *parent)
    : QFrame(parent)
{
    setObjectName(QStringLiteral("kateSignatureHelpPopup"));
    setFrameShape(QFrame::StyledPanel);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_StyledBackground);
    setFocusPolicy(Qt::NoFocus);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(10, 8, 10, 8);
    root->setSpacing(6);

    // Optional overload switcher bar (only shown when signatures.size() > 1)
    m_overloadRow = new QWidget(this);
    auto *ovLayout = new QHBoxLayout(m_overloadRow);
    ovLayout->setContentsMargins(0, 0, 0, 0);
    ovLayout->setSpacing(4);

    m_prevBtn = new QToolButton(m_overloadRow);
    m_prevBtn->setText(QStringLiteral("▲"));
    m_prevBtn->setAutoRaise(true);
    m_prevBtn->setFocusPolicy(Qt::NoFocus);
    m_prevBtn->setToolTip(QStringLiteral("Sobrecarga anterior (Alt+↑)"));
    connect(m_prevBtn, &QToolButton::clicked, this, &SignaturePopupWidget::previousSignature);
    ovLayout->addWidget(m_prevBtn);

    m_overloadLabel = new QLabel(m_overloadRow);
    m_overloadLabel->setStyleSheet(QStringLiteral("font-size: 11px;"));
    ovLayout->addWidget(m_overloadLabel);

    m_nextBtn = new QToolButton(m_overloadRow);
    m_nextBtn->setText(QStringLiteral("▼"));
    m_nextBtn->setAutoRaise(true);
    m_nextBtn->setFocusPolicy(Qt::NoFocus);
    m_nextBtn->setToolTip(QStringLiteral("Siguiente sobrecarga (Alt+↓)"));
    connect(m_nextBtn, &QToolButton::clicked, this, &SignaturePopupWidget::nextSignature);
    ovLayout->addWidget(m_nextBtn);
    ovLayout->addStretch();

    m_overloadRow->hide();
    root->addWidget(m_overloadRow);

    // Monospace signature browser
    m_sigView = new QTextBrowser(this);
    m_sigView->setObjectName(QStringLiteral("kateSigHelpSig"));
    m_sigView->setFrameShape(QFrame::NoFrame);
    m_sigView->setFocusPolicy(Qt::NoFocus);
    m_sigView->setOpenLinks(false);
    m_sigView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_sigView->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_sigView->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    m_sigView->document()->setDocumentMargin(0);
    root->addWidget(m_sigView);

    // Divider between signature and doc section
    m_divider = new QFrame(this);
    m_divider->setFrameShape(QFrame::HLine);
    m_divider->setFixedHeight(1);
    m_divider->hide();
    root->addWidget(m_divider);

    // Active parameter + function doc browser
    m_docView = new QTextBrowser(this);
    m_docView->setObjectName(QStringLiteral("kateSigHelpDoc"));
    m_docView->setFrameShape(QFrame::NoFrame);
    m_docView->setFocusPolicy(Qt::NoFocus);
    m_docView->setOpenLinks(false);
    m_docView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_docView->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_docView->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    m_docView->document()->setDocumentMargin(0);
    m_docView->hide();
    root->addWidget(m_docView);

    hide();
}

void SignaturePopupWidget::showSignature(KTextEditor::View *view, const KTextEditor::Cursor &cursor, const SignatureHelpData &data)
{
    if (!view || data.isEmpty()) {
        hidePopup();
        return;
    }

    if (parentWidget() != view) {
        setParent(view);
    }
    m_view = view;
    m_cursor = cursor;
    m_data = data;
    m_sigIndex = qBound(0, data.activeSignature, static_cast<int>(data.signatures.size()) - 1);

    applyThemeStyle();
    renderCurrentSignature();
    reposition();
    show();
    raise();
}

void SignaturePopupWidget::hidePopup()
{
    hide();
    m_data = SignatureHelpData{};
    m_view = nullptr;
}

bool SignaturePopupWidget::isShowingForView(KTextEditor::View *view) const
{
    return isVisible() && m_view == view;
}

void SignaturePopupWidget::nextSignature()
{
    if (m_data.signatures.size() <= 1) {
        return;
    }
    m_sigIndex = (m_sigIndex + 1) % m_data.signatures.size();
    renderCurrentSignature();
    reposition();
}

void SignaturePopupWidget::previousSignature()
{
    if (m_data.signatures.size() <= 1) {
        return;
    }
    m_sigIndex = (m_sigIndex - 1 + m_data.signatures.size()) % m_data.signatures.size();
    renderCurrentSignature();
    reposition();
}

void SignaturePopupWidget::applyThemeStyle()
{
    const QPalette pal = m_view ? m_view->palette() : palette();
    const bool isDark = pal.color(QPalette::Base).lightness() < 128;

    const QString bg = isDark ? QStringLiteral("#191d27") : QStringLiteral("#fafbfe");
    const QString fg = isDark ? QStringLiteral("#d8dee9") : QStringLiteral("#24292f");
    const QString muted = isDark ? QStringLiteral("#9aa5b8") : QStringLiteral("#57606a");
    const QString border = isDark ? QStringLiteral("#3a4256") : QStringLiteral("#c8d1dc");
    const QString divColor = isDark ? QStringLiteral("#2e3547") : QStringLiteral("#dfe5ec");

    setStyleSheet(QStringLiteral(
                      "QFrame#kateSignatureHelpPopup { background-color: %1; color: %2; border: 1px solid %3; border-radius: 6px; }"
                      "QFrame#kateSignatureHelpPopup QLabel { color: %4; background: transparent; border: 0; }"
                      "QFrame#kateSignatureHelpPopup QTextBrowser { color: %2; background: transparent; border: 0; }"
                      "QFrame#kateSignatureHelpPopup QToolButton { color: %4; background: transparent; border: 0; padding: 1px 4px; font-size: 10px; }"
                      "QFrame#kateSignatureHelpPopup QToolButton:hover { color: %2; }")
                      .arg(bg, fg, border, muted));

    m_divider->setStyleSheet(QStringLiteral("background-color: %1; border: 0;").arg(divColor));

    QFont monoFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (m_view) {
        const QFont viewFont = m_view->configValue(QStringLiteral("font")).value<QFont>();
        if (!viewFont.family().isEmpty()) {
            monoFont = viewFont;
            monoFont.setPointSizeF(qMax(9.0, viewFont.pointSizeF() - 1.5));
        }
    }
    m_sigView->setFont(monoFont);

    QFont docFont = font();
    docFont.setPointSizeF(qMax(9.0, monoFont.pointSizeF() - 0.5));
    m_docView->setFont(docFont);
}

void SignaturePopupWidget::renderCurrentSignature()
{
    if (m_data.signatures.isEmpty()) {
        return;
    }
    const int idx = qBound(0, m_sigIndex, static_cast<int>(m_data.signatures.size()) - 1);
    const SignatureInfo &sig = m_data.signatures.at(idx);
    const int activeParam = (sig.activeParam >= 0) ? sig.activeParam : m_data.activeParameter;

    const QPalette pal = m_view ? m_view->palette() : palette();
    const bool isDark = pal.color(QPalette::Base).lightness() < 128;

    const bool multi = m_data.signatures.size() > 1;
    m_overloadRow->setVisible(multi);
    if (multi) {
        m_overloadLabel->setText(QStringLiteral("%1/%2").arg(idx + 1).arg(m_data.signatures.size()));
    }

    const QString sigHtml = SignatureParser::renderSignatureHtml(sig, activeParam, isDark);
    m_sigView->setHtml(QStringLiteral("<div style=\"line-height: 135%%;\">%1</div>").arg(sigHtml));

    // Build VS Code-style bottom doc section: bold active param + param doc + divider + function summary
    QStringList docSections;
    const QString subBorder = isDark ? QStringLiteral("#2e3547") : QStringLiteral("#dfe5ec");
    const QString paramNameColor = isDark ? QStringLiteral("#f0f4fa") : QStringLiteral("#1f2328");

    if (activeParam >= 0 && activeParam < sig.params.size()) {
        const ParamInfo &p = sig.params.at(activeParam);
        if (!p.doc.isEmpty()) {
            const QString namePart = p.name.isEmpty()
                ? QString()
                : QStringLiteral("<b style=\"color:%1;\">%2</b><br/>").arg(paramNameColor, p.name.toHtmlEscaped());
            docSections.append(namePart + SignatureParser::formatDocHtml(p.doc));
        }
    }

    const QString summary = !sig.summaryDoc.isEmpty() ? sig.summaryDoc : sig.doc;
    if (!summary.isEmpty()) {
        docSections.append(SignatureParser::formatDocHtml(summary));
    }

    if (docSections.isEmpty()) {
        m_divider->hide();
        m_docView->hide();
    } else {
        const QString hr = QStringLiteral("<hr style=\"border:0; border-top:1px solid %1; margin:6px 0;\"/>").arg(subBorder);
        m_docView->setHtml(QStringLiteral("<div style=\"line-height: 135%%;\">%1</div>").arg(docSections.join(hr)));
        m_divider->show();
        m_docView->show();
    }
}

void SignaturePopupWidget::reposition()
{
    if (!m_view) {
        return;
    }

    const QRect bounds = m_view->rect();
    const int margin = 10;
    const int maxCardWidth = qBound(260, qMin(540, bounds.width() - 2 * margin), 560);
    const int innerWidth = maxCardWidth - 24;

    setUpdatesEnabled(false);
    setFixedWidth(maxCardWidth);

    m_sigView->document()->setTextWidth(innerWidth);
    const int sigH = qBound(20, qCeil(m_sigView->document()->size().height()) + 4, 150);
    m_sigView->setFixedHeight(sigH);

    if (m_docView->isVisible()) {
        m_docView->document()->setTextWidth(innerWidth);
        const int docH = qBound(20, qCeil(m_docView->document()->size().height()) + 6, 170);
        m_docView->setFixedHeight(docH);
    }

    adjustSize();

    QPoint curPt = m_view->cursorToCoordinate(m_cursor);
    if (curPt.x() < 0 || curPt.y() < 0) {
        curPt = m_view->cursorToCoordinate(m_view->cursorPosition());
    }
    if (curPt.x() < 0 || curPt.y() < 0) {
        curPt = QPoint(margin, margin);
    }

    const QFont viewFont = m_view->configValue(QStringLiteral("font")).value<QFont>();
    const int lineHeight = qMax(18, QFontMetrics(viewFont).height() + 4);

    const int x = qBound(margin, curPt.x(), qMax(margin, bounds.width() - width() - margin));

    // Place below cursor line by default (like VS Code), or flip above if Kate's completion popup
    // is active below or if there isn't enough room below the cursor.
    const bool completionActive = m_view->isCompletionActive();
    const int yBelow = curPt.y() + lineHeight + 4;
    const int yAbove = curPt.y() - height() - 6;

    int y = yBelow;
    if (completionActive && yAbove >= margin) {
        y = yAbove;
    } else if (yBelow + height() > bounds.height() - margin && yAbove >= margin) {
        y = yAbove;
    } else {
        y = qBound(margin, yBelow, qMax(margin, bounds.height() - height() - margin));
    }

    move(x, y);
    setUpdatesEnabled(true);
}
