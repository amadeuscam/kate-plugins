#include "chatwidget.h"

#include "chatrenderer.h"
#include "copilotclient.h"
#include "copilotplugin.h"
#include "inlineeditwidget.h"

#include <KTextEditor/Document>
#include <KTextEditor/Editor>
#include <KTextEditor/MainWindow>
#include <KTextEditor/View>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTextBrowser>
#include <QToolButton>
#include <QVBoxLayout>

namespace
{
QPair<int, int> effectiveOneBasedLines(const KTextEditor::Range &range)
{
    const int startLine = range.start().line() + 1;
    int endLine = range.end().line() + 1;
    if (range.end().column() == 0 && range.end().line() > range.start().line()) {
        endLine = range.end().line();
    }
    return {startLine, qMax(startLine, endLine)};
}
}

ChatInputEdit::ChatInputEdit(QWidget *parent)
    : QPlainTextEdit(parent)
{
    setPlaceholderText(QStringLiteral("Pregunta algo a Kate Copilot… (Enter para enviar, Shift+Enter nueva línea)"));
    setMaximumHeight(96);
    setMinimumHeight(54);
}

void ChatInputEdit::keyPressEvent(QKeyEvent *event)
{
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && !(event->modifiers() & Qt::ShiftModifier)) {
        event->accept();
        Q_EMIT submitRequested();
        return;
    }
    QPlainTextEdit::keyPressEvent(event);
}

