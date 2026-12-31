#include "inlineeditwidget.h"

#include "chatrenderer.h"
#include "copilotclient.h"

#include <KTextEditor/Attribute>
#include <KTextEditor/Document>
#include <KTextEditor/MovingRange>
#include <KTextEditor/View>
#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QClipboard>
#include <QEvent>
#include <QFont>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPalette>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTextBrowser>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <vector>

InlineEditWidget::InlineEditWidget(CopilotClient *client, QWidget *parent)
    : QFrame(parent)
    , m_client(client)
{
    setObjectName(QStringLiteral("kateCopilotInlineEdit"));
    setFrameShape(QFrame::StyledPanel);
    setAutoFillBackground(true);
    setFocusPolicy(Qt::StrongFocus);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(10, 8, 10, 8);
    root->setSpacing(6);

    // Header row
    auto *header = new QHBoxLayout();
    header->setSpacing(6);

    m_titleLabel = new QLabel(QStringLiteral("✦ Inline Edit"), this);
    QFont titleFont = m_titleLabel->font();
    titleFont.setBold(true);
    m_titleLabel->setFont(titleFont);
    header->addWidget(m_titleLabel, 1);

    m_modelLabel = new QLabel(this);
    m_modelLabel->setStyleSheet(QStringLiteral("font-size: 11px; opacity: 0.8;"));
    header->addWidget(m_modelLabel);

    m_closeBtn = new QToolButton(this);
    m_closeBtn->setIcon(QIcon::fromTheme(QStringLiteral("window-close")));
    m_closeBtn->setAutoRaise(true);
    m_closeBtn->setToolTip(QStringLiteral("Close (Esc)"));
    connect(m_closeBtn, &QToolButton::clicked, this, [this]() {
        closePanel(true);
    });
    header->addWidget(m_closeBtn);
    root->addLayout(header);

    // Instruction row
    auto *inputRow = new QHBoxLayout();
    inputRow->setSpacing(6);

    m_instructionEdit = new QLineEdit(this);
    m_instructionEdit->setPlaceholderText(QStringLiteral("Describe the change… (Enter to generate, Esc to close)"));
    m_instructionEdit->setClearButtonEnabled(true);
    connect(m_instructionEdit, &QLineEdit::returnPressed, this, &InlineEditWidget::onSubmitOrStop);
    m_instructionEdit->installEventFilter(this);
    inputRow->addWidget(m_instructionEdit, 1);

    m_runBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("document-send")), QStringLiteral("Generate"), this);
    connect(m_runBtn, &QPushButton::clicked, this, &InlineEditWidget::onSubmitOrStop);
    inputRow->addWidget(m_runBtn);
    root->addLayout(inputRow);

    // Quick preset chips
    m_chipsRow = new QWidget(this);
    auto *chipsLayout = new QHBoxLayout(m_chipsRow);
    chipsLayout->setContentsMargins(0, 0, 0, 0);
    chipsLayout->setSpacing(4);

    const QList<QPair<QString, QString>> presets = {
        {QStringLiteral("Fix"), QStringLiteral("Fix any errors or bugs while preserving the logic and coding style.")},
        {QStringLiteral("Refactor"), QStringLiteral("Refactor this code to be clearer, cleaner, and more maintainable.")},
        {QStringLiteral("Optimize"), QStringLiteral("Optimize the performance and readability of this code without changing its behavior.")},
        {QStringLiteral("Document"), QStringLiteral("Add clear and concise comments or docstrings to this code.")},
    };
    for (const auto &preset : presets) {
        auto *chip = new QToolButton(m_chipsRow);
        chip->setText(preset.first);
        chip->setAutoRaise(true);
        chip->setToolTip(preset.second);
        chip->setStyleSheet(QStringLiteral(
            "QToolButton { font-size: 11px; padding: 2px 6px; border: 1px solid rgba(128,128,128,0.35); border-radius: 4px; }"
            "QToolButton:hover { background: rgba(61,174,233,0.22); }"));
        const QString prompt = preset.second;
        connect(chip, &QToolButton::clicked, this, [this, prompt]() {
            m_instructionEdit->setText(prompt);
            onSubmitOrStop();
        });
        chipsLayout->addWidget(chip);
    }
    chipsLayout->addStretch();
    root->addWidget(m_chipsRow);

    // Status line
    m_statusLabel = new QLabel(this);
    m_statusLabel->setWordWrap(true);
    m_statusLabel->hide();
    root->addWidget(m_statusLabel);

    // Diff / code preview browser
    m_diffView = new QTextBrowser(this);
    m_diffView->setReadOnly(true);
    m_diffView->setOpenLinks(false);
    m_diffView->setMinimumHeight(90);
    m_diffView->setMaximumHeight(280);
    m_diffView->setLineWrapMode(QTextEdit::NoWrap);
    m_diffView->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    m_diffView->hide();
    root->addWidget(m_diffView);

    m_previewTimer.setSingleShot(true);
    m_previewTimer.setInterval(80);
    connect(&m_previewTimer, &QTimer::timeout, this, [this]() {
        if (m_streaming) {
            updateDiffPreview(false);
        }
    });

    // Action row (Accept / Copy / Retry / Discard)
    m_actionRow = new QWidget(this);
    auto *actionLayout = new QHBoxLayout(m_actionRow);
    actionLayout->setContentsMargins(0, 2, 0, 0);
    actionLayout->setSpacing(6);

    m_diffStatsLabel = new QLabel(m_actionRow);
    m_diffStatsLabel->setStyleSheet(QStringLiteral("font-size: 11px;"));
    actionLayout->addWidget(m_diffStatsLabel);
    actionLayout->addStretch();

    m_discardBtn = new QPushButton(QStringLiteral("Discard"), m_actionRow);
    connect(m_discardBtn, &QPushButton::clicked, this, [this]() {
        closePanel(true);
    });
    actionLayout->addWidget(m_discardBtn);

    m_copyBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-copy")), QStringLiteral("Copy"), m_actionRow);
    connect(m_copyBtn, &QPushButton::clicked, this, &InlineEditWidget::onCopyClicked);
    actionLayout->addWidget(m_copyBtn);

    m_retryBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("view-refresh")), QStringLiteral("Retry"), m_actionRow);
    connect(m_retryBtn, &QPushButton::clicked, this, &InlineEditWidget::onRetryClicked);
    actionLayout->addWidget(m_retryBtn);

    m_acceptBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("dialog-ok-apply")), QStringLiteral("Accept (Ctrl+Enter)"), m_actionRow);
    m_acceptBtn->setDefault(false);
    connect(m_acceptBtn, &QPushButton::clicked, this, &InlineEditWidget::onAcceptClicked);
    actionLayout->addWidget(m_acceptBtn);

    m_actionRow->hide();
    root->addWidget(m_actionRow);

    if (m_client) {
        connect(m_client, &CopilotClient::inlineEditDelta, this, &InlineEditWidget::onEditDelta);
        connect(m_client, &CopilotClient::inlineEditFinished, this, &InlineEditWidget::onEditFinished);
        connect(m_client, &CopilotClient::inlineEditError, this, &InlineEditWidget::onEditError);
    }

    hide();
}

