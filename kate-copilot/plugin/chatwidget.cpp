#include "chatwidget.h"

#include "copilotclient.h"
#include "copilotplugin.h"
#include "inlineeditwidget.h"

#include <KTextEditor/Document>
#include <KTextEditor/MainWindow>
#include <KTextEditor/View>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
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
    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(6, 6, 6, 6);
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
    quickRow->setSpacing(4);
    auto *explainBtn = new QPushButton(QStringLiteral("Explicar"), this);
    explainBtn->setToolTip(QStringLiteral("Explicar la selección o archivo actual"));
    connect(explainBtn, &QPushButton::clicked, this, &ChatWidget::onExplainSelection);

    auto *fixBtn = new QPushButton(QStringLiteral("Mejorar / Corregir"), this);
    fixBtn->setToolTip(QStringLiteral("Detectar errores o mejorar la selección actual"));
    connect(fixBtn, &QPushButton::clicked, this, &ChatWidget::onRefactorSelection);

    auto *inlineBtn = new QPushButton(QIcon(QStringLiteral(":/icons/kate-copilot-inline.svg")), QStringLiteral("Edición inline"), this);
    inlineBtn->setToolTip(QStringLiteral("Editar la selección o generar código en el editor (Ctrl+Alt+I)"));
    connect(inlineBtn, &QPushButton::clicked, this, &ChatWidget::inlineEditRequested);

    quickRow->addWidget(explainBtn);
    quickRow->addWidget(fixBtn);
    quickRow->addWidget(inlineBtn);
    quickRow->addStretch();
    rootLayout->addLayout(quickRow);

    // Chat transcript
    m_transcript = new QTextBrowser(this);
    m_transcript->setOpenLinks(false);
    m_transcript->setOpenExternalLinks(false);
    m_transcript->setReadOnly(true);
    connect(m_transcript, &QTextBrowser::anchorClicked, this, &ChatWidget::onAnchorClicked);
    rootLayout->addWidget(m_transcript, 1);

    // Input area
    m_input = new ChatInputEdit(this);
    connect(m_input, &ChatInputEdit::submitRequested, this, &ChatWidget::onSendOrStop);
    rootLayout->addWidget(m_input);

    auto *bottomRow = new QHBoxLayout();
    bottomRow->addStretch();
    m_sendBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("document-send")), QStringLiteral("Enviar"), this);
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
    renderConversation();
}

bool ChatWidget::isDarkTheme() const
{
    return palette().color(QPalette::Window).lightness() < 128;
}

void ChatWidget::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::ApplicationPaletteChange) {
        const QColor curBg = palette().color(QPalette::Window);
        if (curBg != m_lastWindowBg) {
            m_lastWindowBg = curBg;
            applyThemePolish();
            refreshSelectionStatus();
            renderConversation();
        }
    }
}