ChatWidget::ChatWidget(KateCopilotPlugin *plugin,
                       KTextEditor::MainWindow *mainWindow,
                       CopilotClient *client,
                       QWidget *parent)
    : QWidget(parent)
    , m_plugin(plugin)
    , m_mainWindow(mainWindow)
    , m_client(client)
{
    setObjectName(QStringLiteral("kateCopilotChatWidget"));
    setAutoFillBackground(true);

    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(8, 8, 8, 8);
    rootLayout->setSpacing(6);

    // Header row: status + model + actions
    auto *headerRow = new QHBoxLayout();
    headerRow->setSpacing(4);

    m_statusLabel = new QLabel(QStringLiteral("●"), this);
    m_statusLabel->setToolTip(QStringLiteral("Estado del backend local"));
    headerRow->addWidget(m_statusLabel);

    m_providerCombo = new QComboBox(this);
    m_providerCombo->addItem(QStringLiteral("GitHub Copilot"), QStringLiteral("github-copilot"));
    m_providerCombo->addItem(QStringLiteral("Ollama"), QStringLiteral("ollama"));
    m_providerCombo->addItem(QStringLiteral("OpenAI"), QStringLiteral("openai"));
    m_providerCombo->addItem(QStringLiteral("Gemini"), QStringLiteral("gemini"));
    m_providerCombo->addItem(QStringLiteral("Claude"), QStringLiteral("anthropic"));
    m_providerCombo->setToolTip(QStringLiteral("Cambiar proveedor de Chat rápidamente"));
    connect(m_providerCombo, &QComboBox::currentIndexChanged, this, &ChatWidget::onQuickProviderChanged);
    headerRow->addWidget(m_providerCombo);

    m_modelCombo = new QComboBox(this);
    m_modelCombo->setEditable(true);
    m_modelCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_modelCombo->setMinimumContentsLength(12);
    m_modelCombo->setToolTip(QStringLiteral("Modelo de Chat (igual que en VS Code)"));
    connect(m_modelCombo, &QComboBox::textActivated, this, &ChatWidget::onQuickModelChanged);
    if (m_modelCombo->lineEdit()) {
        connect(m_modelCombo->lineEdit(), &QLineEdit::editingFinished, this, [this]() {
            onQuickModelChanged(m_modelCombo->currentText());
        });
    }
    headerRow->addWidget(m_modelCombo, 1);

    auto *clearBtn = new QToolButton(this);
    clearBtn->setIcon(QIcon::fromTheme(QStringLiteral("edit-clear-all")));
    clearBtn->setToolTip(QStringLiteral("Nueva conversación"));
    connect(clearBtn, &QToolButton::clicked, this, &ChatWidget::onClearChat);
    headerRow->addWidget(clearBtn);

    auto *settingsBtn = new QToolButton(this);
    settingsBtn->setIcon(QIcon::fromTheme(QStringLiteral("configure")));
    settingsBtn->setToolTip(QStringLiteral("Configurar Kate Copilot"));
    connect(settingsBtn, &QToolButton::clicked, this, &ChatWidget::onOpenSettings);
    headerRow->addWidget(settingsBtn);

    rootLayout->addLayout(headerRow);

    // Context checkboxes
    auto *ctxRow = new QHBoxLayout();
    ctxRow->setSpacing(6);
    m_chkActiveFile = new QCheckBox(QStringLiteral("Archivo"), this);
    m_chkActiveFile->setChecked(true);
    m_chkActiveFile->setToolTip(QStringLiteral("Adjuntar el archivo activo como contexto de apoyo"));

    m_chkSelection = new QCheckBox(QStringLiteral("Selección"), this);
    m_chkSelection->setChecked(true);
    m_chkSelection->setToolTip(QStringLiteral("Adjuntar el texto seleccionado como foco principal"));
    connect(m_chkSelection, &QCheckBox::toggled, this, [this](bool) {
        refreshSelectionStatus();
    });

    m_chkOpenFiles = new QCheckBox(QStringLiteral("Abiertos"), this);
    m_chkOpenFiles->setChecked(false);
    m_chkOpenFiles->setToolTip(QStringLiteral("Adjuntar otros archivos abiertos en Kate"));

    m_chkAgentWrite = new QCheckBox(QStringLiteral("Agente (editar)"), this);
    m_chkAgentWrite->setChecked(false);
    m_chkAgentWrite->setToolTip(
        QStringLiteral("Permitir a GitHub Copilot editar archivos del proyecto directamente en disco.\n"
                       "Desactivado: propone el código en el chat con botón [Revisar y aplicar] y vista diff."));

    ctxRow->addWidget(m_chkActiveFile);
    ctxRow->addWidget(m_chkSelection);
    ctxRow->addWidget(m_chkOpenFiles);
    ctxRow->addWidget(m_chkAgentWrite);
    ctxRow->addStretch();
    rootLayout->addLayout(ctxRow);

    // Live selection status chip/banner
    m_selectionBanner = new QFrame(this);
    m_selectionBanner->setFrameShape(QFrame::StyledPanel);
    auto *selLayout = new QHBoxLayout(m_selectionBanner);
    selLayout->setContentsMargins(6, 3, 6, 3);
    selLayout->setSpacing(4);

    m_selectionLabel = new QLabel(this);
    m_selectionLabel->setWordWrap(false);
    m_selectionLabel->setTextFormat(Qt::PlainText);
    m_selectionLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_selectionLabel->setMinimumWidth(0);
    selLayout->addWidget(m_selectionLabel, 1);

    m_pinSelectionBtn = new QToolButton(m_selectionBanner);
    m_pinSelectionBtn->setText(QStringLiteral("Fijar"));
    m_pinSelectionBtn->setCheckable(true);
    m_pinSelectionBtn->setAutoRaise(true);
    m_pinSelectionBtn->setToolTip(QStringLiteral("Fijar esta selección para que no se pierda al mover el cursor"));
    connect(m_pinSelectionBtn, &QToolButton::toggled, this, &ChatWidget::onTogglePinSelection);
    selLayout->addWidget(m_pinSelectionBtn);

    m_inlineEditBtn = new QToolButton(m_selectionBanner);
    m_inlineEditBtn->setIcon(QIcon(QStringLiteral(":/icons/kate-copilot-inline.svg")));
    m_inlineEditBtn->setText(QStringLiteral("Inline"));
    m_inlineEditBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_inlineEditBtn->setAutoRaise(true);
    m_inlineEditBtn->setToolTip(QStringLiteral("Abrir Edición inline sobre la selección actual (Ctrl+Alt+I)"));
    connect(m_inlineEditBtn, &QToolButton::clicked, this, &ChatWidget::inlineEditRequested);
    selLayout->addWidget(m_inlineEditBtn);

    rootLayout->addWidget(m_selectionBanner);

    // Quick actions
    auto *quickRow = new QHBoxLayout();
    quickRow->setSpacing(5);
    auto *explainBtn = new QPushButton(QStringLiteral("Explicar"), this);
    explainBtn->setObjectName(QStringLiteral("copilotQuickChip"));
    explainBtn->setToolTip(QStringLiteral("Explicar la selección o archivo actual"));
    connect(explainBtn, &QPushButton::clicked, this, &ChatWidget::onExplainSelection);

    auto *fixBtn = new QPushButton(QStringLiteral("Mejorar / Corregir"), this);
    fixBtn->setObjectName(QStringLiteral("copilotQuickChip"));
    fixBtn->setToolTip(QStringLiteral("Detectar errores o mejorar la selección actual"));
    connect(fixBtn, &QPushButton::clicked, this, &ChatWidget::onRefactorSelection);

    auto *inlineBtn = new QPushButton(QIcon(QStringLiteral(":/icons/kate-copilot-inline.svg")), QStringLiteral("Edición inline"), this);
    inlineBtn->setObjectName(QStringLiteral("copilotQuickChip"));
    inlineBtn->setToolTip(QStringLiteral("Editar la selección o generar código en el editor (Ctrl+Alt+I)"));
    connect(inlineBtn, &QPushButton::clicked, this, &ChatWidget::inlineEditRequested);

    quickRow->addWidget(explainBtn);
    quickRow->addWidget(fixBtn);
    quickRow->addWidget(inlineBtn);
    quickRow->addStretch();
    rootLayout->addLayout(quickRow);

    // Chat transcript
    m_transcript = new QTextBrowser(this);
    m_transcript->setObjectName(QStringLiteral("copilotTranscript"));
    m_transcript->setOpenLinks(false);
    m_transcript->setOpenExternalLinks(false);
    m_transcript->setReadOnly(true);
    m_transcript->setFrameShape(QFrame::NoFrame);
    connect(m_transcript, &QTextBrowser::anchorClicked, this, &ChatWidget::onAnchorClicked);
    rootLayout->addWidget(m_transcript, 1);

    // Input area
    m_input = new ChatInputEdit(this);
    m_input->setObjectName(QStringLiteral("copilotInput"));
    connect(m_input, &ChatInputEdit::submitRequested, this, &ChatWidget::onSendOrStop);
    rootLayout->addWidget(m_input);

    auto *bottomRow = new QHBoxLayout();
    bottomRow->addStretch();
    m_sendBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("document-send")), QStringLiteral("Enviar"), this);
    m_sendBtn->setObjectName(QStringLiteral("copilotSendBtn"));
    connect(m_sendBtn, &QPushButton::clicked, this, &ChatWidget::onSendOrStop);
    bottomRow->addWidget(m_sendBtn);
    rootLayout->addLayout(bottomRow);

    connect(m_client, &CopilotClient::backendStatusChanged, this, &ChatWidget::onBackendStatusChanged);
    connect(m_client, &CopilotClient::modelsReceived, this, &ChatWidget::onModelsReceived);
    connect(m_client, &CopilotClient::chatDelta, this, &ChatWidget::onChatDelta);
    connect(m_client, &CopilotClient::chatFinished, this, &ChatWidget::onChatFinished);
    connect(m_client, &CopilotClient::chatError, this, &ChatWidget::onChatError);

    m_selectionRefreshTimer.setSingleShot(true);
    m_selectionRefreshTimer.setInterval(65);
    connect(&m_selectionRefreshTimer, &QTimer::timeout, this, &ChatWidget::refreshSelectionStatus);

    m_renderTimer.setSingleShot(true);
    m_renderTimer.setInterval(45);
    connect(&m_renderTimer, &QTimer::timeout, this, [this]() {
        renderConversation(false);
    });

    m_copyFeedbackTimer.setSingleShot(true);
    m_copyFeedbackTimer.setInterval(1500);
    connect(&m_copyFeedbackTimer, &QTimer::timeout, this, [this]() {
        if (m_copiedBlockIndex != -1) {
            m_copiedBlockIndex = -1;
            renderConversation(false);
        }
    });

    if (KTextEditor::Editor *editor = KTextEditor::Editor::instance()) {
        connect(editor, &KTextEditor::Editor::configChanged, this, [this](KTextEditor::Editor *) {
            onEditorThemeChanged();
        });
        connect(editor, &KTextEditor::Editor::repositoryReloaded, this, [this](KTextEditor::Editor *) {
            onEditorThemeChanged();
        });
        m_lastEditorThemeName = editor->theme().name();
    }

    if (m_mainWindow) {
        connect(m_mainWindow, &KTextEditor::MainWindow::viewChanged, this, &ChatWidget::onActiveViewChanged);
        onActiveViewChanged(m_mainWindow->activeView());
    }

    m_lastWindowBg = palette().color(QPalette::Window);
    refreshHeaderFromConfig();
    applyThemePolish();
    refreshSelectionStatus();
    onBackendStatusChanged(m_client->isBackendOnline(),
                           m_client->isBackendOnline() ? QStringLiteral("Conectado") : QStringLiteral("Conectando..."));
    renderConversation(true);
}