InlineEditWidget::~InlineEditWidget()
{
    if (m_client && m_streaming) {
        m_client->cancelInlineEditStream();
    }
    clearMovingRange();
}

QPair<int, int> InlineEditWidget::effectiveOneBasedLines(const KTextEditor::Range &range)
{
    const int startLine = range.start().line() + 1;
    int endLine = range.end().line() + 1;
    if (range.end().column() == 0 && range.end().line() > range.start().line()) {
        endLine = range.end().line();
    }
    return {startLine, qMax(startLine, endLine)};
}

void InlineEditWidget::clearMovingRange()
{
    if (m_movingRange) {
        delete m_movingRange;
        m_movingRange = nullptr;
    }
}

void InlineEditWidget::applyThemeStyle()
{
    const auto ep = KateCopilotUI::EditorPalette::fromEditor(m_view ? m_view->palette() : palette());
    const QString panelBg = ep.panelBg.name();
    const QString inputBg = ep.inputBg.name();
    const QString borderCol = ep.accent.name();
    const QString subtleBorder = ep.border.name();
    const QString textCol = ep.editorFg.name();
    const QString accentBg = ep.accent.name();
    const QString accentHover = ep.accentHover.name();
    const QString buttonFg = ep.buttonFg.name();

    setStyleSheet(QStringLiteral(
                      "#kateCopilotInlineEdit {"
                      "  background-color: %1;"
                      "  color: %2;"
                      "  border: 1.5px solid %3;"
                      "  border-radius: 9px;"
                      "}"
                      "#kateCopilotInlineEdit QLineEdit {"
                      "  background-color: %4;"
                      "  color: %2;"
                      "  border: 1px solid %5;"
                      "  border-radius: 6px;"
                      "  padding: 5px 8px;"
                      "}"
                      "#kateCopilotInlineEdit QLineEdit:focus {"
                      "  border-color: %3;"
                      "}"
                      "#kateCopilotInlineEdit QTextBrowser {"
                      "  background-color: %6;"
                      "  color: %2;"
                      "  border: 1px solid %5;"
                      "  border-radius: 6px;"
                      "}"
                      "#kateCopilotInlineEdit QPushButton {"
                      "  border-radius: 6px;"
                      "  padding: 4px 10px;"
                      "}")
                      .arg(panelBg, textCol, borderCol, inputBg, subtleBorder, ep.editorBg.name()));

    if (m_acceptBtn) {
        m_acceptBtn->setStyleSheet(QStringLiteral(
                                       "QPushButton { background-color: %1; color: %2; border: none; "
                                       "border-radius: 6px; padding: 5px 12px; font-weight: 600; }"
                                       "QPushButton:hover { background-color: %3; }"
                                       "QPushButton:disabled { opacity: 0.45; }")
                                       .arg(accentBg, buttonFg, accentHover));
    }
}

