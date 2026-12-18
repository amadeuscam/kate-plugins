#include "configpage.h"

#include "copilotclient.h"
#include "copilotplugin.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

namespace
{
void populateProviderCombo(QComboBox *cmb)
{
    cmb->addItem(QStringLiteral("GitHub Copilot (Oficial — LSP + CLI)"), QStringLiteral("github-copilot"));
    cmb->addItem(QStringLiteral("Ollama / llama.cpp (Local)"), QStringLiteral("ollama"));
    cmb->addItem(QStringLiteral("OpenAI / Compatible (Cloud o Local /v1)"), QStringLiteral("openai"));
    cmb->addItem(QStringLiteral("Google Gemini"), QStringLiteral("gemini"));
    cmb->addItem(QStringLiteral("Anthropic Claude"), QStringLiteral("anthropic"));
}

void selectComboData(QComboBox *cmb, const QString &value)
{
    const int idx = cmb->findData(value);
    if (idx >= 0) {
        cmb->setCurrentIndex(idx);
    }
}
}

CopilotConfigPage::CopilotConfigPage(KateCopilotPlugin *plugin, QWidget *parent)
    : KTextEditor::ConfigPage(parent)
    , m_plugin(plugin)
{
    auto *outerLayout = new QVBoxLayout(this);
    outerLayout->setContentsMargins(0, 0, 0, 0);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto *content = new QWidget(scroll);
    auto *mainLayout = new QVBoxLayout(content);
    mainLayout->setSpacing(10);

    // 1. Ghost Text Completion Group
    auto *compGroup = new QGroupBox(QStringLiteral("Autocompletado inline (Ghost Text)"), content);
    auto *compForm = new QFormLayout(compGroup);

    m_chkCompEnabled = new QCheckBox(QStringLiteral("Activar sugerencias automáticas al escribir"), compGroup);
    compForm->addRow(QString(), m_chkCompEnabled);

    m_cmbCompProvider = new QComboBox(compGroup);
    populateProviderCombo(m_cmbCompProvider);
    compForm->addRow(QStringLiteral("Proveedor:"), m_cmbCompProvider);

    auto *compModelRow = new QHBoxLayout();
    m_cmbCompModel = new QComboBox(compGroup);
    m_cmbCompModel->setEditable(true);
    auto *btnDetectComp = new QPushButton(QStringLiteral("Detectar modelos"), compGroup);
    connect(btnDetectComp, &QPushButton::clicked, this, [this]() {
        if (m_plugin && m_plugin->client()) {
            m_plugin->client()->fetchModels(m_cmbCompProvider->currentData().toString());
        }
    });
    compModelRow->addWidget(m_cmbCompModel, 1);
    compModelRow->addWidget(btnDetectComp);
    compForm->addRow(QStringLiteral("Modelo FIM / rápido:"), compModelRow);

    m_spinDebounce = new QSpinBox(compGroup);
    m_spinDebounce->setRange(100, 3000);
    m_spinDebounce->setSingleStep(50);
    m_spinDebounce->setSuffix(QStringLiteral(" ms"));
    compForm->addRow(QStringLiteral("Espera tras teclear:"), m_spinDebounce);

    m_spinCompMaxTokens = new QSpinBox(compGroup);
    m_spinCompMaxTokens->setRange(16, 1024);
    m_spinCompMaxTokens->setSingleStep(16);
    compForm->addRow(QStringLiteral("Máx. tokens:"), m_spinCompMaxTokens);

    mainLayout->addWidget(compGroup);

    // 2. Chat Group
    auto *chatGroup = new QGroupBox(QStringLiteral("Chat con contexto"), content);
    auto *chatForm = new QFormLayout(chatGroup);

    m_cmbChatProvider = new QComboBox(chatGroup);
    populateProviderCombo(m_cmbChatProvider);
    chatForm->addRow(QStringLiteral("Proveedor:"), m_cmbChatProvider);

    auto *chatModelRow = new QHBoxLayout();
    m_cmbChatModel = new QComboBox(chatGroup);
    m_cmbChatModel->setEditable(true);
    auto *btnDetectChat = new QPushButton(QStringLiteral("Detectar modelos"), chatGroup);
    connect(btnDetectChat, &QPushButton::clicked, this, [this]() {
        if (m_plugin && m_plugin->client()) {
            m_plugin->client()->fetchModels(m_cmbChatProvider->currentData().toString());
        }
    });
    chatModelRow->addWidget(m_cmbChatModel, 1);
    chatModelRow->addWidget(btnDetectChat);
    chatForm->addRow(QStringLiteral("Modelo de chat:"), chatModelRow);

    m_editSystemPrompt = new QPlainTextEdit(chatGroup);
    m_editSystemPrompt->setMaximumHeight(80);
    chatForm->addRow(QStringLiteral("System prompt:"), m_editSystemPrompt);

    mainLayout->addWidget(chatGroup);

    // 3. GitHub Copilot Official Account Group
    auto *ghGroup = new QGroupBox(QStringLiteral("Cuenta de GitHub Copilot (Oficial)"), content);
    auto *ghLayout = new QVBoxLayout(ghGroup);

    m_lblGhStatus = new QLabel(QStringLiteral("Estado: pulsa «Comprobar estado» para consultar el servidor LSP de GitHub Copilot."), ghGroup);
    m_lblGhStatus->setWordWrap(true);
    ghLayout->addWidget(m_lblGhStatus);

    auto *ghBtnRow = new QHBoxLayout();
    auto *btnGhCheck = new QPushButton(QStringLiteral("Comprobar estado"), ghGroup);
    connect(btnGhCheck, &QPushButton::clicked, this, [this]() {
        if (m_plugin && m_plugin->client()) {
            m_lblGhStatus->setText(QStringLiteral("Comprobando sesión de GitHub Copilot..."));
            m_plugin->client()->checkCopilotAuthStatus();
        }
    });

    m_btnGhSignIn = new QPushButton(QStringLiteral("Iniciar sesión en GitHub Copilot"), ghGroup);
    connect(m_btnGhSignIn, &QPushButton::clicked, this, [this]() {
        if (m_plugin && m_plugin->client()) {
            m_lblGhStatus->setText(QStringLiteral("Solicitando código de dispositivo a GitHub..."));
            m_plugin->client()->startCopilotSignIn();
        }
    });

    m_btnGhSignOut = new QPushButton(QStringLiteral("Cerrar sesión"), ghGroup);
    connect(m_btnGhSignOut, &QPushButton::clicked, this, [this]() {
        if (m_plugin && m_plugin->client()) {
            m_plugin->client()->signOutCopilot();
        }
    });

    ghBtnRow->addWidget(btnGhCheck);
    ghBtnRow->addWidget(m_btnGhSignIn);
    ghBtnRow->addWidget(m_btnGhSignOut);
    ghBtnRow->addStretch();
    ghLayout->addLayout(ghBtnRow);
    mainLayout->addWidget(ghGroup);

    // 4. Providers Credentials & URLs
    auto *provGroup = new QGroupBox(QStringLiteral("Conexión y API Keys por proveedor"), content);
    auto *provForm = new QFormLayout(provGroup);

    m_cmbProviderEdit = new QComboBox(provGroup);
    populateProviderCombo(m_cmbProviderEdit);
    provForm->addRow(QStringLiteral("Configurar proveedor:"), m_cmbProviderEdit);

    m_editBaseUrl = new QLineEdit(provGroup);
    provForm->addRow(QStringLiteral("Base URL:"), m_editBaseUrl);

    auto *keyRow = new QHBoxLayout();
    m_editApiKey = new QLineEdit(provGroup);
    m_editApiKey->setEchoMode(QLineEdit::Password);
    m_editApiKey->setPlaceholderText(QStringLiteral("Opcional si usas variables de entorno (OPENAI_API_KEY, GEMINI_API_KEY, ANTHROPIC_API_KEY)"));
    m_chkShowKey = new QCheckBox(QStringLiteral("Mostrar"), provGroup);
    connect(m_chkShowKey, &QCheckBox::toggled, this, [this](bool show) {
        m_editApiKey->setEchoMode(show ? QLineEdit::Normal : QLineEdit::Password);
    });
    keyRow->addWidget(m_editApiKey, 1);
    keyRow->addWidget(m_chkShowKey);
    provForm->addRow(QStringLiteral("API Key:"), keyRow);

    auto *hintLabel = new QLabel(
        QStringLiteral("<small>Las claves se guardan localmente en <code>~/.config/kate-copilot/config.json</code> con permisos 0600.</small>"),
        provGroup);
    hintLabel->setWordWrap(true);
    provForm->addRow(QString(), hintLabel);

    mainLayout->addWidget(provGroup);

    // 4. Local Python Backend
    auto *srvGroup = new QGroupBox(QStringLiteral("Backend híbrido local (Python)"), content);
    auto *srvForm = new QFormLayout(srvGroup);

    m_editHost = new QLineEdit(srvGroup);
    srvForm->addRow(QStringLiteral("Host:"), m_editHost);

    m_spinPort = new QSpinBox(srvGroup);
    m_spinPort->setRange(1024, 65535);
    srvForm->addRow(QStringLiteral("Puerto:"), m_spinPort);

    m_chkAutoStart = new QCheckBox(QStringLiteral("Iniciar backend automáticamente al abrir Kate"), srvGroup);
    srvForm->addRow(QString(), m_chkAutoStart);

    m_chkModernIcons = new QCheckBox(QStringLiteral("Usar iconos modernos Aurora en las barras laterales de Kate"), srvGroup);
    srvForm->addRow(QString(), m_chkModernIcons);

    mainLayout->addWidget(srvGroup);
    mainLayout->addStretch();

    scroll->setWidget(content);
    outerLayout->addWidget(scroll);

    // Connect change notifications
    auto markChanged = [this]() {
        if (!m_loadingUi) {
            Q_EMIT changed();
        }
    };
    connect(m_chkCompEnabled, &QCheckBox::toggled, this, markChanged);
    connect(m_cmbCompProvider, &QComboBox::currentIndexChanged, this, &CopilotConfigPage::onCompletionProviderChanged);
    connect(m_cmbCompModel, &QComboBox::currentTextChanged, this, markChanged);
    connect(m_spinDebounce, &QSpinBox::valueChanged, this, markChanged);
    connect(m_spinCompMaxTokens, &QSpinBox::valueChanged, this, markChanged);

    connect(m_cmbChatProvider, &QComboBox::currentIndexChanged, this, &CopilotConfigPage::onChatProviderChanged);
    connect(m_cmbChatModel, &QComboBox::currentTextChanged, this, markChanged);
    connect(m_editSystemPrompt, &QPlainTextEdit::textChanged, this, markChanged);

    connect(m_cmbProviderEdit, &QComboBox::currentIndexChanged, this, &CopilotConfigPage::onProviderEditorSwitched);
    connect(m_editBaseUrl, &QLineEdit::textEdited, this, markChanged);
    connect(m_editApiKey, &QLineEdit::textEdited, this, markChanged);

    connect(m_editHost, &QLineEdit::textEdited, this, markChanged);
    connect(m_spinPort, &QSpinBox::valueChanged, this, markChanged);
    connect(m_chkAutoStart, &QCheckBox::toggled, this, markChanged);
    connect(m_chkModernIcons, &QCheckBox::toggled, this, markChanged);

    if (m_plugin && m_plugin->client()) {
        connect(m_plugin->client(), &CopilotClient::modelsReceived, this, &CopilotConfigPage::onModelsReceived);
        connect(m_plugin->client(), &CopilotClient::copilotAuthStatus, this, &CopilotConfigPage::onCopilotAuthStatus);
        connect(m_plugin->client(), &CopilotClient::copilotSignInStarted, this, &CopilotConfigPage::onCopilotSignInStarted);
    }

    reset();

    if (m_plugin && m_plugin->client()) {
        m_plugin->client()->checkCopilotAuthStatus();
        const QString chatProv = m_cmbChatProvider->currentData().toString();
        const QString compProv = m_cmbCompProvider->currentData().toString();
        m_plugin->client()->fetchModels(chatProv);
        if (compProv != chatProv) {
            m_plugin->client()->fetchModels(compProv);
        }
    }
}