bool ChatWidget::isDarkTheme() const
{
    return KateCopilotUI::EditorPalette::fromEditor(palette()).isDark;
}

void ChatWidget::onEditorThemeChanged()
{
    if (m_applyingTheme) {
        return;
    }
    const auto ep = KateCopilotUI::EditorPalette::fromEditor(palette());
    m_lastEditorThemeName = ep.themeName;
    m_lastBannerState = -1;
    applyThemePolish();
    refreshSelectionStatus();
    renderConversation(false);
}

QString ChatWidget::activeEditorLanguage() const
{
    if (!m_mainWindow) {
        return QString();
    }
    if (KTextEditor::View *v = m_mainWindow->activeView()) {
        if (KTextEditor::Document *d = v->document()) {
            return d->highlightingMode();
        }
    }
    return QString();
}

void ChatWidget::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (m_applyingTheme) {
        return;
    }
    if (event->type() == QEvent::ApplicationPaletteChange) {
        const QColor curBg = QApplication::palette().color(QPalette::Window);
        const QString curTheme = KTextEditor::Editor::instance() ? KTextEditor::Editor::instance()->theme().name() : QString();
        if (curBg != m_lastWindowBg || curTheme != m_lastEditorThemeName) {
            m_lastWindowBg = curBg;
            if (!m_themeUpdateQueued) {
                m_themeUpdateQueued = true;
                QTimer::singleShot(0, this, [this]() {
                    m_themeUpdateQueued = false;
                    onEditorThemeChanged();
                });
            }
        }
    }
}

void ChatWidget::applyThemePolish()
{
    if (m_applyingTheme) {
        return;
    }
    m_applyingTheme = true;

    const auto ep = KateCopilotUI::EditorPalette::fromEditor(QApplication::palette());

    const QString panelBg = ep.panelBg.name();
    const QString cardBg = ep.cardBg.name();
    const QString inputBg = ep.inputBg.name();
    const QString borderCol = ep.border.name();
    const QString strongBorder = ep.strongBorder.name();
    const QString focusCol = ep.accent.name();
    const QString accentHover = ep.accentHover.name();
    const QString accentSoft = ep.accentSoftBg.name();
    const QString accentText = ep.accentText.name();
    const QString buttonFg = ep.buttonFg.name();
    const QString textCol = ep.editorFg.name();
    const QString mutedCol = ep.mutedFg.name();
    const QString transcriptBg = ep.editorBg.name();
    const QString sbHandle = ep.scrollbarHandle.name();
    const QString sbHover = ep.scrollbarHover.name();

    setStyleSheet(QStringLiteral(
                      "#kateCopilotChatWidget { background-color: %1; color: %2; }"
                      "#kateCopilotChatWidget QComboBox {"
                      "  background-color: %3; color: %2; border: 1px solid %4; border-radius: 6px; padding: 3px 8px;"
                      "}"
                      "#kateCopilotChatWidget QComboBox:hover { border-color: %5; }"
                      "#kateCopilotChatWidget QComboBox:focus { border-color: %6; }"
                      "#kateCopilotChatWidget QComboBox QAbstractItemView {"
                      "  background-color: %3; color: %2; border: 1px solid %5; selection-background-color: %7; selection-color: %8;"
                      "}"
                      "#kateCopilotChatWidget QToolButton {"
                      "  background: transparent; color: %2; border: 1px solid transparent; border-radius: 5px; padding: 3px 5px;"
                      "}"
                      "#kateCopilotChatWidget QToolButton:hover { background-color: %7; border-color: %4; }"
                      "#kateCopilotChatWidget QToolButton:checked { background-color: %7; color: %8; border-color: %6; }"
                      "#kateCopilotChatWidget QCheckBox { color: %9; spacing: 5px; font-size: 11px; }"
                      "#kateCopilotChatWidget QCheckBox:hover { color: %2; }"
                      "#kateCopilotChatWidget QPushButton#copilotQuickChip {"
                      "  background-color: %10; color: %2; border: 1px solid %4; border-radius: 6px; padding: 4px 9px; font-size: 11px;"
                      "}"
                      "#kateCopilotChatWidget QPushButton#copilotQuickChip:hover {"
                      "  background-color: %7; border-color: %6; color: %8;"
                      "}"
                      "QScrollBar:vertical { background: transparent; width: 7px; margin: 2px 1px; }"
                      "QScrollBar::handle:vertical { background: %11; border-radius: 3px; min-height: 24px; }"
                      "QScrollBar::handle:vertical:hover { background: %12; }"
                      "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }"
                      "QScrollBar:horizontal { background: transparent; height: 7px; margin: 1px 2px; }"
                      "QScrollBar::handle:horizontal { background: %11; border-radius: 3px; min-width: 24px; }"
                      "QScrollBar::handle:horizontal:hover { background: %12; }"
                      "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0px; }")
                      .arg(panelBg,
                           textCol,
                           inputBg,
                           borderCol,
                           strongBorder,
                           focusCol,
                           accentSoft,
                           accentText,
                           mutedCol,
                           cardBg,
                           sbHandle,
                           sbHover));

    if (m_input) {
        m_input->setStyleSheet(QStringLiteral(
                                   "QPlainTextEdit { background-color: %1; color: %2; border: 1px solid %3; border-radius: 8px; padding: 6px 8px; }"
                                   "QPlainTextEdit:focus { border: 1.5px solid %4; }")
                                   .arg(inputBg, textCol, borderCol, focusCol));
    }
    if (m_transcript) {
        m_transcript->setStyleSheet(QStringLiteral(
                                        "QTextBrowser { background-color: %1; color: %2; border: 1px solid %3; border-radius: 8px; padding: 6px; }")
                                        .arg(transcriptBg, textCol, borderCol));
    }
    if (m_sendBtn && !m_streaming) {
        m_sendBtn->setStyleSheet(QStringLiteral(
                                     "QPushButton { background-color: %1; color: %2; border: none; border-radius: 6px; padding: 5px 14px; font-weight: 600; }"
                                     "QPushButton:hover { background-color: %3; }")
                                     .arg(focusCol, buttonFg, accentHover));
    }

    m_lastWindowBg = QApplication::palette().color(QPalette::Window);
    m_applyingTheme = false;
}