void InlineEditWidget::openForView(KTextEditor::View *view, const QString &workspaceDir, const QString &initialInstruction)
{
    if (!view || !view->document()) {
        return;
    }

    if (m_streaming && m_client) {
        m_client->cancelInlineEditStream();
    }
    if (m_view && m_view != view) {
        m_view->removeEventFilter(this);
    }
    disconnect(m_viewDestroyedConn);
    disconnect(m_docDestroyedConn);
    clearMovingRange();

    m_view = view;
    m_doc = view->document();
    m_workspaceDir = workspaceDir;
    m_rawStreamed.clear();
    m_proposedCode.clear();
    m_hasResult = false;
    setStreamingState(false);

    setParent(view);
    view->installEventFilter(this);
    view->setProperty("_kateInlineHoverOwner", QStringLiteral("copilot"));
    m_viewDestroyedConn = connect(view, &QObject::destroyed, this, [this]() {
        m_movingRange = nullptr;
        m_view = nullptr;
        m_doc = nullptr;
        if (m_client && m_streaming) {
            m_client->cancelInlineEditStream();
        }
        m_streaming = false;
    });
    m_docDestroyedConn = connect(m_doc, &QObject::destroyed, this, [this]() {
        m_movingRange = nullptr;
        m_doc = nullptr;
    });

    const bool hasSel = view->selection() && !view->selectionText().isEmpty();
    KTextEditor::Range targetRange;
    if (hasSel) {
        targetRange = view->selectionRange();
        m_originalText = view->selectionText();
        m_hasSelection = true;
    } else {
        const KTextEditor::Cursor cur = view->cursorPosition();
        targetRange = KTextEditor::Range(cur, cur);
        m_originalText.clear();
        m_hasSelection = false;
    }

    const auto lines = effectiveOneBasedLines(targetRange);
    m_startLine = lines.first;
    m_endLine = lines.second;

    // Track and highlight the target range in the editor
    m_movingRange = m_doc->newMovingRange(targetRange);
    if (m_movingRange) {
        m_movingRange->setView(view);
        m_movingRange->setAttributeOnlyForViews(true);
        if (m_hasSelection) {
            KTextEditor::Attribute::Ptr attr(new KTextEditor::Attribute());
            const bool isDark = view->palette().color(QPalette::Base).lightness() < 128;
            attr->setBackground(isDark ? QColor(61, 174, 233, 55) : QColor(41, 128, 185, 42));
            m_movingRange->setAttribute(attr);
        }
    }

    // Update header & model labels
    const QString docName = m_doc->documentName();
    if (m_hasSelection) {
        const int lineCount = m_endLine - m_startLine + 1;
        const QString rangeStr = (m_startLine == m_endLine)
            ? QStringLiteral("L%1").arg(m_startLine)
            : QStringLiteral("L%1–L%2 (%3 lines)").arg(m_startLine).arg(m_endLine).arg(lineCount);
        m_titleLabel->setText(QStringLiteral("✦ Inline Edit · %1 · %2").arg(docName, rangeStr));
        m_instructionEdit->setPlaceholderText(QStringLiteral("How would you like to modify this selection? (Enter to generate, Esc to close)"));
    } else {
        m_titleLabel->setText(QStringLiteral("✦ Generate Inline Code · %1 · L%2").arg(docName).arg(m_startLine));
        m_instructionEdit->setPlaceholderText(QStringLiteral("What code would you like to generate here? (Enter to generate, Esc to close)"));
    }

    if (m_client) {
        const CopilotConfig &cfg = m_client->config();
        m_modelLabel->setText(QStringLiteral("%1 · %2").arg(cfg.chatProvider, cfg.chatModel));
    }

    m_statusLabel->hide();
    m_diffView->hide();
    m_diffView->clear();
    m_actionRow->hide();
    m_chipsRow->setVisible(m_hasSelection);

    applyThemeStyle();

    if (!initialInstruction.isEmpty()) {
        m_instructionEdit->setText(initialInstruction);
    } else {
        m_instructionEdit->selectAll();
    }

    reposition();
    show();
    raise();
    m_instructionEdit->setFocus();

    if (!initialInstruction.isEmpty()) {
        onSubmitOrStop();
    }
}