QString CopilotConfigPage::name() const
{
    return QStringLiteral("Kate Copilot");
}

QString CopilotConfigPage::fullName() const
{
    return QStringLiteral("Configuración de Kate Copilot (Ghost Text y Chat IA)");
}

QIcon CopilotConfigPage::icon() const
{
    return QIcon(QStringLiteral(":/icons/kate-copilot.svg"));
}

void CopilotConfigPage::loadToUi(const CopilotConfig &cfg)
{
    m_loadingUi = true;
    m_draft = cfg;

    m_chkCompEnabled->setChecked(cfg.completionEnabled);
    selectComboData(m_cmbCompProvider, cfg.completionProvider);
    m_cmbCompModel->setCurrentText(cfg.completionModel);
    m_spinDebounce->setValue(cfg.debounceMs);
    m_spinCompMaxTokens->setValue(cfg.completionMaxTokens);

    selectComboData(m_cmbChatProvider, cfg.chatProvider);
    m_cmbChatModel->setCurrentText(cfg.chatModel);
    m_editSystemPrompt->setPlainText(cfg.systemPrompt);

    m_currentEditedProvider = m_cmbProviderEdit->currentData().toString();
    loadProviderFieldsFromDraft(m_currentEditedProvider);

    m_editHost->setText(cfg.serverHost);
    m_spinPort->setValue(cfg.serverPort);
    m_chkAutoStart->setChecked(cfg.autoStart);
    m_chkModernIcons->setChecked(cfg.modernSidebarIcons);

    m_loadingUi = false;
}