void ChatWidget::onActiveViewChanged(KTextEditor::View *view)
{
    if (m_trackedView == view) {
        refreshSelectionStatus();
        return;
    }
    if (m_trackedView) {
        disconnect(m_trackedView, nullptr, this, nullptr);
    }
    m_trackedView = view;
    if (m_trackedView) {
        connect(m_trackedView, &KTextEditor::View::selectionChanged, this, [this](KTextEditor::View *) {
            m_selectionRefreshTimer.start();
        });
        connect(m_trackedView, &QObject::destroyed, this, [this]() {
            m_trackedView = nullptr;
            m_selectionRefreshTimer.start();
        });
    }
    refreshSelectionStatus();
}

ChatWidget::SelectionSnapshot ChatWidget::captureLiveSelection() const
{
    SelectionSnapshot snap;
    if (!m_mainWindow) {
        return snap;
    }
    KTextEditor::View *activeView = m_mainWindow->activeView();
    if (!activeView || !activeView->selection()) {
        return snap;
    }
    const QString text = activeView->selectionText();
    if (text.isEmpty()) {
        return snap;
    }
    KTextEditor::Document *doc = activeView->document();
    const KTextEditor::Range range = activeView->selectionRange();
    const auto lines = effectiveOneBasedLines(range);

    snap.doc = doc;
    snap.range = range;
    snap.text = text;
    snap.filename = doc ? doc->documentName() : QString();
    snap.path = doc ? doc->url().toLocalFile() : QString();
    snap.language = doc ? doc->highlightingMode() : QString();
    snap.startLine = lines.first;
    snap.endLine = lines.second;
    return snap;
}

ChatWidget::SelectionSnapshot ChatWidget::effectiveSelection() const
{
    if (m_selectionPinned && m_pinnedSelection.isValid()) {
        return m_pinnedSelection;
    }
    return captureLiveSelection();
}

QString ChatWidget::formatSelectionSummary(const SelectionSnapshot &sel)
{
    if (!sel.isValid()) {
        return QString();
    }
    const int lineCount = qMax(1, sel.endLine - sel.startLine + 1);
    const QString rangePart = (sel.startLine == sel.endLine)
        ? QStringLiteral("L%1").arg(sel.startLine)
        : QStringLiteral("L%1–L%2 (%3 líneas)").arg(sel.startLine).arg(sel.endLine).arg(lineCount);
    if (!sel.filename.isEmpty()) {
        return QStringLiteral("%1 · %2").arg(sel.filename, rangePart);
    }
    return rangePart;
}

void ChatWidget::refreshSelectionStatus()
{
    const SelectionSnapshot sel = effectiveSelection();
    const bool selEnabled = m_chkSelection->isChecked();
    const auto ep = KateCopilotUI::EditorPalette::fromEditor(palette());
    const bool dark = ep.isDark;

    int newState = 0; // 0 = none, 1 = active, 2 = disabled
    if (sel.isValid() && selEnabled) {
        newState = 1;
    } else if (sel.isValid() && !selEnabled) {
        newState = 2;
    }

    const bool styleChanged = (newState != m_lastBannerState || dark != m_lastBannerDark);
    m_lastBannerState = newState;
    m_lastBannerDark = dark;

    if (newState == 1) {
        const QString prefix = m_selectionPinned ? QStringLiteral("📌 Fijada: ") : QStringLiteral("✂ Selección: ");
        const QString newLabel = prefix + formatSelectionSummary(sel);
        if (m_selectionLabel->text() != newLabel) {
            m_selectionLabel->setText(newLabel);
        }
        const QStringList previewLines = sel.text.split(QLatin1Char('\n')).mid(0, 14);
        QString tip = previewLines.join(QLatin1Char('\n'));
        if (sel.text.count(QLatin1Char('\n')) >= 14) {
            tip.append(QStringLiteral("\n…"));
        }
        m_selectionBanner->setToolTip(tip);
        if (styleChanged) {
            m_selectionBanner->setStyleSheet(
                QStringLiteral(
                    "QFrame { background-color: %1; border: 1px solid %2; border-radius: 6px; }"
                    "QLabel { background: transparent; border: none; font-size: 11px; font-weight: 600; color: %3; }")
                    .arg(ep.accentSoftBg.name(), ep.accentBorder.name(), ep.accentText.name()));
        }
        m_pinSelectionBtn->setEnabled(true);
        m_pinSelectionBtn->setText(m_selectionPinned ? QStringLiteral("Soltar") : QStringLiteral("Fijar"));
        m_inlineEditBtn->setEnabled(true);
    } else if (newState == 2) {
        const QString newLabel = QStringLiteral("✂ Selección (%1) — desactivada").arg(formatSelectionSummary(sel));
        if (m_selectionLabel->text() != newLabel) {
            m_selectionLabel->setText(newLabel);
        }
        m_selectionBanner->setToolTip(QStringLiteral("Marca la casilla «Selección» para enviarla a Copilot."));
        if (styleChanged) {
            m_selectionBanner->setStyleSheet(
                QStringLiteral(
                    "QFrame { background-color: %1; border: 1px dashed %2; border-radius: 6px; }"
                    "QLabel { background: transparent; border: none; font-size: 11px; color: %3; }")
                    .arg(ep.cardBg.name(), ep.strongBorder.name(), ep.mutedFg.name()));
        }
        m_pinSelectionBtn->setEnabled(true);
        m_inlineEditBtn->setEnabled(true);
    } else {
        const QString emptyLabel = QStringLiteral("Sin selección activa");
        if (m_selectionLabel->text() != emptyLabel) {
            m_selectionLabel->setText(emptyLabel);
        }
        m_selectionBanner->setToolTip(QStringLiteral("Selecciona líneas en Kate para enfocar el chat o usar Edición inline (Ctrl+Alt+I)."));
        if (styleChanged) {
            m_selectionBanner->setStyleSheet(
                QStringLiteral(
                    "QFrame { background-color: %1; border: 1px solid %2; border-radius: 6px; }"
                    "QLabel { background: transparent; border: none; font-size: 11px; color: %3; }")
                    .arg(ep.cardBg.name(), ep.border.name(), ep.mutedFg.name()));
        }
        if (m_pinSelectionBtn->isChecked()) {
            m_pinSelectionBtn->setChecked(false);
        }
        m_pinSelectionBtn->setEnabled(false);
        m_pinSelectionBtn->setText(QStringLiteral("Fijar"));
        m_inlineEditBtn->setEnabled(true);
    }
}

