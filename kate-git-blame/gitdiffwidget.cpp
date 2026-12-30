#include "gitdiffwidget.h"

#include <QApplication>
#include <QClipboard>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPlainTextEdit>
#include <QSyntaxHighlighter>
#include <QTextBlock>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

class DiffSyntaxHighlighter : public QSyntaxHighlighter {
public:
    explicit DiffSyntaxHighlighter(QTextDocument *doc)
        : QSyntaxHighlighter(doc)
    {
    }

    void setDarkMode(bool dark)
    {
        m_dark = dark;
        rehighlight();
    }

protected:
    void highlightBlock(const QString &text) override
    {
        if (text.isEmpty()) {
            return;
        }
        QTextCharFormat fmt;
        if (text.startsWith(QLatin1String("diff --git ")) || text.startsWith(QLatin1String("index "))
            || text.startsWith(QLatin1String("--- ")) || text.startsWith(QLatin1String("+++ "))
            || text.startsWith(QLatin1String("new file")) || text.startsWith(QLatin1String("deleted file"))) {
            fmt.setForeground(m_dark ? QColor(QStringLiteral("#93c5fd")) : QColor(QStringLiteral("#1d4ed8")));
            fmt.setFontWeight(QFont::DemiBold);
            setFormat(0, text.size(), fmt);
        } else if (text.startsWith(QLatin1String("@@"))) {
            fmt.setForeground(m_dark ? QColor(QStringLiteral("#38bdf8")) : QColor(QStringLiteral("#0369a1")));
            fmt.setFontWeight(QFont::DemiBold);
            setFormat(0, text.size(), fmt);
        } else if (text.startsWith(QLatin1Char('+'))) {
            fmt.setForeground(m_dark ? QColor(QStringLiteral("#86efac")) : QColor(QStringLiteral("#166534")));
            setFormat(0, text.size(), fmt);
        } else if (text.startsWith(QLatin1Char('-'))) {
            fmt.setForeground(m_dark ? QColor(QStringLiteral("#fca5a5")) : QColor(QStringLiteral("#991b1b")));
            setFormat(0, text.size(), fmt);
        }
    }

private:
    bool m_dark = true;
};

} // namespace

GitDiffWidget::GitDiffWidget(bool compactMode, QWidget *parent)
    : QWidget(parent)
    , m_compactMode(compactMode)
{
    setWindowIcon(QIcon::fromTheme(QStringLiteral("vcs-diff")));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_header = new QWidget(this);
    m_header->setObjectName(QStringLiteral("GitDiffHeader"));
    auto *hb = new QHBoxLayout(m_header);
    hb->setContentsMargins(8, 5, 8, 5);
    hb->setSpacing(6);

    auto *titleBox = new QVBoxLayout();
    titleBox->setContentsMargins(0, 0, 0, 0);
    titleBox->setSpacing(1);

    m_titleLbl = new QLabel(QStringLiteral("Diff"), m_header);
    QFont tf = m_titleLbl->font();
    tf.setBold(true);
    m_titleLbl->setFont(tf);
    m_titleLbl->setTextInteractionFlags(Qt::TextSelectableByMouse);
    titleBox->addWidget(m_titleLbl);

    m_subtitleLbl = new QLabel(m_header);
    QFont sf = m_subtitleLbl->font();
    if (sf.pointSizeF() > 2.0) {
        sf.setPointSizeF(sf.pointSizeF() - 1.0);
    }
    m_subtitleLbl->setFont(sf);
    m_subtitleLbl->setTextInteractionFlags(Qt::TextSelectableByMouse);
    titleBox->addWidget(m_subtitleLbl);
    hb->addLayout(titleBox, 1);

    m_copyShaBtn = new QToolButton(m_header);
    m_copyShaBtn->setAutoRaise(true);
    m_copyShaBtn->setIcon(QIcon::fromTheme(QStringLiteral("edit-copy")));
    m_copyShaBtn->setText(QStringLiteral("SHA"));
    m_copyShaBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_copyShaBtn->setToolTip(QStringLiteral("Copy commit SHA"));
    m_copyShaBtn->setVisible(false);
    connect(m_copyShaBtn, &QToolButton::clicked, this, [this]() {
        if (!m_commitHash.isEmpty()) {
            QApplication::clipboard()->setText(m_commitHash);
            m_copyShaBtn->setText(QStringLiteral("Copied"));
            QTimer::singleShot(1400, this, [this]() {
                if (m_copyShaBtn) {
                    m_copyShaBtn->setText(m_commitHash.left(7));
                }
            });
        }
    });
    hb->addWidget(m_copyShaBtn);

    if (m_compactMode) {
        m_openTabBtn = new QToolButton(m_header);
        m_openTabBtn->setAutoRaise(true);
        m_openTabBtn->setIcon(QIcon::fromTheme(QStringLiteral("window-new")));
        m_openTabBtn->setToolTip(QStringLiteral("Open diff in full editor tab"));
        connect(m_openTabBtn, &QToolButton::clicked, this, [this]() {
            Q_EMIT openInFullTabRequested(m_title, m_subtitle, m_editor->toPlainText(), m_commitHash);
        });
        hb->addWidget(m_openTabBtn);
    }

    root->addWidget(m_header);

    m_editor = new QPlainTextEdit(this);
    m_editor->setObjectName(QStringLiteral("GitDiffView"));
    m_editor->setReadOnly(true);
    m_editor->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_editor->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_editor->setFrameShape(QFrame::NoFrame);
    new DiffSyntaxHighlighter(m_editor->document());
    root->addWidget(m_editor, 1);

    applyStylesheet();
    clearDiff();
}