void ChatWidget::applyThemePolish()
{
    const bool dark = isDarkTheme();
    const QString inputBg = dark ? QStringLiteral("#0b0f17") : QStringLiteral("#ffffff");
    const QString borderCol = dark ? QStringLiteral("#243146") : QStringLiteral("#cbd5e1");
    const QString focusCol = dark ? QStringLiteral("#38bdf8") : QStringLiteral("#0284c7");
    const QString textCol = dark ? QStringLiteral("#e6edf7") : QStringLiteral("#1e293b");
    const QString transcriptBg = dark ? QStringLiteral("#0c1017") : QStringLiteral("#fafbfe");

    if (m_input) {
        m_input->setStyleSheet(QStringLiteral(
                                   "QPlainTextEdit { background: %1; color: %2; border: 1px solid %3; border-radius: 7px; padding: 5px 7px; }"
                                   "QPlainTextEdit:focus { border: 1.5px solid %4; }")
                                   .arg(inputBg, textCol, borderCol, focusCol));
    }
    if (m_transcript) {
        m_transcript->setStyleSheet(QStringLiteral(
                                        "QTextBrowser { background: %1; border: 1px solid %2; border-radius: 7px; padding: 4px; }")
                                        .arg(transcriptBg, borderCol));
    }
    if (m_sendBtn && !m_streaming) {
        m_sendBtn->setStyleSheet(QStringLiteral(
                                     "QPushButton { background: %1; color: #ffffff; border: none; border-radius: 6px; padding: 5px 12px; font-weight: 600; }"
                                     "QPushButton:hover { background: %2; }")
                                     .arg(dark ? QStringLiteral("#0284c7") : QStringLiteral("#0284c7"),
                                          dark ? QStringLiteral("#0ea5e9") : QStringLiteral("#0369a1")));
    }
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
    const bool dark = isDarkTheme();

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
                dark ? QStringLiteral(
                           "QFrame { background: rgba(56,189,248,0.13); border: 1px solid rgba(56,189,248,0.50); border-radius: 6px; }"
                           "QLabel { background: transparent; border: none; font-size: 11px; font-weight: 600; color: #bae6fd; }")
                     : QStringLiteral(
                           "QFrame { background: #e0f2fe; border: 1px solid #7dd3fc; border-radius: 6px; }"
                           "QLabel { background: transparent; border: none; font-size: 11px; font-weight: 600; color: #0369a1; }"));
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
            m_selectionBanner->setStyleSheet(QStringLiteral(
                "QFrame { background: rgba(128,128,128,0.09); border: 1px dashed rgba(128,128,128,0.40); border-radius: 6px; }"
                "QLabel { background: transparent; border: none; font-size: 11px; color: gray; }"));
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
            m_selectionBanner->setStyleSheet(QStringLiteral(
                "QFrame { background: rgba(128,128,128,0.06); border: 1px solid rgba(128,128,128,0.22); border-radius: 6px; }"
                "QLabel { background: transparent; border: none; font-size: 11px; color: gray; }"));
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
    m_history.clear();
    m_codeBlocks.clear();
    renderConversation();
}