void ChatWidget::onTogglePinSelection(bool pinned)
{
    if (pinned) {
        const SelectionSnapshot live = captureLiveSelection();
        if (live.isValid()) {
            m_pinnedSelection = live;
            m_selectionPinned = true;
            m_chkSelection->setChecked(true);
        } else {
            m_selectionPinned = false;
            m_pinSelectionBtn->setChecked(false);
        }
    } else {
        m_selectionPinned = false;
        m_pinnedSelection = SelectionSnapshot{};
    }
    refreshSelectionStatus();
}

void ChatWidget::refreshHeaderFromConfig()
{
    const CopilotConfig &cfg = m_client->config();
    m_updatingCombo = true;
    const int idx = m_providerCombo->findData(cfg.chatProvider);
    if (idx >= 0) {
        m_providerCombo->setCurrentIndex(idx);
    }
    if (m_modelCombo->currentText() != cfg.chatModel) {
        m_modelCombo->setCurrentText(cfg.chatModel);
    }
    m_updatingCombo = false;
    m_modelCombo->setToolTip(
        QStringLiteral("Chat: %1 / %2\nGhost text: %3 / %4")
            .arg(cfg.chatProvider, cfg.chatModel, cfg.completionProvider, cfg.completionModel));
    if (m_client->isBackendOnline() && m_lastLoadedModelsProvider != cfg.chatProvider) {
        m_lastLoadedModelsProvider = cfg.chatProvider;
        m_client->fetchModels(cfg.chatProvider);
    }
}

void ChatWidget::onQuickProviderChanged(int)
{
    if (m_updatingCombo || !m_plugin) {
        return;
    }
    const QString prov = m_providerCombo->currentData().toString();
    CopilotConfig cfg = m_plugin->config();
    if (cfg.chatProvider == prov) {
        return;
    }
    cfg.chatProvider = prov;
    const ProviderSettings ps = cfg.providers.value(prov);
    if (!ps.defaultChatModel.isEmpty()) {
        cfg.chatModel = ps.defaultChatModel;
    }
    m_plugin->applyConfig(cfg);
    m_lastLoadedModelsProvider = prov;
    m_client->fetchModels(prov);
}

void ChatWidget::onQuickModelChanged(const QString &model)
{
    if (m_updatingCombo || !m_plugin) {
        return;
    }
    const QString trimmed = model.trimmed();
    if (trimmed.isEmpty()) {
        return;
    }
    CopilotConfig cfg = m_plugin->config();
    if (cfg.chatModel == trimmed) {
        return;
    }
    cfg.chatModel = trimmed;
    m_plugin->applyConfig(cfg);
}

void ChatWidget::onModelsReceived(const QString &provider, const QStringList &models)
{
    if (models.isEmpty() || provider != m_providerCombo->currentData().toString()) {
        return;
    }
    const QString current = m_client->config().chatModel;
    m_updatingCombo = true;
    m_modelCombo->clear();
    m_modelCombo->addItems(models);
    m_modelCombo->setCurrentText(current.isEmpty() ? models.first() : current);
    m_updatingCombo = false;
}

void ChatWidget::onBackendStatusChanged(bool online, const QString &message)
{
    m_statusLabel->setStyleSheet(online ? QStringLiteral("color: #2ecc71; font-size: 14px;")
                                        : QStringLiteral("color: #e67e22; font-size: 14px;"));
    m_statusLabel->setToolTip(message);
    if (online) {
        m_lastLoadedModelsProvider = m_client->config().chatProvider;
        m_client->fetchModels(m_lastLoadedModelsProvider);
    }
}

void ChatWidget::sendPromptWithSelection(const QString &prompt)
{
    m_chkSelection->setChecked(true);
    refreshSelectionStatus();
    m_input->setPlainText(prompt);
    if (!m_streaming) {
        onSendOrStop();
    }
}

void ChatWidget::focusInputWithSelection()
{
    m_chkSelection->setChecked(true);
    refreshSelectionStatus();
    m_input->setFocus();
}

void ChatWidget::onExplainSelection()
{
    sendPromptWithSelection(QStringLiteral("Explica qué hace este código paso a paso y señala posibles problemas."));
}

void ChatWidget::onRefactorSelection()
{
    sendPromptWithSelection(QStringLiteral("Revisa este código, corrige cualquier bug y propón una versión más limpia."));
}

void ChatWidget::onOpenSettings()
{
    if (m_mainWindow && m_plugin) {
        m_mainWindow->showPluginConfigPage(m_plugin, 0);
    }
}

void ChatWidget::onClearChat()
{
    if (m_streaming) {
        m_client->cancelChatStream();
        setStreamingUi(false);
    }
    m_renderTimer.stop();
    m_copyFeedbackTimer.stop();
    m_copiedBlockIndex = -1;
    m_history.clear();
    m_codeBlocks.clear();
    renderConversation(true);
}

void ChatWidget::setStreamingUi(bool streaming)
{
    m_streaming = streaming;
    if (streaming) {
        const auto ep = KateCopilotUI::EditorPalette::fromEditor(palette());
        const QColor stopBg = ep.errorFg;
        const QColor stopHover = ep.isDark ? stopBg.lighter(112) : stopBg.darker(110);
        m_sendBtn->setText(QStringLiteral("Detener"));
        m_sendBtn->setIcon(QIcon::fromTheme(QStringLiteral("process-stop")));
        m_sendBtn->setStyleSheet(QStringLiteral(
                                     "QPushButton { background-color: %1; color: #ffffff; border: none; border-radius: 6px; padding: 5px 14px; font-weight: 600; }"
                                     "QPushButton:hover { background-color: %2; }")
                                     .arg(stopBg.name(), stopHover.name()));
    } else {
        m_sendBtn->setText(QStringLiteral("Enviar"));
        m_sendBtn->setIcon(QIcon::fromTheme(QStringLiteral("document-send")));
        applyThemePolish();
    }
}