void CopilotConfigPage::saveCurrentProviderFieldsToDraft()
{
    if (m_currentEditedProvider.isEmpty()) {
        return;
    }
    ProviderSettings ps = m_draft.providers.value(m_currentEditedProvider);
    ps.baseUrl = m_editBaseUrl->text().trimmed();
    ps.apiKey = m_editApiKey->text().trimmed();
    m_draft.providers.insert(m_currentEditedProvider, ps);
}

void CopilotConfigPage::loadProviderFieldsFromDraft(const QString &providerKey)
{
    const ProviderSettings ps = m_draft.providers.value(providerKey);
    m_editBaseUrl->setText(ps.baseUrl);
    m_editApiKey->setText(ps.apiKey);
}

void CopilotConfigPage::onProviderEditorSwitched(int)
{
    if (m_loadingUi) {
        return;
    }
    saveCurrentProviderFieldsToDraft();
    m_loadingUi = true;
    m_currentEditedProvider = m_cmbProviderEdit->currentData().toString();
    loadProviderFieldsFromDraft(m_currentEditedProvider);
    m_loadingUi = false;
}

void CopilotConfigPage::onCompletionProviderChanged(int)
{
    if (m_loadingUi) {
        return;
    }
    const QString prov = m_cmbCompProvider->currentData().toString();
    const ProviderSettings ps = m_draft.providers.value(prov);
    if (!ps.defaultCompletionModel.isEmpty()) {
        m_cmbCompModel->setCurrentText(ps.defaultCompletionModel);
    }
    if (m_plugin && m_plugin->client()) {
        m_plugin->client()->fetchModels(prov);
    }
    Q_EMIT changed();
}