void GitDiffWidget::setDiffContent(const QString &title,
                                   const QString &subtitle,
                                   const QString &diffText,
                                   const QString &commitHash)
{
    m_title = title;
    m_subtitle = subtitle;
    m_commitHash = commitHash;

    setWindowTitle(title);
    m_titleLbl->setText(title);
    m_subtitleLbl->setText(subtitle);
    m_subtitleLbl->setVisible(!subtitle.isEmpty());

    m_copyShaBtn->setVisible(!commitHash.isEmpty());
    if (!commitHash.isEmpty()) {
        m_copyShaBtn->setText(commitHash.left(7));
    }
    if (m_openTabBtn) {
        m_openTabBtn->setEnabled(!diffText.isEmpty());
    }

    m_editor->setPlainText(diffText.isEmpty() ? QStringLiteral("(Empty diff)") : diffText);
    applyLineHighlights();
}

void GitDiffWidget::setCommitDetails(const GitCommitDetails &details, const QString &focusedFile)
{
    m_focusedFile = focusedFile;
    if (!details.valid) {
        clearDiff(details.error.isEmpty() ? QStringLiteral("Unable to load commit details.") : details.error);
        return;
    }

    const QString title = focusedFile.isEmpty()
        ? QStringLiteral("%1 — %2").arg(details.commit.shortHash, details.commit.summary)
        : QStringLiteral("%1 @ %2").arg(focusedFile, details.commit.shortHash);

    const QString subtitle = QStringLiteral("%1 · %2 · %3 files (+%4 −%5)")
                                 .arg(details.commit.author,
                                      details.commit.dateTime)
                                 .arg(details.files.size())
                                 .arg(details.totalInsertions)
                                 .arg(details.totalDeletions);

    setDiffContent(title, subtitle, details.diffText, details.commit.hash);
}

void GitDiffWidget::clearDiff(const QString &placeholder)
{
    m_title = QStringLiteral("Diff");
    m_subtitle.clear();
    m_commitHash.clear();
    m_titleLbl->setText(QStringLiteral("Diff"));
    m_subtitleLbl->clear();
    m_subtitleLbl->setVisible(false);
    m_copyShaBtn->setVisible(false);
    if (m_openTabBtn) {
        m_openTabBtn->setEnabled(false);
    }
    m_editor->setPlainText(placeholder);
    m_editor->setExtraSelections({});
}

QString GitDiffWidget::diffText() const
{
    return m_editor ? m_editor->toPlainText() : QString();
}

