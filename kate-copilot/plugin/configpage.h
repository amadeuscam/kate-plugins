#pragma once

#include "copilotconfig.h"

#include <KTextEditor/ConfigPage>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;

class KateCopilotPlugin;

class CopilotConfigPage : public KTextEditor::ConfigPage
{
    Q_OBJECT

public:
    CopilotConfigPage(KateCopilotPlugin *plugin, QWidget *parent = nullptr);

    QString name() const override;
    QString fullName() const override;
    QIcon icon() const override;

public Q_SLOTS:
    void apply() override;
    void reset() override;
    void defaults() override;

private Q_SLOTS:
    void onProviderEditorSwitched(int index);
    void onCompletionProviderChanged(int index);
    void onChatProviderChanged(int index);
    void onModelsReceived(const QString &provider, const QStringList &models);
    void onCopilotAuthStatus(bool signedIn,
                             const QString &user,
                             const QString &status,
                             const QString &message,
                             bool lspAvailable,
                             bool cliAvailable);
    void onCopilotSignInStarted(const QString &userCode,
                                const QString &verificationUri,
                                const QString &status,
                                const QString &error);

private:
    void loadToUi(const CopilotConfig &cfg);
    CopilotConfig collectFromUi() const;
    void saveCurrentProviderFieldsToDraft();
    void loadProviderFieldsFromDraft(const QString &providerKey);

    KateCopilotPlugin *m_plugin = nullptr;
    CopilotConfig m_draft;
    QString m_currentEditedProvider;
    bool m_loadingUi = false;

    // Completion (Ghost Text)
    QCheckBox *m_chkCompEnabled = nullptr;
    QComboBox *m_cmbCompProvider = nullptr;
    QComboBox *m_cmbCompModel = nullptr;
    QSpinBox *m_spinDebounce = nullptr;
    QSpinBox *m_spinCompMaxTokens = nullptr;

    // Chat
    QComboBox *m_cmbChatProvider = nullptr;
    QComboBox *m_cmbChatModel = nullptr;
    QPlainTextEdit *m_editSystemPrompt = nullptr;

    // Provider credentials & URL
    QComboBox *m_cmbProviderEdit = nullptr;
    QLineEdit *m_editBaseUrl = nullptr;
    QLineEdit *m_editApiKey = nullptr;
    QCheckBox *m_chkShowKey = nullptr;

    // Local backend
    QLineEdit *m_editHost = nullptr;
    QSpinBox *m_spinPort = nullptr;
    QCheckBox *m_chkAutoStart = nullptr;
    QCheckBox *m_chkModernIcons = nullptr;

    // GitHub Copilot account section
    QLabel *m_lblGhStatus = nullptr;
    QPushButton *m_btnGhSignIn = nullptr;
    QPushButton *m_btnGhSignOut = nullptr;
};
