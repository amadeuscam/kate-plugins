#include "explorersettings.h"
#include "explorerwidget.h"

#include <KActionCollection>
#include <KPluginFactory>
#include <KTextEditor/ConfigPage>
#include <KTextEditor/MainWindow>
#include <KTextEditor/Plugin>
#include <KXMLGUIClient>
#include <KXMLGUIFactory>

#include <QAction>
#include <QCheckBox>
#include <QColorDialog>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeySequence>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

class FileExplorerPlugin;

class FileExplorerConfigPage : public KTextEditor::ConfigPage
{
    Q_OBJECT

public:
    FileExplorerConfigPage(FileExplorerPlugin *plugin, QWidget *parent = nullptr);

    QString name() const override { return QStringLiteral("Explorador de archivos"); }
    QString fullName() const override { return QStringLiteral("Explorador de archivos (VS Code) — Apariencia"); }
    QIcon icon() const override { return QIcon::fromTheme(QStringLiteral("folder")); }

public Q_SLOTS:
    void apply() override;
    void reset() override;
    void defaults() override;

private:
    void loadToUi(const ExplorerStyleSettings &s);
    void updateColorSwatch();

    FileExplorerPlugin *m_plugin = nullptr;
    QColor m_color;
    bool m_loading = false;

    QPushButton *m_colorBtn = nullptr;
    QCheckBox *m_chkRow = nullptr;
    QCheckBox *m_chkBranches = nullptr;
    QDoubleSpinBox *m_spinWidth = nullptr;
    QSpinBox *m_spinOpacity = nullptr;
};

class FileExplorerPluginView : public QObject, public KXMLGUIClient
{
    Q_OBJECT

public:
    FileExplorerPluginView(FileExplorerPlugin *plugin, KTextEditor::MainWindow *mainWindow);
    ~FileExplorerPluginView() override;

    void applyStyle(const ExplorerStyleSettings &s)
    {
        if (m_explorer) {
            m_explorer->applyStyleSettings(s);
        }
    }

private:
    FileExplorerPlugin *m_plugin = nullptr;
    KTextEditor::MainWindow *m_mainWindow = nullptr;
    QPointer<QWidget> m_toolView;
    QPointer<ExplorerWidget> m_explorer;
};

class FileExplorerPlugin : public KTextEditor::Plugin
{
    Q_OBJECT

public:
    explicit FileExplorerPlugin(QObject *parent = nullptr, const QVariantList & = {})
        : KTextEditor::Plugin(parent)
        , m_settings(ExplorerStyleSettings::load())
    {
    }

    QObject *createView(KTextEditor::MainWindow *mainWindow) override
    {
        return new FileExplorerPluginView(this, mainWindow);
    }

    int configPages() const override { return 1; }

    KTextEditor::ConfigPage *configPage(int number, QWidget *parent) override
    {
        if (number == 0) {
            return new FileExplorerConfigPage(this, parent);
        }
        return nullptr;
    }

    const ExplorerStyleSettings &settings() const { return m_settings; }

    void applySettings(const ExplorerStyleSettings &s)
    {
        m_settings = s;
        m_settings.save();
        Q_EMIT settingsChanged(m_settings);
    }

Q_SIGNALS:
    void settingsChanged(const ExplorerStyleSettings &settings);

private:
    ExplorerStyleSettings m_settings;
};