QJsonObject ChatWidget::buildEditorContext(QString *contextBadgeOut, SelectionSnapshot *usedSelectionOut) const
{
    QJsonObject ctx;
    QStringList badgeParts;
    if (!m_mainWindow) {
        return ctx;
    }

    KTextEditor::View *activeView = m_mainWindow->activeView();
    KTextEditor::Document *activeDoc = activeView ? activeView->document() : nullptr;

    if (activeDoc && !activeDoc->url().toLocalFile().isEmpty()) {
        QDir dir = QFileInfo(activeDoc->url().toLocalFile()).absoluteDir();
        QString ws = dir.absolutePath();
        for (int depth = 0; depth < 8; ++depth) {
            if (dir.exists(QStringLiteral(".git")) || dir.exists(QStringLiteral("CMakeLists.txt"))
                || dir.exists(QStringLiteral("package.json")) || dir.exists(QStringLiteral("pyproject.toml"))) {
                ws = dir.absolutePath();
                break;
            }
            if (!dir.cdUp()) {
                break;
            }
        }
        ctx.insert(QStringLiteral("workspace_dir"), ws);
    }

    if (m_chkSelection->isChecked()) {
        const SelectionSnapshot sel = effectiveSelection();
        if (sel.isValid()) {
            QJsonObject selObj;
            selObj.insert(QStringLiteral("text"), sel.text);
            selObj.insert(QStringLiteral("language"), sel.language);
            selObj.insert(QStringLiteral("filename"), sel.filename);
            selObj.insert(QStringLiteral("path"), sel.path);
            selObj.insert(QStringLiteral("start_line"), sel.startLine);
            selObj.insert(QStringLiteral("end_line"), sel.endLine);
            if (sel.range.isValid()) {
                selObj.insert(QStringLiteral("start_col"), sel.range.start().column() + 1);
                selObj.insert(QStringLiteral("end_col"), sel.range.end().column() + 1);
            }
            ctx.insert(QStringLiteral("selection"), selObj);
            badgeParts.append(QStringLiteral("✂ Selección: %1").arg(formatSelectionSummary(sel)));
            if (usedSelectionOut) {
                *usedSelectionOut = sel;
            }
        }
    }

    if (m_chkActiveFile->isChecked() && activeView && activeDoc) {
        QJsonObject fileObj;
        fileObj.insert(QStringLiteral("filename"), activeDoc->documentName());
        fileObj.insert(QStringLiteral("path"), activeDoc->url().toLocalFile());
        fileObj.insert(QStringLiteral("language"), activeDoc->highlightingMode());
        fileObj.insert(QStringLiteral("cursor_line"), activeView->cursorPosition().line() + 1);
        fileObj.insert(QStringLiteral("content"), activeDoc->text());
        ctx.insert(QStringLiteral("active_file"), fileObj);
        badgeParts.append(QStringLiteral("📄 %1").arg(activeDoc->documentName()));
    }

    if (m_chkOpenFiles->isChecked()) {
        QJsonArray openFiles;
        QSet<KTextEditor::Document *> seen;
        if (activeDoc) {
            seen.insert(activeDoc);
        }
        const auto views = m_mainWindow->views();
        for (KTextEditor::View *v : views) {
            KTextEditor::Document *d = v ? v->document() : nullptr;
            if (!d || seen.contains(d)) {
                continue;
            }
            seen.insert(d);
            QJsonObject f;
            f.insert(QStringLiteral("filename"), d->documentName());
            f.insert(QStringLiteral("path"), d->url().toLocalFile());
            f.insert(QStringLiteral("language"), d->highlightingMode());
            f.insert(QStringLiteral("content"), d->text().left(6000));
            openFiles.append(f);
            if (openFiles.size() >= 5) {
                break;
            }
        }
        if (!openFiles.isEmpty()) {
            ctx.insert(QStringLiteral("open_files"), openFiles);
            badgeParts.append(QStringLiteral("+%1 abiertos").arg(openFiles.size()));
        }
    }

    if (m_chkAgentWrite && m_chkAgentWrite->isChecked()) {
        ctx.insert(QStringLiteral("agent_write"), true);
        badgeParts.append(QStringLiteral("🤖 Agente (edición directa)"));
    }

    if (contextBadgeOut) {
        *contextBadgeOut = badgeParts.join(QStringLiteral("  ·  "));
    }
    return ctx;
}

void ChatWidget::onSendOrStop()
{
    if (m_streaming) {
        m_client->cancelChatStream();
        setStreamingUi(false);
        return;
    }

    const QString userText = m_input->toPlainText().trimmed();
    if (userText.isEmpty()) {
        return;
    }

    QString contextBadge;
    SelectionSnapshot usedSel;
    const QJsonObject ctx = buildEditorContext(&contextBadge, &usedSel);
    if (usedSel.isValid()) {
        m_lastSentSelection = usedSel;
    }

    m_input->clear();
    m_history.append({QStringLiteral("user"), userText, contextBadge, QString()});

    QJsonArray messages;
    for (const ChatTurn &turn : m_history) {
        if (turn.role == QStringLiteral("user") || turn.role == QStringLiteral("assistant")) {
            QJsonObject m;
            m.insert(QStringLiteral("role"), turn.role);
            m.insert(QStringLiteral("content"), turn.content);
            messages.append(m);
        }
    }

    const QString modelTag = m_modelCombo ? m_modelCombo->currentText().trimmed() : QString();
    m_history.append({QStringLiteral("assistant"), QString(), QString(), modelTag});
    setStreamingUi(true);
    renderConversation(true);

    m_client->startChatStream(messages, ctx);
}

void ChatWidget::scheduleStreamingRender()
{
    if (!m_renderTimer.isActive()) {
        m_renderTimer.start();
    }
}

void ChatWidget::onChatDelta(const QString &delta)
{
    if (!m_streaming) {
        return;
    }
    if (m_history.isEmpty() || m_history.last().role != QStringLiteral("assistant")) {
        const QString modelTag = m_modelCombo ? m_modelCombo->currentText().trimmed() : QString();
        m_history.append({QStringLiteral("assistant"), delta, QString(), modelTag});
    } else {
        m_history.last().content.append(delta);
    }
    scheduleStreamingRender();
}

void ChatWidget::onChatFinished()
{
    if (!m_streaming) {
        return;
    }
    m_renderTimer.stop();
    setStreamingUi(false);
    renderConversation(false);
    // If Agent mode edited files on disk, reload active unmodified document so Kate reflects changes immediately
    if (m_chkAgentWrite && m_chkAgentWrite->isChecked() && m_mainWindow) {
        if (KTextEditor::View *v = m_mainWindow->activeView()) {
            if (KTextEditor::Document *doc = v->document()) {
                if (!doc->isModified() && !doc->url().toLocalFile().isEmpty()) {
                    doc->documentReload();
                }
            }
        }
    }
}

void ChatWidget::onChatError(const QString &error)
{
    if (!m_streaming) {
        return;
    }
    m_renderTimer.stop();
    setStreamingUi(false);
    if (!m_history.isEmpty() && m_history.last().role == QStringLiteral("assistant") && m_history.last().content.isEmpty()) {
        m_history.removeLast();
    }
    m_history.append({QStringLiteral("error"), error, QString(), QString()});
    renderConversation(true);
}