void ChatWidget::setStreamingUi(bool streaming)
{
    m_streaming = streaming;
    if (streaming) {
        m_sendBtn->setText(QStringLiteral("Detener"));
        m_sendBtn->setIcon(QIcon::fromTheme(QStringLiteral("process-stop")));
        m_sendBtn->setStyleSheet(QStringLiteral(
            "QPushButton { background: #e11d48; color: #ffffff; border: none; border-radius: 6px; padding: 5px 12px; font-weight: 600; }"
            "QPushButton:hover { background: #f43f5e; }"));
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
    m_history.append({QStringLiteral("user"), userText, contextBadge});

    QJsonArray messages;
    for (const ChatTurn &turn : m_history) {
        if (turn.role == QStringLiteral("user") || turn.role == QStringLiteral("assistant")) {
            QJsonObject m;
            m.insert(QStringLiteral("role"), turn.role);
            m.insert(QStringLiteral("content"), turn.content);
            messages.append(m);
        }
    }

    m_history.append({QStringLiteral("assistant"), QString(), QString()});
    setStreamingUi(true);
    renderConversation();

    m_client->startChatStream(messages, ctx);
}

void ChatWidget::onChatDelta(const QString &delta)
{
    if (!m_streaming) {
        return;
    }
    if (m_history.isEmpty() || m_history.last().role != QStringLiteral("assistant")) {
        m_history.append({QStringLiteral("assistant"), delta, QString()});
    } else {
        m_history.last().content.append(delta);
    }
    renderConversation();
}

void ChatWidget::onChatFinished()
{
    if (!m_streaming) {
        return;
    }
    setStreamingUi(false);
    renderConversation();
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
    setStreamingUi(false);
    if (!m_history.isEmpty() && m_history.last().role == QStringLiteral("assistant") && m_history.last().content.isEmpty()) {
        m_history.removeLast();
    }
    m_history.append({QStringLiteral("error"), error, QString()});
    renderConversation();
}

QString ChatWidget::renderMarkdownToHtml(const QString &markdown, QStringList &extractedCodeBlocks) const
{
    static const QRegularExpression fenceRe(QStringLiteral("```([a-zA-Z0-9_+.-]*)\\n([\\s\\S]*?)```"));
    static const QRegularExpression inlineCodeRe(QStringLiteral("`([^`\\n]+)`"));
    static const QRegularExpression boldRe(QStringLiteral("\\*\\*([^\\*\\n]+)\\*\\*"));

    QString out;
    int lastPos = 0;
    auto it = fenceRe.globalMatch(markdown);
    auto formatPlain = [&](const QString &chunk) {
        QString esc = chunk.toHtmlEscaped();
        esc.replace(boldRe, QStringLiteral("<b>\\1</b>"));
        esc.replace(inlineCodeRe, QStringLiteral("<code style=\"background:rgba(128,128,128,0.2); padding:1px 3px;\">\\1</code>"));
        esc.replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
        return esc;
    };

    const bool dark = isDarkTheme();
    const QString codeBorder = dark ? QStringLiteral("#243146") : QStringLiteral("#cbd5e1");
    const QString codeHdrBg = dark ? QStringLiteral("#141c29") : QStringLiteral("#e8eef6");
    const QString codeBodyBg = dark ? QStringLiteral("#0a0e14") : QStringLiteral("#f1f5f9");
    const QString linkCol = dark ? QStringLiteral("#38bdf8") : QStringLiteral("#0284c7");

    while (it.hasNext()) {
        const auto m = it.next();
        out.append(formatPlain(markdown.mid(lastPos, m.capturedStart() - lastPos)));
        const QString lang = m.captured(1).trimmed();
        const QString code = m.captured(2);
        const int idx = extractedCodeBlocks.size();
        extractedCodeBlocks.append(code.endsWith(QLatin1Char('\n')) ? code.left(code.size() - 1) : code);

        out.append(QStringLiteral(
                       "<div style=\"margin:7px 0; border:1px solid %4; border-radius:6px; overflow:hidden;\">"
                       "<div style=\"background:%5; padding:4px 8px; font-size:11px;\">"
                       "<b>%1</b> &nbsp; "
                       "<a style=\"color:%7; text-decoration:none; font-weight:600;\" href=\"copilot://apply/%2\">[✓ Revisar y aplicar]</a> &nbsp; "
                       "<a style=\"color:%7; text-decoration:none;\" href=\"copilot://replace/%2\">[Reemplazar selección]</a> &nbsp; "
                       "<a style=\"color:%7; text-decoration:none;\" href=\"copilot://insert/%2\">[Insertar]</a> &nbsp; "
                       "<a style=\"color:%7; text-decoration:none;\" href=\"copilot://copy/%2\">[Copiar]</a>"
                       "</div>"
                       "<pre style=\"margin:0; padding:7px 8px; background:%6; white-space:pre-wrap; font-family:monospace;\">%3</pre>"
                       "</div>")
                       .arg(lang.isEmpty() ? QStringLiteral("código") : lang.toHtmlEscaped())
                       .arg(idx)
                       .arg(code.toHtmlEscaped(), codeBorder, codeHdrBg, codeBodyBg, linkCol));

        lastPos = m.capturedEnd();
    }
    out.append(formatPlain(markdown.mid(lastPos)));
    return out;
}

void ChatWidget::renderConversation()
{
    m_codeBlocks.clear();
    QString html = QStringLiteral("<html><body style=\"font-size:13px;\">");

    const bool dark = isDarkTheme();
    const QString userBg = dark ? QStringLiteral("rgba(56,189,248,0.12)") : QStringLiteral("#e0f2fe");
    const QString userBorder = dark ? QStringLiteral("rgba(56,189,248,0.30)") : QStringLiteral("#bae6fd");
    const QString asstBg = dark ? QStringLiteral("rgba(255,255,255,0.035)") : QStringLiteral("#ffffff");
    const QString asstBorder = dark ? QStringLiteral("rgba(148,163,184,0.18)") : QStringLiteral("#e2e8f0");
    const QString badgeCol = dark ? QStringLiteral("#7dd3fc") : QStringLiteral("#0369a1");
    const QString mutedCol = dark ? QStringLiteral("#8ea0b8") : QStringLiteral("#64748b");
    const QString errBg = dark ? QStringLiteral("rgba(251,113,133,0.16)") : QStringLiteral("#ffe4e6");
    const QString errBorder = dark ? QStringLiteral("rgba(251,113,133,0.40)") : QStringLiteral("#fecdd3");

    if (m_history.isEmpty()) {
        html.append(QStringLiteral(
                        "<p style=\"color:%1; line-height:1.45;\"><b>✦ Kate Copilot listo.</b><br/>"
                        "• Selecciona código en el editor y verás el chip de selección activo arriba (puedes fijarlo o usar <b>Ctrl+Alt+I</b> para <b>Edición inline</b> con vista previa diff).<br/>"
                        "• En el editor, el <i>ghost text</i> aparece automáticamente: "
                        "<b>Tab</b> acepta todo, <b>Ctrl+→</b> acepta palabra, <b>Alt+]</b>/<b>Alt+[</b> cambia alternativa, "
                        "<b>Esc</b> descarta, <b>Alt+\\</b> fuerza sugerencia.</p>")
                        .arg(mutedCol));
    } else {
        for (const ChatTurn &turn : m_history) {
            if (turn.role == QStringLiteral("user")) {
                QString badgeHtml;
                if (!turn.contextBadge.isEmpty()) {
                    badgeHtml = QStringLiteral(
                                    "<span style=\"font-size:11px; color:%1;\">%2</span><br/>")
                                    .arg(badgeCol, turn.contextBadge.toHtmlEscaped());
                }
                html.append(QStringLiteral(
                                "<div style=\"margin:7px 0; padding:7px 9px; background:%1; border:1px solid %2; border-radius:8px;\">"
                                "%3<b>Tú:</b><br/>%4</div>")
                                .arg(userBg,
                                     userBorder,
                                     badgeHtml,
                                     turn.content.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br/>"))));
            } else if (turn.role == QStringLiteral("assistant")) {
                const QString body = turn.content.isEmpty()
                    ? QStringLiteral("<i style=\"color:%1;\">Pensando...</i>").arg(mutedCol)
                    : renderMarkdownToHtml(turn.content, m_codeBlocks);
                html.append(QStringLiteral(
                                "<div style=\"margin:7px 0; padding:7px 9px; background:%1; border:1px solid %2; border-radius:8px;\">"
                                "<b>✦ Copilot:</b><br/>%3</div>")
                                .arg(asstBg, asstBorder, body));
            } else {
                html.append(QStringLiteral(
                                "<div style=\"margin:7px 0; padding:7px 9px; background:%1; border:1px solid %2; border-radius:8px;\">"
                                "<b>Error:</b> %3</div>")
                                .arg(errBg, errBorder, turn.content.toHtmlEscaped()));
            }
        }
    }

    html.append(QStringLiteral("</body></html>"));
    m_transcript->setHtml(html);
    if (auto *bar = m_transcript->verticalScrollBar()) {
        bar->setValue(bar->maximum());
    }
}

void ChatWidget::onAnchorClicked(const QUrl &url)
{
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

    auto *vbox = new QVBoxLayout(&dlg);
    const bool dark = isDarkTheme();
    int added = 0;
    int removed = 0;
    const QString diffHtml = InlineEditWidget::renderUnifiedDiffHtml(originalText, proposed, true, dark, added, removed);

    const QString addCol = dark ? QStringLiteral("#4ade80") : QStringLiteral("#15803d");
    const QString remCol = dark ? QStringLiteral("#fb7185") : QStringLiteral("#be123c");
    auto *hdr = new QLabel(
        QStringLiteral("<b>%1</b> &nbsp; (<span style=\"color:%2;\">+%3</span> / <span style=\"color:%4;\">-%5</span> líneas)")
            .arg(targetTitle.toHtmlEscaped(), addCol)
            .arg(added)
            .arg(remCol)
            .arg(removed),
        &dlg);
    vbox->addWidget(hdr);

    auto *browser = new QTextBrowser(&dlg);
    browser->setReadOnly(true);
    browser->setLineWrapMode(QTextEdit::NoWrap);
    browser->setHtml(diffHtml);
    vbox->addWidget(browser, 1);

    auto *buttons = new QDialogButtonBox(&dlg);
    auto *approveBtn = buttons->addButton(QStringLiteral("✓ Aprobar y aplicar"), QDialogButtonBox::AcceptRole);
    approveBtn->setStyleSheet(QStringLiteral(
        "QPushButton { background: #0284c7; color: #ffffff; border: none; border-radius: 6px; padding: 6px 14px; font-weight: 600; }"
        "QPushButton:hover { background: #0ea5e9; }"));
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
                          QString()});
        renderConversation();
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
}