FileExplorerPluginView::FileExplorerPluginView(FileExplorerPlugin *plugin, KTextEditor::MainWindow *mainWindow)
    : QObject(mainWindow)
    , m_plugin(plugin)
    , m_mainWindow(mainWindow)
{
    m_toolView = m_mainWindow->createToolView(plugin,
                                              QStringLiteral("kate_file_explorer"),
                                              KTextEditor::MainWindow::Left,
                                              QIcon::fromTheme(QStringLiteral("folder")),
                                              QStringLiteral("Explorador"));
    if (m_toolView) {
        m_explorer = new ExplorerWidget(m_mainWindow, m_toolView);
        m_explorer->applyStyleSettings(m_plugin->settings());
        connect(m_explorer, &ExplorerWidget::configureRequested, this, [this]() {
            if (m_mainWindow && m_plugin) {
                m_mainWindow->showPluginConfigPage(m_plugin, 0);
            }
        });
        if (m_toolView->layout()) {
            m_toolView->layout()->addWidget(m_explorer);
        } else {
            auto *layout = new QVBoxLayout(m_toolView);
            layout->setContentsMargins(0, 0, 0, 0);
            layout->addWidget(m_explorer);
        }
    }

    connect(m_plugin, &FileExplorerPlugin::settingsChanged, this, &FileExplorerPluginView::applyStyle);

    auto *focusAct = actionCollection()->addAction(QStringLiteral("kate_file_explorer_focus"));
    focusAct->setText(QStringLiteral("Explorador: Enfocar árbol de archivos"));
    actionCollection()->setDefaultShortcut(focusAct, QKeySequence(Qt::ALT | Qt::SHIFT | Qt::Key_E));
    connect(focusAct, &QAction::triggered, this, [this]() {
        if (m_toolView && m_mainWindow) {
            m_mainWindow->showToolView(m_toolView);
        }
        if (m_explorer) {
            m_explorer->focusTree();
        }
    });

    auto *revealAct = actionCollection()->addAction(QStringLiteral("kate_file_explorer_reveal"));
    revealAct->setText(QStringLiteral("Explorador: Revelar archivo activo"));
    connect(revealAct, &QAction::triggered, this, [this]() {
        if (m_toolView && m_mainWindow) {
            m_mainWindow->showToolView(m_toolView);
        }
        if (m_explorer) {
            m_explorer->revealActiveDocument();
        }
    });

    auto *openFolderAct = actionCollection()->addAction(QStringLiteral("kate_file_explorer_open_folder"));
    openFolderAct->setText(QStringLiteral("Explorador: Abrir carpeta raíz…"));
    connect(openFolderAct, &QAction::triggered, this, [this]() {
        if (m_toolView && m_mainWindow) {
            m_mainWindow->showToolView(m_toolView);
        }
        if (m_explorer) {
            m_explorer->openFolderDialog();
        }
    });

    if (m_mainWindow->guiFactory()) {
        m_mainWindow->guiFactory()->addClient(this);
    }
}

FileExplorerPluginView::~FileExplorerPluginView()
{
    if (m_mainWindow && m_mainWindow->guiFactory()) {
        m_mainWindow->guiFactory()->removeClient(this);
    }
    delete m_toolView.data();
}