void ChatWidget::renderConversation(bool forceScrollBottom)
{
    auto *bar = m_transcript->verticalScrollBar();
    const int prevScroll = bar ? bar->value() : 0;
    const bool wasAtBottom = !bar || (bar->maximum() - bar->value() <= 40);

    m_codeBlocks.clear();
    const auto ep = KateCopilotUI::EditorPalette::fromEditor(palette());
    const QString fallbackLang = activeEditorLanguage();

    QString html = QStringLiteral(
                       "<html><body style=\"margin:2px; font-size:13px; color:%1; background-color:%2;\">")
                       .arg(ep.editorFg.name(), ep.editorBg.name());

    const QString userBg = ep.userBg.name();
    const QString userBorder = ep.userBorder.name();
    const QString asstBg = ep.cardBg.name();
    const QString asstBorder = ep.border.name();
    const QString badgeCol = ep.accentText.name();
    const QString accentCol = ep.accent.name();
    const QString mutedCol = ep.mutedFg.name();
    const QString errBg = ep.errorBg.name();
    const QString errBorder = ep.errorBorder.name();
    const QString errFg = ep.errorFg.name();
    const QString kbdStyle = QStringLiteral(
                                 "background-color:%1; color:%2; font-family:'%3',monospace; font-size:11px; font-weight:600;")
                                 .arg(ep.inlineCodeBg.name(), ep.inlineCodeFg.name(), ep.monoFont.family());

    if (m_history.isEmpty()) {
        html.append(QStringLiteral(
                        "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
                        "style=\"margin-top:6px; border:1px solid %1; background-color:%2;\">"
                        "<tr><td style=\"padding:12px 14px;\">"
                        "<p style=\"margin:0 0 6px 0; font-size:14px; font-weight:700; color:%3;\">✦ Kate Copilot listo</p>"
                        "<p style=\"margin:0 0 8px 0; font-size:12px; color:%4; line-height:1.5;\">"
                        "Tema sincronizado con el editor: <b style=\"color:%5;\">%6</b></p>"
                        "<p style=\"margin:0 0 6px 0; font-size:12px; color:%4; line-height:1.55;\">"
                        "• Selecciona código para enfocar el chat o pulsa <code style=\"%7\">&nbsp;Ctrl+Alt+I&nbsp;</code> para <b>Edición inline</b> con vista diff.<br/>"
                        "• <b>Ghost text:</b> "
                        "<code style=\"%7\">&nbsp;Tab&nbsp;</code> aceptar · "
                        "<code style=\"%7\">&nbsp;Ctrl+→&nbsp;</code> palabra · "
                        "<code style=\"%7\">&nbsp;Alt+]&nbsp;</code> siguiente · "
                        "<code style=\"%7\">&nbsp;Esc&nbsp;</code> descartar · "
                        "<code style=\"%7\">&nbsp;Alt+\\&nbsp;</code> forzar"
                        "</p></td></tr></table>")
                        .arg(asstBorder, asstBg, badgeCol, mutedCol, ep.editorFg.name(), ep.themeName.toHtmlEscaped(), kbdStyle));
    } else {
        for (const ChatTurn &turn : m_history) {
            if (turn.role == QStringLiteral("user")) {
                QString badgeHtml;
                if (!turn.contextBadge.isEmpty()) {
                    badgeHtml = QStringLiteral(
                                    "<div style=\"margin-bottom:4px; font-size:11px; color:%1;\">%2</div>")
                                    .arg(badgeCol, turn.contextBadge.toHtmlEscaped());
                }
                const QString body = turn.content.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
                html.append(QStringLiteral(
                                "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
                                "style=\"margin-top:6px; margin-bottom:6px; border:1px solid %1; background-color:%2;\">"
                                "<tr>"
                                "<td width=\"3\" style=\"background-color:%3;\"></td>"
                                "<td style=\"padding:8px 10px;\">"
                                "%4"
                                "<div style=\"margin-bottom:3px; font-size:11px; font-weight:700; color:%5;\">TÚ</div>"
                                "<div style=\"color:%6; line-height:1.45;\">%7</div>"
                                "</td></tr></table>")
                                .arg(userBorder, userBg, accentCol, badgeHtml, badgeCol, ep.editorFg.name(), body));
            } else if (turn.role == QStringLiteral("assistant")) {
                const QString body = turn.content.isEmpty()
                    ? QStringLiteral("<p style=\"margin:2px 0; color:%1; font-style:italic;\">Pensando…</p>").arg(mutedCol)
                    : KateCopilotUI::renderMarkdownToHtml(turn.content, ep, m_codeBlocks, m_copiedBlockIndex, fallbackLang);
                QString modelPill;
                if (!turn.modelLabel.isEmpty()) {
                    modelPill = QStringLiteral("&nbsp;&nbsp;<span style=\"font-weight:400; color:%1;\">%2</span>")
                                    .arg(mutedCol, turn.modelLabel.toHtmlEscaped());
                }
                html.append(QStringLiteral(
                                "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
                                "style=\"margin-top:6px; margin-bottom:8px; border:1px solid %1; background-color:%2;\">"
                                "<tr><td style=\"padding:9px 11px;\">"
                                "<div style=\"margin-bottom:5px; font-size:11px; font-weight:700; color:%3;\">✦ COPILOT%4</div>"
                                "<div style=\"color:%5;\">%6</div>"
                                "</td></tr></table>")
                                .arg(asstBorder, asstBg, badgeCol, modelPill, ep.editorFg.name(), body));
            } else {
                html.append(QStringLiteral(
                                "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
                                "style=\"margin-top:6px; margin-bottom:6px; border:1px solid %1; background-color:%2;\">"
                                "<tr>"
                                "<td width=\"3\" style=\"background-color:%3;\"></td>"
                                "<td style=\"padding:8px 10px; color:%4;\">"
                                "<b style=\"color:%3;\">Error:</b> %5"
                                "</td></tr></table>")
                                .arg(errBorder, errBg, errFg, ep.editorFg.name(), turn.content.toHtmlEscaped()));
            }
        }
    }

    html.append(QStringLiteral("</body></html>"));
    m_transcript->setHtml(html);
    if (bar) {
        if (forceScrollBottom || wasAtBottom) {
            bar->setValue(bar->maximum());
        } else {
            bar->setValue(qMin(prevScroll, bar->maximum()));
        }
    }
}