void InlineEditWidget::closePanel(bool restoreFocus)
{
    if (m_streaming && m_client) {
        m_client->cancelInlineEditStream();
    }
    disconnect(m_viewDestroyedConn);
    disconnect(m_docDestroyedConn);
    setStreamingState(false);
    clearMovingRange();
    hide();

    QPointer<KTextEditor::View> view = m_view;
    if (view) {
        view->removeEventFilter(this);
        if (restoreFocus) {
            view->setFocus();
        }
    }
    m_view = nullptr;
    m_doc = nullptr;
    Q_EMIT panelClosed();
}

bool InlineEditWidget::isActiveForView(KTextEditor::View *view) const
{
    return isVisible() && m_view == view;
}

void InlineEditWidget::reposition()
{
    if (!m_view) {
        return;
    }
    const QRect viewRect = m_view->rect();
    const int margin = 12;
    const int desiredWidth = qBound(380, (viewRect.width() * 72) / 100, 680);
    const int clampedWidth = qMin(desiredWidth, qMax(240, viewRect.width() - 2 * margin));
    setFixedWidth(clampedWidth);
    adjustSize();

    const int panelH = qMin(sizeHint().height(), qMax(140, viewRect.height() - 2 * margin));
    resize(clampedWidth, panelH);

    KTextEditor::Cursor anchorStart = m_view->cursorPosition();
    KTextEditor::Cursor anchorEnd = anchorStart;
    if (m_movingRange && m_movingRange->toRange().isValid()) {
        anchorStart = m_movingRange->start().toCursor();
        anchorEnd = m_movingRange->end().toCursor();
    }

    QPoint endPt = m_view->cursorToCoordinate(anchorEnd);
    QPoint startPt = m_view->cursorToCoordinate(anchorStart);
    int x = qBound(margin, (startPt.x() >= 0 ? startPt.x() : margin), qMax(margin, viewRect.width() - clampedWidth - margin));

    int y = margin;
    if (endPt.y() >= 0 && endPt.y() + 28 + panelH <= viewRect.height() - margin) {
        y = endPt.y() + 26;
    } else if (startPt.y() >= 0 && startPt.y() - panelH - 10 >= margin) {
        y = startPt.y() - panelH - 10;
    } else {
        y = qMax(margin, viewRect.height() - panelH - margin);
    }

    move(x, y);
}

void InlineEditWidget::setStreamingState(bool streaming)
{
    m_streaming = streaming;
    if (streaming) {
        m_runBtn->setText(QStringLiteral("Stop"));
        m_runBtn->setIcon(QIcon::fromTheme(QStringLiteral("process-stop")));
        m_acceptBtn->setEnabled(false);
    } else {
        m_runBtn->setText(QStringLiteral("Generate"));
        m_runBtn->setIcon(QIcon::fromTheme(QStringLiteral("document-send")));
        m_acceptBtn->setEnabled(m_hasResult);
    }
}

void InlineEditWidget::onSubmitOrStop()
{
    if (!m_client || !m_view || !m_doc) {
        return;
    }
    if (m_streaming) {
        m_client->cancelInlineEditStream();
        setStreamingState(false);
        m_statusLabel->setText(QStringLiteral("Generation stopped."));
        m_statusLabel->show();
        reposition();
        return;
    }

    const QString instruction = m_instructionEdit->text().trimmed();
    if (instruction.isEmpty()) {
        m_instructionEdit->setFocus();
        return;
    }

    KTextEditor::Range targetRange = m_movingRange ? m_movingRange->toRange() : KTextEditor::Range(m_view->cursorPosition(), m_view->cursorPosition());
    if (!targetRange.isValid()) {
        targetRange = KTextEditor::Range(m_view->cursorPosition(), m_view->cursorPosition());
    }

    // Re-read latest text from the tracked range in case user edited the buffer
    m_originalText = m_hasSelection ? m_doc->text(targetRange) : QString();
    const auto lines = effectiveOneBasedLines(targetRange);
    m_startLine = lines.first;
    m_endLine = lines.second;

    const int totalLines = qMax(1, m_doc->lines());
    const int preStart = qMax(0, targetRange.start().line() - 150);
    const int sufEnd = qMin(totalLines - 1, targetRange.end().line() + 100);

    InlineEditPayload payload;
    payload.instruction = instruction;
    payload.selectedText = m_originalText;
    payload.prefix = m_doc->text(KTextEditor::Range(KTextEditor::Cursor(preStart, 0), targetRange.start()));
    payload.suffix = m_doc->text(KTextEditor::Range(targetRange.end(), KTextEditor::Cursor(sufEnd, m_doc->lineLength(sufEnd))));
    payload.language = m_doc->highlightingMode();
    payload.filename = m_doc->documentName();
    payload.filePath = m_doc->url().toLocalFile();
    payload.workspaceDir = m_workspaceDir;
    payload.startLine = m_startLine;
    payload.endLine = m_endLine;

    m_rawStreamed.clear();
    m_proposedCode.clear();
    m_hasResult = false;
    setStreamingState(true);

    m_statusLabel->setStyleSheet(QStringLiteral("font-size: 11px; color: #3daee9;"));
    m_statusLabel->setText(QStringLiteral("⟳ Generating inline edit…"));
    m_statusLabel->show();
    m_diffView->show();
    m_diffView->setHtml(QStringLiteral("<i style=\"color:gray;\">Waiting for model response…</i>"));
    m_actionRow->hide();
    reposition();

    m_client->startInlineEditStream(payload);
}