void GitDiffWidget::applyLineHighlights()
{
    QList<QTextEdit::ExtraSelection> selections;
    const QColor addBg = m_isDark ? QColor(34, 197, 94, 42) : QColor(34, 197, 94, 44);
    const QColor delBg = m_isDark ? QColor(248, 81, 73, 46) : QColor(239, 68, 68, 40);
    const QColor hunkBg = m_isDark ? QColor(56, 189, 248, 34) : QColor(14, 165, 233, 28);
    const QColor hdrBg = m_isDark ? QColor(148, 163, 184, 24) : QColor(100, 116, 139, 22);

    QTextBlock block = m_editor->document()->begin();
    int highlighted = 0;
    while (block.isValid() && highlighted < 8000) {
        const QString t = block.text();
        QColor bg;
        if (t.startsWith(QLatin1String("diff --git "))) {
            bg = hdrBg;
        } else if (t.startsWith(QLatin1String("@@"))) {
            bg = hunkBg;
        } else if (t.startsWith(QLatin1Char('+')) && !t.startsWith(QLatin1String("+++"))) {
            bg = addBg;
        } else if (t.startsWith(QLatin1Char('-')) && !t.startsWith(QLatin1String("---"))) {
            bg = delBg;
        }
        if (bg.isValid()) {
            QTextEdit::ExtraSelection sel;
            sel.format.setBackground(bg);
            sel.format.setProperty(QTextFormat::FullWidthSelection, true);
            sel.cursor = QTextCursor(block);
            selections.append(sel);
            ++highlighted;
        }
        block = block.next();
    }
    m_editor->setExtraSelections(selections);
}

void GitDiffWidget::applyTheme(const KSyntaxHighlighting::Theme &theme)
{
    if (!theme.isValid()) {
        return;
    }
    const QColor bg(theme.editorColor(KSyntaxHighlighting::Theme::BackgroundColor));
    const QColor cur(theme.editorColor(KSyntaxHighlighting::Theme::CurrentLine));
    const QColor fg(theme.textColor(KSyntaxHighlighting::Theme::Normal));
    const QColor acc(theme.textColor(KSyntaxHighlighting::Theme::Keyword));

    m_isDark = bg.isValid() ? (bg.lightness() < 128) : true;
    m_bgCol = bg.isValid() ? bg : m_bgCol;
    m_panelCol = cur.isValid() ? cur : (m_isDark ? QColor(QStringLiteral("#171d26")) : QColor(QStringLiteral("#eef2f6")));
    m_borderCol = m_isDark ? m_panelCol.lighter(145) : m_panelCol.darker(120);
    m_fgCol = fg.isValid() ? fg : m_fgCol;
    m_accentCol = acc.isValid() ? acc : m_accentCol;

    if (auto *hl = dynamic_cast<DiffSyntaxHighlighter *>(m_editor->findChild<QSyntaxHighlighter *>())) {
        hl->setDarkMode(m_isDark);
    } else {
        for (QObject *child : m_editor->document()->children()) {
            if (auto *h = dynamic_cast<DiffSyntaxHighlighter *>(child)) {
                h->setDarkMode(m_isDark);
            }
        }
    }

    applyStylesheet();
    applyLineHighlights();
}

void GitDiffWidget::applyStylesheet()
{
    setStyleSheet(QStringLiteral(
                      "#GitDiffHeader { background-color: %1; border-bottom: 1px solid %2; color: %3; }"
                      "#GitDiffHeader QLabel { color: %3; background: transparent; }"
                      "#GitDiffHeader QToolButton { color: %3; border: 1px solid transparent; border-radius: 4px; padding: 2px 6px; }"
                      "#GitDiffHeader QToolButton:hover { background-color: rgba(128,128,128,0.18); border-color: %2; }"
                      "#GitDiffView { background-color: %4; color: %3; selection-background-color: rgba(%5,%6,%7,0.35); }")
                      .arg(m_panelCol.name(),
                           m_borderCol.name(),
                           m_fgCol.name(),
                           m_bgCol.name(),
                           QString::number(m_accentCol.red()),
                           QString::number(m_accentCol.green()),
                           QString::number(m_accentCol.blue())));
}