void CopilotConfigPage::onChatProviderChanged(int)
{
    if (m_loadingUi) {
        return;
    }
    const QString prov = m_cmbChatProvider->currentData().toString();
    const ProviderSettings ps = m_draft.providers.value(prov);
    if (!ps.defaultChatModel.isEmpty()) {
        m_cmbChatModel->setCurrentText(ps.defaultChatModel);
    }
    if (m_plugin && m_plugin->client()) {
        m_plugin->client()->fetchModels(prov);
    }
    Q_EMIT changed();
}

void CopilotConfigPage::onModelsReceived(const QString &provider, const QStringList &models)
{
    if (models.isEmpty()) {
        return;
    }
    auto refill = [&](QComboBox *cmb) {
        const QString current = cmb->currentText();
        m_loadingUi = true;
        cmb->clear();
        cmb->addItems(models);
        cmb->setCurrentText(current.isEmpty() ? models.first() : current);
        m_loadingUi = false;
    };
    if (m_cmbCompProvider->currentData().toString() == provider) {
        refill(m_cmbCompModel);
    }
    if (m_cmbChatProvider->currentData().toString() == provider) {
        refill(m_cmbChatModel);
    }
}

CopilotConfig CopilotConfigPage::collectFromUi() const
{
    CopilotConfig cfg = m_draft;
    if (!m_currentEditedProvider.isEmpty()) {
        ProviderSettings ps = cfg.providers.value(m_currentEditedProvider);
        ps.baseUrl = m_editBaseUrl->text().trimmed();
        ps.apiKey = m_editApiKey->text().trimmed();
        cfg.providers.insert(m_currentEditedProvider, ps);
    }

    cfg.completionEnabled = m_chkCompEnabled->isChecked();
    cfg.completionProvider = m_cmbCompProvider->currentData().toString();
    cfg.completionModel = m_cmbCompModel->currentText().trimmed();
    cfg.debounceMs = m_spinDebounce->value();
    cfg.completionMaxTokens = m_spinCompMaxTokens->value();

    cfg.chatProvider = m_cmbChatProvider->currentData().toString();
    cfg.chatModel = m_cmbChatModel->currentText().trimmed();
    cfg.systemPrompt = m_editSystemPrompt->toPlainText();

    cfg.serverHost = m_editHost->text().trimmed();
    cfg.serverPort = m_spinPort->value();
    cfg.autoStart = m_chkAutoStart->isChecked();
    cfg.modernSidebarIcons = m_chkModernIcons->isChecked();
    return cfg;
}