void InlineEditWidget::onEditDelta(const QString &delta)
{
    if (!m_streaming) {
        return;
    }
    m_rawStreamed.append(delta);
    if (!m_previewTimer.isActive()) {
        m_previewTimer.start();
    }
}

void InlineEditWidget::onEditFinished(const QString &cleanedCode)
{
    if (!m_streaming) {
        return;
    }
    m_previewTimer.stop();
    m_proposedCode = cleanedCode.isEmpty() && !m_rawStreamed.isEmpty() ? stripFencesQuick(m_rawStreamed) : cleanedCode;
    m_hasResult = true;
    setStreamingState(false);

    if (m_proposedCode.isEmpty() && !m_hasSelection) {
        m_statusLabel->setStyleSheet(QStringLiteral("font-size: 11px; color: #e67e22;"));
        m_statusLabel->setText(QStringLiteral("The model did not return any code to insert."));
        m_statusLabel->show();
        m_actionRow->hide();
        reposition();
        return;
    }

    m_statusLabel->hide();
    updateDiffPreview(true);
    m_actionRow->show();
    m_acceptBtn->setEnabled(true);
    m_acceptBtn->setFocus();
    reposition();
}

void InlineEditWidget::onEditError(const QString &error)
{
    if (!m_streaming) {
        return;
    }
    m_previewTimer.stop();
    setStreamingState(false);
    m_hasResult = false;
    m_statusLabel->setStyleSheet(QStringLiteral("font-size: 11px; color: #e74c3c;"));
    m_statusLabel->setText(QStringLiteral("Error: %1").arg(error));
    m_statusLabel->show();
    m_actionRow->hide();
    reposition();
}

void InlineEditWidget::onAcceptClicked()
{
    if (!m_hasResult || !m_view || !m_doc) {
        return;
    }
    KTextEditor::Range targetRange = m_movingRange ? m_movingRange->toRange() : KTextEditor::Range(m_view->cursorPosition(), m_view->cursorPosition());
    if (!targetRange.isValid()) {
        return;
    }

    const KTextEditor::Cursor startCursor = targetRange.start();
    const QString replacement = m_proposedCode;

    clearMovingRange();

    {
        KTextEditor::Document::EditingTransaction tx(m_doc);
        if (m_hasSelection) {
            m_doc->replaceText(targetRange, replacement);
        } else {
            m_doc->insertText(startCursor, replacement);
        }
    }

    // Move cursor to end of applied edit and select it briefly or leave cursor cleanly positioned
    const QStringList lines = replacement.split(QLatin1Char('\n'));
    KTextEditor::Cursor endCursor = startCursor;
    if (lines.size() == 1) {
        endCursor.setColumn(startCursor.column() + lines.first().size());
    } else {
        endCursor.setLine(startCursor.line() + static_cast<int>(lines.size()) - 1);
        endCursor.setColumn(lines.last().size());
    }
    m_view->setSelection(KTextEditor::Range(startCursor, endCursor));
    m_view->setCursorPosition(endCursor);

    Q_EMIT editAccepted();
    closePanel(true);
}

void InlineEditWidget::onCopyClicked()
{
    if (auto *cb = QApplication::clipboard()) {
        cb->setText(m_hasResult ? m_proposedCode : stripFencesQuick(m_rawStreamed));
    }
}

void InlineEditWidget::onRetryClicked()
{
    m_instructionEdit->setFocus();
    m_instructionEdit->selectAll();
}

QString InlineEditWidget::stripFencesQuick(const QString &raw)
{
    QString s = raw;
    s.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    static const QRegularExpression openFence(QStringLiteral("^\\s*```[a-zA-Z0-9_+-]*\\n"));
    static const QRegularExpression closeFence(QStringLiteral("\\n?```\\s*$"));
    s.remove(openFence);
    s.remove(closeFence);
    return s;
}