void ChatWidget::onAnchorClicked(const QUrl &url)
{
    if (url.scheme() == QStringLiteral("http") || url.scheme() == QStringLiteral("https")) {
        QDesktopServices::openUrl(url);
        return;
    }
    if (url.scheme() != QStringLiteral("copilot")) {
        return;
    }
    const QString action = url.host();
    bool ok = false;
    const int idx = url.path().mid(1).toInt(&ok);
    if (!ok || idx < 0 || idx >= m_codeBlocks.size()) {
        return;
    }
    if (action == QStringLiteral("apply")) {
        applyCodeBlockWithDiffApproval(idx);
    } else if (action == QStringLiteral("insert")) {
        insertCodeBlock(idx, false);
    } else if (action == QStringLiteral("replace")) {
        insertCodeBlock(idx, true);
    } else if (action == QStringLiteral("copy")) {
        copyCodeBlock(idx);
    }
}

void ChatWidget::applyCodeBlockWithDiffApproval(int index)
{
    if (!m_mainWindow || index < 0 || index >= m_codeBlocks.size()) {
        return;
    }
    KTextEditor::View *view = m_mainWindow->activeView();
    if (!view || !view->document()) {
        return;
    }
    KTextEditor::Document *doc = view->document();
    const QString &proposed = m_codeBlocks.at(index);

    // Determine target: active selection, snapshotted selection, or full active file
    bool applyToSelection = false;
    KTextEditor::Range targetRange = doc->documentRange();
    QString originalText = doc->text();
    QString targetTitle = QStringLiteral("Archivo completo: %1").arg(doc->documentName());

    if (view->selection() && !view->selectionText().isEmpty()) {
        applyToSelection = true;
        targetRange = view->selectionRange();
        originalText = view->selectionText();
        const auto lines = effectiveOneBasedLines(targetRange);
        targetTitle = QStringLiteral("Selección en %1 (L%2–L%3)").arg(doc->documentName()).arg(lines.first).arg(lines.second);
    } else {
        const SelectionSnapshot &snap = m_selectionPinned && m_pinnedSelection.isValid() ? m_pinnedSelection : m_lastSentSelection;
        if (snap.isValid() && snap.doc == doc && snap.range.isValid() && doc->text(snap.range) == snap.text) {
            applyToSelection = true;
            targetRange = snap.range;
            originalText = snap.text;
            targetTitle = QStringLiteral("Selección en %1 (L%2–L%3)").arg(doc->documentName()).arg(snap.startLine).arg(snap.endLine);
        }
    }

    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Aprobar cambios — Kate Copilot"));
    dlg.resize(780, 520);

    const auto ep = KateCopilotUI::EditorPalette::fromEditor(palette());
    dlg.setStyleSheet(QStringLiteral("QDialog { background-color: %1; color: %2; }")
                          .arg(ep.panelBg.name(), ep.editorFg.name()));

    auto *vbox = new QVBoxLayout(&dlg);
    int added = 0;
    int removed = 0;
    const QString diffHtml = InlineEditWidget::renderUnifiedDiffHtml(originalText, proposed, true, ep.isDark, added, removed);

    auto *hdr = new QLabel(
        QStringLiteral("<b>%1</b> &nbsp; (<span style=\"color:%2;\">+%3</span> / <span style=\"color:%4;\">-%5</span> líneas)")
            .arg(targetTitle.toHtmlEscaped(), ep.successFg.name())
            .arg(added)
            .arg(ep.errorFg.name())
            .arg(removed),
        &dlg);
    vbox->addWidget(hdr);

    auto *browser = new QTextBrowser(&dlg);
    browser->setReadOnly(true);
    browser->setLineWrapMode(QTextEdit::NoWrap);
    browser->setStyleSheet(QStringLiteral(
                               "QTextBrowser { background-color: %1; color: %2; border: 1px solid %3; border-radius: 6px; }")
                               .arg(ep.editorBg.name(), ep.editorFg.name(), ep.border.name()));
    browser->setHtml(diffHtml);
    vbox->addWidget(browser, 1);

    auto *buttons = new QDialogButtonBox(&dlg);
    auto *approveBtn = buttons->addButton(QStringLiteral("✓ Aprobar y aplicar"), QDialogButtonBox::AcceptRole);
    approveBtn->setStyleSheet(QStringLiteral(
                                  "QPushButton { background-color: %1; color: %2; border: none; border-radius: 6px; padding: 6px 14px; font-weight: 600; }"
                                  "QPushButton:hover { background-color: %3; }")
                                  .arg(ep.accent.name(), ep.buttonFg.name(), ep.accentHover.name()));
    buttons->addButton(QStringLiteral("Cancelar"), QDialogButtonBox::RejectRole);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    vbox->addWidget(buttons);

    if (dlg.exec() == QDialog::Accepted) {
        KTextEditor::Document::EditingTransaction tx(doc);
        if (applyToSelection) {
            doc->replaceText(targetRange, proposed);
        } else {
            doc->setText(proposed);
        }
        view->setFocus();
    }
}

void ChatWidget::insertCodeBlock(int index, bool replaceSelection)
{
    if (!m_mainWindow || index < 0 || index >= m_codeBlocks.size()) {
        return;
    }
    KTextEditor::View *view = m_mainWindow->activeView();
    if (!view || !view->document()) {
        return;
    }
    KTextEditor::Document *doc = view->document();
    const QString &code = m_codeBlocks.at(index);

    if (replaceSelection) {
        if (view->selection()) {
            KTextEditor::Document::EditingTransaction tx(doc);
            doc->replaceText(view->selectionRange(), code);
            view->setFocus();
            return;
        }
        // Fallback: if user deselected after sending, replace the exact snapshotted range if unchanged
        const SelectionSnapshot &snap = m_selectionPinned && m_pinnedSelection.isValid() ? m_pinnedSelection : m_lastSentSelection;
        if (snap.isValid() && snap.doc == doc && snap.range.isValid() && doc->text(snap.range) == snap.text) {
            KTextEditor::Document::EditingTransaction tx(doc);
            doc->replaceText(snap.range, code);
            view->setFocus();
            return;
        }
        m_history.append({QStringLiteral("error"),
                          QStringLiteral("No hay texto seleccionado en el editor para reemplazar. Selecciona el bloque destino o usa [Insertar]."),
                          QString(),
                          QString()});
        renderConversation(true);
        return;
    }

    {
        KTextEditor::Document::EditingTransaction tx(doc);
        doc->insertText(view->cursorPosition(), code);
    }
    view->setFocus();
}

void ChatWidget::copyCodeBlock(int index)
{
    if (index < 0 || index >= m_codeBlocks.size()) {
        return;
    }
    if (auto *cb = QApplication::clipboard()) {
        cb->setText(m_codeBlocks.at(index));
    }
    m_copiedBlockIndex = index;
    m_copyFeedbackTimer.start();
    renderConversation(false);
}