FileExplorerConfigPage::FileExplorerConfigPage(FileExplorerPlugin *plugin, QWidget *parent)
    : KTextEditor::ConfigPage(parent)
    , m_plugin(plugin)
{
    auto *root = new QVBoxLayout(this);

    auto *box = new QGroupBox(QStringLiteral("Resaltado del archivo activo en el árbol"), this);
    auto *form = new QFormLayout(box);

    // Color picker + quick presets
    auto *colorRow = new QHBoxLayout();
    m_colorBtn = new QPushButton(box);
    m_colorBtn->setMinimumWidth(140);
    connect(m_colorBtn, &QPushButton::clicked, this, [this]() {
        const QColor picked = QColorDialog::getColor(m_color, this, QStringLiteral("Elegir color de resaltado"));
        if (picked.isValid() && picked != m_color) {
            m_color = picked;
            updateColorSwatch();
            if (!m_loading) {
                Q_EMIT changed();
            }
        }
    });
    colorRow->addWidget(m_colorBtn);

    const QList<QPair<QString, QString>> presets = {
        {QStringLiteral("Cyan VS Code"), QStringLiteral("#4fc1ff")},
        {QStringLiteral("Esmeralda"), QStringLiteral("#3fb950")},
        {QStringLiteral("Violeta"), QStringLiteral("#a371f7")},
        {QStringLiteral("Ámbar"), QStringLiteral("#f0b429")},
        {QStringLiteral("Rosa"), QStringLiteral("#f778ba")},
        {QStringLiteral("Azul Breeze"), QStringLiteral("#3daee9")},
    };
    for (const auto &preset : presets) {
        auto *sw = new QToolButton(box);
        sw->setFixedSize(22, 22);
        sw->setToolTip(QStringLiteral("%1 (%2)").arg(preset.first, preset.second));
        sw->setStyleSheet(QStringLiteral("QToolButton { background-color: %1; border: 1px solid rgba(255,255,255,0.35); border-radius: 4px; }"
                                         "QToolButton:hover { border: 2px solid #ffffff; }")
                              .arg(preset.second));
        const QColor c(preset.second);
        connect(sw, &QToolButton::clicked, this, [this, c]() {
            if (c != m_color) {
                m_color = c;
                updateColorSwatch();
                if (!m_loading) {
                    Q_EMIT changed();
                }
            }
        });
        colorRow->addWidget(sw);
    }
    colorRow->addStretch();
    form->addRow(QStringLiteral("Color de acento:"), colorRow);

    m_chkBranches = new QCheckBox(QStringLiteral("Iluminar líneas de rama del árbol hasta el archivo activo"), box);
    connect(m_chkBranches, &QCheckBox::toggled, this, [this]() {
        if (!m_loading) {
            Q_EMIT changed();
        }
    });
    form->addRow(QString(), m_chkBranches);

    m_chkRow = new QCheckBox(QStringLiteral("Iluminar fila y barra lateral del archivo activo"), box);
    connect(m_chkRow, &QCheckBox::toggled, this, [this]() {
        if (!m_loading) {
            Q_EMIT changed();
        }
    });
    form->addRow(QString(), m_chkRow);

    m_spinWidth = new QDoubleSpinBox(box);
    m_spinWidth->setRange(1.0, 4.0);
    m_spinWidth->setSingleStep(0.25);
    m_spinWidth->setDecimals(2);
    m_spinWidth->setSuffix(QStringLiteral(" px"));
    connect(m_spinWidth, &QDoubleSpinBox::valueChanged, this, [this]() {
        if (!m_loading) {
            Q_EMIT changed();
        }
    });
    form->addRow(QStringLiteral("Grosor de línea de rama:"), m_spinWidth);

    m_spinOpacity = new QSpinBox(box);
    m_spinOpacity->setRange(0, 100);
    m_spinOpacity->setSingleStep(5);
    m_spinOpacity->setSuffix(QStringLiteral(" %"));
    connect(m_spinOpacity, &QSpinBox::valueChanged, this, [this]() {
        if (!m_loading) {
            Q_EMIT changed();
        }
    });
    form->addRow(QStringLiteral("Opacidad del fondo de fila:"), m_spinOpacity);

    root->addWidget(box);
    root->addStretch();

    reset();
}

void FileExplorerConfigPage::updateColorSwatch()
{
    const QColor c = m_color.isValid() ? m_color : ExplorerStyleSettings::defaults().activeColor;
    const QString textColor = (c.lightness() > 140) ? QStringLiteral("#111111") : QStringLiteral("#ffffff");
    m_colorBtn->setText(c.name().toUpper());
    m_colorBtn->setStyleSheet(QStringLiteral(
                                  "QPushButton { background-color: %1; color: %2; font-weight: bold; "
                                  "border: 1px solid rgba(128,128,128,0.5); border-radius: 4px; padding: 4px 10px; }")
                                  .arg(c.name(), textColor));
}

void FileExplorerConfigPage::loadToUi(const ExplorerStyleSettings &s)
{
    m_loading = true;
    m_color = s.activeColor;
    updateColorSwatch();
    m_chkBranches->setChecked(s.highlightBranchLines);
    m_chkRow->setChecked(s.highlightActiveRow);
    m_spinWidth->setValue(s.branchLineWidth);
    m_spinOpacity->setValue(s.rowFillOpacityPct);
    m_loading = false;
}

void FileExplorerConfigPage::apply()
{
    if (!m_plugin) {
        return;
    }
    ExplorerStyleSettings s;
    s.activeColor = m_color.isValid() ? m_color : ExplorerStyleSettings::defaults().activeColor;
    s.highlightBranchLines = m_chkBranches->isChecked();
    s.highlightActiveRow = m_chkRow->isChecked();
    s.branchLineWidth = m_spinWidth->value();
    s.rowFillOpacityPct = m_spinOpacity->value();
    m_plugin->applySettings(s);
}

void FileExplorerConfigPage::reset()
{
    loadToUi(m_plugin ? m_plugin->settings() : ExplorerStyleSettings::load());
}

void FileExplorerConfigPage::defaults()
{
    loadToUi(ExplorerStyleSettings::defaults());
    Q_EMIT changed();
}

K_PLUGIN_FACTORY_WITH_JSON(FileExplorerPluginFactory, "katefileexplorerplugin.json", registerPlugin<FileExplorerPlugin>();)

#include "plugin.moc"