void InlineEditWidget::updateDiffPreview(bool finalResult)
{
    const QString candidate = finalResult ? m_proposedCode : stripFencesQuick(m_rawStreamed);
    const bool isDark = (m_view ? m_view->palette() : palette()).color(QPalette::Window).lightness() < 128;
    int added = 0;
    int removed = 0;
    const QString langHint = m_doc ? m_doc->highlightingMode() : QString();
    const QString html = renderUnifiedDiffHtml(m_originalText, candidate, m_hasSelection, isDark, added, removed, langHint);

    auto *bar = m_diffView->verticalScrollBar();
    QWidget *vp = m_diffView->viewport();
    m_diffView->setUpdatesEnabled(false);
    if (vp) {
        vp->setUpdatesEnabled(false);
    }
    {
        QSignalBlocker sb(bar);
        m_diffView->setHtml(html);
        if (QTextDocument *doc = m_diffView->document()) {
            if (QAbstractTextDocumentLayout *docLayout = doc->documentLayout()) {
                (void)docLayout->documentSize();
            }
        }
        if (bar) {
            bar->setValue(finalResult ? 0 : bar->maximum());
        }
    }
    if (vp) {
        vp->setUpdatesEnabled(true);
        vp->update();
    }
    m_diffView->setUpdatesEnabled(true);

    const auto ep = KateCopilotUI::EditorPalette::fromEditor(m_view ? m_view->palette() : palette());
    const QString addColor = ep.successFg.name();
    const QString remColor = ep.errorFg.name();
    if (finalResult) {
        if (m_hasSelection && candidate == m_originalText) {
            m_diffStatsLabel->setText(QStringLiteral("No changes compared to the original selection"));
        } else if (m_hasSelection) {
            m_diffStatsLabel->setText(QStringLiteral(
                                          "<span style=\"color:%1; font-weight:600;\">+%2</span> / "
                                          "<span style=\"color:%3; font-weight:600;\">-%4</span> lines")
                                          .arg(addColor)
                                          .arg(added)
                                          .arg(remColor)
                                          .arg(removed));
        } else {
            m_diffStatsLabel->setText(added == 1
                                          ? QStringLiteral("<span style=\"color:%1; font-weight:600;\">+1 line to insert</span>").arg(addColor)
                                          : QStringLiteral("<span style=\"color:%1; font-weight:600;\">+%2 lines to insert</span>").arg(addColor).arg(added));
        }
        reposition();
    }
}