void CopilotConfigPage::apply()
{
    const CopilotConfig cfg = collectFromUi();
    if (m_plugin) {
        m_plugin->applyConfig(cfg);
    }
}

void CopilotConfigPage::reset()
{
    loadToUi(m_plugin ? m_plugin->config() : CopilotConfig::load());
}

void CopilotConfigPage::defaults()
{
    loadToUi(CopilotConfig::defaults());
    Q_EMIT changed();
}

void CopilotConfigPage::onCopilotAuthStatus(bool signedIn,
                                            const QString &user,
                                            const QString &status,
                                            const QString &message,
                                            bool lspAvailable,
                                            bool cliAvailable)
{
    const QString tools = QStringLiteral("LSP: %1 · CLI: %2")
                              .arg(lspAvailable ? QStringLiteral("disponible") : QStringLiteral("no instalado"),
                                   cliAvailable ? QStringLiteral("disponible") : QStringLiteral("no instalada"));
    if (signedIn) {
        const QString who = user.isEmpty() ? QStringLiteral("autenticado") : QStringLiteral("@%1").arg(user);
        m_lblGhStatus->setText(QStringLiteral("<b>Conectado (%1)</b> — %2").arg(who.toHtmlEscaped(), tools));
    } else {
        QString extra = message.isEmpty() ? status : message;
        m_lblGhStatus->setText(
            QStringLiteral("No autenticado (%1) — %2").arg(extra.toHtmlEscaped(), tools));
    }
}

void CopilotConfigPage::onCopilotSignInStarted(const QString &userCode,
                                               const QString &verificationUri,
                                               const QString &status,
                                               const QString &error)
{
    if (!error.isEmpty()) {
        m_lblGhStatus->setText(QStringLiteral("Error al iniciar sesión: %1").arg(error.toHtmlEscaped()));
        return;
    }
    if (userCode.isEmpty()) {
        m_lblGhStatus->setText(QStringLiteral("Estado de inicio de sesión: %1").arg(status.toHtmlEscaped()));
        if (m_plugin && m_plugin->client()) {
            m_plugin->client()->checkCopilotAuthStatus();
        }
        return;
    }

    if (auto *cb = QApplication::clipboard()) {
        cb->setText(userCode);
    }
    const QString url = verificationUri.isEmpty() ? QStringLiteral("https://github.com/login/device") : verificationUri;
    QDesktopServices::openUrl(QUrl(url));

    m_lblGhStatus->setText(
        QStringLiteral("Código copiado al portapapeles: <b>%1</b> — Introdúcelo en <a href=\"%2\">%2</a> y luego pulsa «Comprobar estado».")
            .arg(userCode.toHtmlEscaped(), url.toHtmlEscaped()));
    m_lblGhStatus->setOpenExternalLinks(true);

    QMessageBox::information(
        this,
        QStringLiteral("Iniciar sesión en GitHub Copilot"),
        QStringLiteral("Se ha copiado tu código de dispositivo al portapapeles:\n\n    %1\n\n"
                       "Se abrirá %2 en tu navegador. Pega el código allí para autorizar Kate Copilot.\n"
                       "Cuando termines, pulsa «Comprobar estado».")
            .arg(userCode, url));

    if (m_plugin && m_plugin->client()) {
        QTimer::singleShot(12000, m_plugin->client(), &CopilotClient::checkCopilotAuthStatus);
    }
}