QString InlineEditWidget::renderUnifiedDiffHtml(const QString &originalText,
                                                const QString &proposedText,
                                                bool hasSelection,
                                                bool isDark,
                                                int &addedLines,
                                                int &removedLines,
                                                const QString &languageHint,
                                                int contextLines)
{
    Q_UNUSED(isDark);
    addedLines = 0;
    removedLines = 0;

    const auto ep = KateCopilotUI::EditorPalette::fromEditor(QApplication::palette());
    const QString bgHex = ep.editorBg.name();
    const QString normFg = ep.editorFg.name();
    const QString gutterBg = ep.panelBg.name();
    const QString gutterFg = ep.mutedFg.name();
    const QString borderHex = ep.border.name();
    const QString hunkBg = ep.accentSoftBg.name();
    const QString hunkFg = ep.accentText.name();
    const QString addBg = KateCopilotUI::blendColors(ep.editorBg, ep.successFg, ep.isDark ? 0.17 : 0.14).name();
    const QString addSignBg = KateCopilotUI::blendColors(ep.editorBg, ep.successFg, ep.isDark ? 0.28 : 0.22).name();
    const QString addFg = ep.successFg.name();
    const QString remBg = KateCopilotUI::blendColors(ep.editorBg, ep.errorFg, ep.isDark ? 0.18 : 0.14).name();
    const QString remSignBg = KateCopilotUI::blendColors(ep.editorBg, ep.errorFg, ep.isDark ? 0.29 : 0.22).name();
    const QString remFg = ep.errorFg.name();
    const QString monoFam = ep.monoFont.family().isEmpty() ? QStringLiteral("monospace") : ep.monoFont.family();
    const int diffPt = qBound(9, ep.monoFont.pointSize() > 0 ? ep.monoFont.pointSize() : 10, 14);

    auto normalizeText = [](QString s) -> QString {
        s.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        s.replace(QLatin1Char('\r'), QLatin1Char('\n'));
        return s;
    };

    const QString normOld = normalizeText(originalText);
    const QString normNew = normalizeText(proposedText);
    const QStringList oldLines = normOld.isEmpty() ? QStringList() : normOld.split(QLatin1Char('\n'));
    const QStringList newLines = normNew.isEmpty() ? QStringList() : normNew.split(QLatin1Char('\n'));

    // Syntax-highlight full before/after buffers once so multiline strings & comments keep accurate colors!
    auto highlightLines = [&](const QString &fullText, const QStringList &plainLines) -> QStringList {
        if (plainLines.isEmpty()) {
            return {};
        }
        if (!languageHint.isEmpty()) {
            const QString hlAll = KateCopilotUI::highlightCodeToHtml(fullText, languageHint, ep);
            const QStringList hlList = hlAll.split(QLatin1Char('\n'));
            if (hlList.size() == plainLines.size()) {
                return hlList;
            }
        }
        QStringList escaped;
        escaped.reserve(plainLines.size());
        for (const QString &ln : plainLines) {
            QString e = ln;
            e.replace(QLatin1Char('\t'), QStringLiteral("    "));
            escaped.append(e.toHtmlEscaped());
        }
        return escaped;
    };

    const QStringList oldHl = highlightLines(normOld, oldLines);
    const QStringList newHl = highlightLines(normNew, newLines);

    struct DiffRow {
        char kind = ' '; // ' ', '+', '-'
        int oldLine = 0; // 1-based, 0 = empty
        int newLine = 0; // 1-based, 0 = empty
        QString codeHtml;
    };

    QVector<DiffRow> rows;
    if (!hasSelection) {
        rows.reserve(newLines.size());
        for (int idx = 0; idx < newLines.size(); ++idx) {
            ++addedLines;
            rows.append({'+', 0, idx + 1, newHl.at(idx)});
        }
    } else {
        const int m = static_cast<int>(oldLines.size());
        const int n = static_cast<int>(newLines.size());

        // Trim common prefix and suffix before LCS so even large files diff cleanly and fast
        int pref = 0;
        while (pref < m && pref < n && oldLines.at(pref) == newLines.at(pref)) {
            ++pref;
        }
        int suf = 0;
        while (suf < (m - pref) && suf < (n - pref) && oldLines.at(m - 1 - suf) == newLines.at(n - 1 - suf)) {
            ++suf;
        }

        for (int p = 0; p < pref; ++p) {
            rows.append({' ', p + 1, p + 1, newHl.at(p)});
        }

        const int midM = m - pref - suf;
        const int midN = n - pref - suf;
        if (static_cast<qint64>(midM) * static_cast<qint64>(midN) > 810000) {
            for (int i = 0; i < midM; ++i) {
                ++removedLines;
                rows.append({'-', pref + i + 1, 0, oldHl.at(pref + i)});
            }
            for (int j = 0; j < midN; ++j) {
                ++addedLines;
                rows.append({'+', 0, pref + j + 1, newHl.at(pref + j)});
            }
        } else if (midM > 0 || midN > 0) {
            std::vector<int> dp(static_cast<size_t>(midM + 1) * static_cast<size_t>(midN + 1), 0);
            auto at = [&](int i, int j) -> int & {
                return dp[static_cast<size_t>(i) * static_cast<size_t>(midN + 1) + static_cast<size_t>(j)];
            };
            for (int i = midM - 1; i >= 0; --i) {
                for (int j = midN - 1; j >= 0; --j) {
                    if (oldLines.at(pref + i) == newLines.at(pref + j)) {
                        at(i, j) = at(i + 1, j + 1) + 1;
                    } else {
                        at(i, j) = std::max(at(i + 1, j), at(i, j + 1));
                    }
                }
            }
            int i = 0;
            int j = 0;
            while (i < midM || j < midN) {
                if (i < midM && j < midN && oldLines.at(pref + i) == newLines.at(pref + j)) {
                    rows.append({' ', pref + i + 1, pref + j + 1, newHl.at(pref + j)});
                    ++i;
                    ++j;
                } else if (i < midM && (j == midN || at(i + 1, j) >= at(i, j + 1))) {
                    ++removedLines;
                    rows.append({'-', pref + i + 1, 0, oldHl.at(pref + i)});
                    ++i;
                } else {
                    ++addedLines;
                    rows.append({'+', 0, pref + j + 1, newHl.at(pref + j)});
                    ++j;
                }
            }
        }

        for (int s = 0; s < suf; ++s) {
            const int oi = m - suf + s;
            const int ni = n - suf + s;
            rows.append({' ', oi + 1, ni + 1, newHl.at(ni)});
        }
    }

    // Decide which rows to show (collapse long unchanged stretches when contextLines >= 0)
    const int totalRows = rows.size();
    QVector<bool> visible(totalRows, true);
    if (contextLines >= 0 && totalRows > 0) {
        visible.fill(false);
        bool anyChange = false;
        for (int r = 0; r < totalRows; ++r) {
            if (rows.at(r).kind != ' ') {
                anyChange = true;
                const int lo = qMax(0, r - contextLines);
                const int hi = qMin(totalRows - 1, r + contextLines);
                for (int k = lo; k <= hi; ++k) {
                    visible[k] = true;
                }
            }
        }
        if (!anyChange) {
            visible.fill(true);
        }
    }

    QString html = QStringLiteral(
                       "<html><body style=\"margin:0; background-color:%1; color:%2; font-family:'%3',monospace; font-size:%4pt;\">"
                       "<table cellspacing=\"0\" cellpadding=\"0\" style=\"border-collapse:collapse; width:100%;\">")
                       .arg(bgHex, normFg, monoFam)
                       .arg(diffPt);

    auto appendHunkBanner = [&](int oldStart, int newStart, int skippedCount) {
        const QString label = (skippedCount > 0)
            ? QStringLiteral("@@ L%1 → L%2  ·  %3 unchanged lines hidden @@").arg(oldStart).arg(newStart).arg(skippedCount)
            : QStringLiteral("@@ L%1 → L%2 @@").arg(oldStart).arg(newStart);
        html.append(QStringLiteral(
                        "<tr style=\"background-color:%1;\">"
                        "<td colspan=\"4\" style=\"color:%2; padding:4px 10px; font-size:10px; font-weight:600; "
                        "border-top:1px solid %3; border-bottom:1px solid %3;\">%4</td>"
                        "</tr>")
                        .arg(hunkBg, hunkFg, borderHex, label.toHtmlEscaped()));
    };

    auto appendCodeRow = [&](const DiffRow &row) {
        QString rowBg = bgHex;
        QString signBg = gutterBg;
        QString signFg = gutterFg;
        QString marker = QStringLiteral("&nbsp;");
        if (row.kind == '+') {
            rowBg = addBg;
            signBg = addSignBg;
            signFg = addFg;
            marker = QStringLiteral("+");
        } else if (row.kind == '-') {
            rowBg = remBg;
            signBg = remSignBg;
            signFg = remFg;
            marker = QStringLiteral("-");
        }

        const QString oldNum = (row.oldLine > 0) ? QString::number(row.oldLine) : QStringLiteral("&nbsp;");
        const QString newNum = (row.newLine > 0) ? QString::number(row.newLine) : QStringLiteral("&nbsp;");
        const QString codeCell = row.codeHtml.isEmpty() ? QStringLiteral("&nbsp;") : row.codeHtml;

        html.append(QStringLiteral(
                        "<tr style=\"background-color:%1;\">"
                        "<td align=\"right\" style=\"background-color:%2; color:%3; padding:1px 6px; font-size:10px; white-space:pre;\">%4</td>"
                        "<td align=\"right\" style=\"background-color:%2; color:%3; padding:1px 6px; font-size:10px; border-right:1px solid %5; white-space:pre;\">%6</td>"
                        "<td align=\"center\" style=\"background-color:%2; color:%7; padding:1px 6px; font-weight:700; white-space:pre;\">%8</td>"
                        "<td style=\"background-color:%1; color:%9; padding:1px 8px; white-space:pre;\">%10</td>"
                        "</tr>")
                        .arg(rowBg, signBg, gutterFg, oldNum, borderHex, newNum, signFg, marker, normFg, codeCell));
    };

    int r = 0;
    while (r < totalRows) {
        if (!visible.at(r)) {
            int skipped = 0;
            while (r < totalRows && !visible.at(r)) {
                ++skipped;
                ++r;
            }
            if (r < totalRows) {
                const DiffRow &nextRow = rows.at(r);
                appendHunkBanner(qMax(1, nextRow.oldLine), qMax(1, nextRow.newLine), skipped);
            }
            continue;
        }
        appendCodeRow(rows.at(r));
        ++r;
    }

    html.append(QStringLiteral("</table></body></html>"));
    return html;
}

bool InlineEditWidget::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_view && event->type() == QEvent::Resize && isVisible()) {
        reposition();
    }
    if (watched == m_instructionEdit && event->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(event);
        if (ke->key() == Qt::Key_Escape) {
            if (m_streaming) {
                onSubmitOrStop();
            } else {
                closePanel(true);
            }
            return true;
        }
        if ((ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) && (ke->modifiers() & Qt::ControlModifier) && m_hasResult && !m_streaming) {
            onAcceptClicked();
            return true;
        }
    }
    return QFrame::eventFilter(watched, event);
}

void InlineEditWidget::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        if (m_streaming) {
            onSubmitOrStop();
        } else {
            closePanel(true);
        }
        event->accept();
        return;
    }
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && (event->modifiers() & Qt::ControlModifier) && m_hasResult && !m_streaming) {
        onAcceptClicked();
        event->accept();
        return;
    }
    QFrame::keyPressEvent(event);
}
