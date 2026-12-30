#include "cursoranimator.h"
#include "cursoroverlay.h"
#include "cursorsettings.h"

#include <KActionCollection>
#include <KPluginFactory>
#include <KTextEditor/ConfigPage>
#include <KTextEditor/Editor>
#include <KTextEditor/MainWindow>
#include <KTextEditor/Plugin>
#include <KTextEditor/View>
#include <KXMLGUIClient>
#include <KXMLGUIFactory>

#include <QAction>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHash>
#include <QIcon>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

class CursorPreviewWidget : public QWidget {
public:
    explicit CursorPreviewWidget(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setMinimumHeight(56);
        setMaximumHeight(64);
        m_clock.start();
        connect(&m_timer, &QTimer::timeout, this, QOverload<>::of(&QWidget::update));
        m_timer.start(16);
    }

    void setPreviewSettings(const CursorSettings &s)
    {
        m_settings = s;
        m_clock.restart();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        p.setPen(QPen(QColor(QStringLiteral("#2d3748")), 1.0));
        p.setBrush(QColor(QStringLiteral("#0f1419")));
        p.drawRoundedRect(box, 6.0, 6.0);

        // Active line highlight band
        const qreal lineH = 24.0;
        const qreal lineY = (height() - lineH) * 0.5;
        p.fillRect(QRectF(2.0, lineY, width() - 4.0, lineH), QColor(QStringLiteral("#1a2230")));

        QFont codeFont(QStringLiteral("monospace"));
        codeFont.setStyleHint(QFont::Monospace);
        codeFont.setPointSize(11);
        p.setFont(codeFont);
        const QFontMetricsF fm(codeFont);

        const QString prefix = QStringLiteral("const cursor = ");
        const QString suffix = QStringLiteral("\"custom\";");
        const qreal startX = 16.0;
        const qreal baseline = lineY + (lineH + fm.ascent() - fm.descent()) * 0.5;

        p.setPen(QColor(QStringLiteral("#94a3b8")));
        p.drawText(QPointF(startX, baseline), prefix);

        const qreal caretX = startX + fm.horizontalAdvance(prefix);
        p.setPen(QColor(QStringLiteral("#a5d6a7")));
        p.drawText(QPointF(caretX, baseline), suffix);

        if (!m_settings.enabled) {
            return;
        }

        // Skip typing hold in preview so users immediately see the blink animation
        const BlinkFrame frame = CursorAnimator::evaluate(
            m_settings.blinkStyle,
            m_clock.elapsed() + CursorAnimator::kTypingHoldMs,
            m_settings.blinkIntervalMs);

        if (frame.opacity <= 0.01) {
            return;
        }

        const qreal charW = fm.horizontalAdvance(QLatin1Char('"'));
        const QColor baseColor = m_settings.color.isValid() ? m_settings.color : QColor(QStringLiteral("#f0b429"));
        const qreal heightFactor = static_cast<qreal>(qBound(50, m_settings.heightPercent, 150)) / 100.0;
        QRectF caretRect;
        qreal radius = 0.0;

        switch (m_settings.shape) {
        case CursorShape::Line: {
            const qreal w = static_cast<qreal>(qBound(1, m_settings.widthPx, 6));
            const qreal h = std::max<qreal>(2.0, lineH * heightFactor * frame.heightScale);
            const qreal top = lineY + (lineH - h) * 0.5;
            caretRect = QRectF(caretX - (w - 1.0) * 0.5, top, w, h);
            radius = (m_settings.roundedCaps && w >= 2.0) ? std::min<qreal>(w * 0.45, 2.0) : 0.0;
            break;
        }
        case CursorShape::Underline: {
            const qreal h = static_cast<qreal>(qBound(1, m_settings.widthPx, 6));
            const qreal w = std::max<qreal>(4.0, charW * frame.heightScale);
            caretRect = QRectF(caretX + (charW - w) * 0.5, lineY + (lineH * (1.0 + heightFactor)) * 0.5 - h, w, h);
            radius = (m_settings.roundedCaps && h >= 2.0) ? std::min<qreal>(h * 0.45, 1.5) : 0.0;
            break;
        }
        case CursorShape::Block: {
            const qreal h = std::max<qreal>(2.0, lineH * heightFactor * frame.heightScale);
            caretRect = QRectF(caretX, lineY + (lineH - h) * 0.5, charW, h);
            radius = m_settings.roundedCaps ? 2.0 : 0.0;
            break;
        }
        }

        if (m_settings.glowEnabled) {
            for (int layer = 3; layer >= 1; --layer) {
                const qreal exp = layer * 1.6;
                QColor glow = baseColor;
                glow.setAlphaF(qBound(0.0, frame.opacity * (0.14 / layer), 1.0));
                p.setPen(Qt::NoPen);
                p.setBrush(glow);
                p.drawRoundedRect(caretRect.adjusted(-exp, -exp * 0.6, exp, exp * 0.6), radius + exp * 0.5, radius + exp * 0.5);
            }
        }

        if (m_settings.shape == CursorShape::Block) {
            QColor fill = baseColor;
            fill.setAlphaF(qBound(0.0, frame.opacity * 0.36, 1.0));
            QColor border = baseColor;
            border.setAlphaF(qBound(0.0, frame.opacity * 0.95, 1.0));
            p.setBrush(fill);
            p.setPen(QPen(border, 1.25));
            p.drawRoundedRect(caretRect.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
        } else {
            QColor fill = baseColor;
            fill.setAlphaF(qBound(0.0, frame.opacity, 1.0));
            p.setPen(Qt::NoPen);
            p.setBrush(fill);
            p.drawRoundedRect(caretRect, radius, radius);
        }
    }

private:
    CursorSettings m_settings;
    QTimer m_timer;
    QElapsedTimer m_clock;
};

} // namespace

class CursorPlugin;

class CursorPluginView : public QObject, public KXMLGUIClient {
    Q_OBJECT
public:
    CursorPluginView(CursorPlugin *plugin, KTextEditor::MainWindow *mainWindow);
    ~CursorPluginView() override;

    void applySettings(const CursorSettings &settings);

private:
    void attachView(KTextEditor::View *view);
    void detachView(KTextEditor::View *view);

    CursorPlugin *m_plugin = nullptr;
    QPointer<KTextEditor::MainWindow> m_mainWindow;
    QHash<KTextEditor::View *, QPointer<CursorOverlay>> m_overlays;
    QPointer<QAction> m_toggleAct;
};

class CursorConfigPage : public KTextEditor::ConfigPage {
    Q_OBJECT
public:
    explicit CursorConfigPage(CursorPlugin *plugin, QWidget *parent = nullptr);

    QString name() const override { return QStringLiteral("Custom Cursor"); }
    QString fullName() const override { return QStringLiteral("Custom Cursor (VS Code Style)"); }
    QIcon icon() const override { return QIcon::fromTheme(QStringLiteral("edit-select-text")); }

    void apply() override;
    void reset() override;
    void defaults() override;

private:
    void loadToUi(const CursorSettings &s);
    CursorSettings collectFromUi() const;
    void updateColorSwatch();
    void notifyChanged();

    CursorPlugin *m_plugin = nullptr;
    bool m_loading = false;
    QColor m_color;

    CursorPreviewWidget *m_preview = nullptr;
    QCheckBox *m_chkEnabled = nullptr;
    QPushButton *m_colorBtn = nullptr;
    QComboBox *m_blinkCombo = nullptr;
    QComboBox *m_shapeCombo = nullptr;
    QSpinBox *m_spinWidth = nullptr;
    QSlider *m_heightSlider = nullptr;
    QLabel *m_heightLabel = nullptr;
    QSlider *m_speedSlider = nullptr;
    QLabel *m_speedLabel = nullptr;
    QCheckBox *m_chkGlide = nullptr;
    QCheckBox *m_chkGlow = nullptr;
    QCheckBox *m_chkRounded = nullptr;
    QCheckBox *m_chkHideInactive = nullptr;
};

class CursorPlugin : public KTextEditor::Plugin {
    Q_OBJECT
public:
    explicit CursorPlugin(QObject *parent, const KPluginMetaData &metaData, const QVariantList &args)
        : KTextEditor::Plugin(parent)
    {
        Q_UNUSED(metaData);
        Q_UNUSED(args);
        m_settings = CursorSettings::load();
    }

    QObject *createView(KTextEditor::MainWindow *mainWindow) override
    {
        auto *pv = new CursorPluginView(this, mainWindow);
        m_views.append(pv);
        connect(pv, &QObject::destroyed, this, [this, pv]() { m_views.removeAll(pv); });
        return pv;
    }

    int configPages() const override { return 1; }

    KTextEditor::ConfigPage *configPage(int number, QWidget *parent) override
    {
        if (number == 0) {
            return new CursorConfigPage(this, parent);
        }
        return nullptr;
    }

    const CursorSettings &settings() const { return m_settings; }

    void setSettings(const CursorSettings &s, bool persist = true)
    {
        m_settings = s;
        if (persist) {
            m_settings.save();
        }
        for (const QPointer<CursorPluginView> &pv : m_views) {
            if (pv) {
                pv->applySettings(m_settings);
            }
        }
    }

private:
    CursorSettings m_settings;
    QList<QPointer<CursorPluginView>> m_views;
};

CursorPluginView::CursorPluginView(CursorPlugin *plugin, KTextEditor::MainWindow *mainWindow)
    : QObject(mainWindow)
    , m_plugin(plugin)
    , m_mainWindow(mainWindow)
{
    setComponentName(QStringLiteral("katecursorplugin"), QStringLiteral("Custom Cursor"));

    if (m_mainWindow) {
        for (KTextEditor::View *v : m_mainWindow->views()) {
            attachView(v);
        }
        connect(m_mainWindow, &KTextEditor::MainWindow::viewCreated, this, &CursorPluginView::attachView);

        auto *ac = actionCollection();
        m_toggleAct = ac->addAction(QStringLiteral("kate_cursor_toggle"));
        m_toggleAct->setText(QStringLiteral("Custom Cursor: Toggle Enabled"));
        m_toggleAct->setIcon(QIcon::fromTheme(QStringLiteral("edit-select-text")));
        m_toggleAct->setCheckable(true);
        m_toggleAct->setChecked(m_plugin->settings().enabled);
        connect(m_toggleAct, &QAction::toggled, this, [this](bool on) {
            CursorSettings s = m_plugin->settings();
            if (s.enabled != on) {
                s.enabled = on;
                m_plugin->setSettings(s);
            }
        });

        auto *colorAct = ac->addAction(QStringLiteral("kate_cursor_pick_color"));
        colorAct->setText(QStringLiteral("Custom Cursor: Choose Color…"));
        colorAct->setIcon(QIcon::fromTheme(QStringLiteral("color-picker")));
        connect(colorAct, &QAction::triggered, this, [this]() {
            CursorSettings s = m_plugin->settings();
            QWidget *parent = m_mainWindow ? m_mainWindow->window() : nullptr;
            const QColor picked = QColorDialog::getColor(s.color, parent, QStringLiteral("Choose Cursor Color"));
            if (picked.isValid()) {
                s.color = picked;
                s.enabled = true;
                m_plugin->setSettings(s);
            }
        });

        auto *cycleAct = ac->addAction(QStringLiteral("kate_cursor_cycle_blink"));
        cycleAct->setText(QStringLiteral("Custom Cursor: Cycle Blink Style"));
        cycleAct->setIcon(QIcon::fromTheme(QStringLiteral("view-refresh")));
        connect(cycleAct, &QAction::triggered, this, [this]() {
            CursorSettings s = m_plugin->settings();
            const int next = (static_cast<int>(s.blinkStyle) + 1) % 5;
            s.blinkStyle = static_cast<CursorBlinkStyle>(next);
            s.enabled = true;
            m_plugin->setSettings(s);
        });

        if (m_mainWindow->guiFactory()) {
            m_mainWindow->guiFactory()->addClient(this);
        }
    }
}

CursorPluginView::~CursorPluginView()
{
    if (m_mainWindow && m_mainWindow->guiFactory()) {
        m_mainWindow->guiFactory()->removeClient(this);
    }
    for (auto it = m_overlays.begin(); it != m_overlays.end(); ++it) {
        if (it.value()) {
            delete it.value();
        }
    }
    m_overlays.clear();
}

void CursorPluginView::attachView(KTextEditor::View *view)
{
    if (!view || m_overlays.contains(view)) {
        return;
    }
    auto *overlay = new CursorOverlay(view);
    overlay->applySettings(m_plugin->settings());
    m_overlays.insert(view, overlay);
    connect(view, &QObject::destroyed, this, [this, view]() { detachView(view); });
}

void CursorPluginView::detachView(KTextEditor::View *view)
{
    auto it = m_overlays.find(view);
    if (it != m_overlays.end()) {
        // Overlay is a child of view/focusProxy, so Qt deletes it with the view.
        m_overlays.erase(it);
    }
}

void CursorPluginView::applySettings(const CursorSettings &settings)
{
    if (m_toggleAct) {
        QSignalBlocker blocker(m_toggleAct);
        m_toggleAct->setChecked(settings.enabled);
    }
    for (auto it = m_overlays.begin(); it != m_overlays.end(); ++it) {
        if (it.value()) {
            it.value()->applySettings(settings);
        }
    }
}

CursorConfigPage::CursorConfigPage(CursorPlugin *plugin, QWidget *parent)
    : KTextEditor::ConfigPage(parent)
    , m_plugin(plugin)
{
    auto *root = new QVBoxLayout(this);

    auto *previewBox = new QGroupBox(QStringLiteral("Live preview"), this);
    auto *previewLayout = new QVBoxLayout(previewBox);
    m_preview = new CursorPreviewWidget(previewBox);
    previewLayout->addWidget(m_preview);
    root->addWidget(previewBox);

    auto *box = new QGroupBox(QStringLiteral("Cursor appearance and blinking"), this);
    auto *form = new QFormLayout(box);

    m_chkEnabled = new QCheckBox(QStringLiteral("Enable custom cursor"), box);
    connect(m_chkEnabled, &QCheckBox::toggled, this, &CursorConfigPage::notifyChanged);
    form->addRow(QString(), m_chkEnabled);

    // Color picker + curated presets
    auto *colorRow = new QHBoxLayout();
    m_colorBtn = new QPushButton(box);
    m_colorBtn->setMinimumWidth(130);
    connect(m_colorBtn, &QPushButton::clicked, this, [this]() {
        const QColor picked = QColorDialog::getColor(m_color, this, QStringLiteral("Choose Cursor Color"));
        if (picked.isValid() && picked != m_color) {
            m_color = picked;
            updateColorSwatch();
            notifyChanged();
        }
    });
    colorRow->addWidget(m_colorBtn);

    const QList<QPair<QString, QString>> presets = {
        {QStringLiteral("Amber Gold"), QStringLiteral("#f0b429")},
        {QStringLiteral("Ayu Orange"), QStringLiteral("#ff8f40")},
        {QStringLiteral("VS Code Cyan"), QStringLiteral("#4fc1ff")},
        {QStringLiteral("Emerald"), QStringLiteral("#3fb950")},
        {QStringLiteral("Coral Red"), QStringLiteral("#ff6b6b")},
        {QStringLiteral("Neon Violet"), QStringLiteral("#a371f7")},
        {QStringLiteral("Hot Pink"), QStringLiteral("#f778ba")},
        {QStringLiteral("Pure White"), QStringLiteral("#ffffff")},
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
                notifyChanged();
            }
        });
        colorRow->addWidget(sw);
    }
    colorRow->addStretch();
    form->addRow(QStringLiteral("Cursor color:"), colorRow);

    m_blinkCombo = new QComboBox(box);
    for (int i = 0; i <= static_cast<int>(CursorBlinkStyle::Solid); ++i) {
        const auto style = static_cast<CursorBlinkStyle>(i);
        m_blinkCombo->addItem(CursorSettings::blinkStyleDisplayName(style), i);
    }
    connect(m_blinkCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &CursorConfigPage::notifyChanged);
    form->addRow(QStringLiteral("Blink style:"), m_blinkCombo);

    auto *speedRow = new QHBoxLayout();
    m_speedSlider = new QSlider(Qt::Horizontal, box);
    m_speedSlider->setRange(300, 2200);
    m_speedSlider->setSingleStep(50);
    m_speedSlider->setPageStep(150);
    m_speedLabel = new QLabel(box);
    m_speedLabel->setMinimumWidth(74);
    connect(m_speedSlider, &QSlider::valueChanged, this, [this](int ms) {
        m_speedLabel->setText(QStringLiteral("%1 ms").arg(ms));
        notifyChanged();
    });
    speedRow->addWidget(m_speedSlider, 1);
    speedRow->addWidget(m_speedLabel);
    form->addRow(QStringLiteral("Blink cycle:"), speedRow);

    m_shapeCombo = new QComboBox(box);
    for (int i = 0; i <= static_cast<int>(CursorShape::Underline); ++i) {
        const auto shape = static_cast<CursorShape>(i);
        m_shapeCombo->addItem(CursorSettings::shapeDisplayName(shape), i);
    }
    connect(m_shapeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &CursorConfigPage::notifyChanged);
    form->addRow(QStringLiteral("Cursor shape:"), m_shapeCombo);

    m_spinWidth = new QSpinBox(box);
    m_spinWidth->setRange(1, 6);
    m_spinWidth->setSuffix(QStringLiteral(" px"));
    connect(m_spinWidth, QOverload<int>::of(&QSpinBox::valueChanged), this, &CursorConfigPage::notifyChanged);
    form->addRow(QStringLiteral("Thickness:"), m_spinWidth);

    auto *heightRow = new QHBoxLayout();
    m_heightSlider = new QSlider(Qt::Horizontal, box);
    m_heightSlider->setRange(50, 150);
    m_heightSlider->setSingleStep(5);
    m_heightSlider->setPageStep(10);
    m_heightSlider->setToolTip(QStringLiteral("Vertical cursor height relative to line height (50%–150%)"));
    m_heightLabel = new QLabel(box);
    m_heightLabel->setMinimumWidth(74);
    connect(m_heightSlider, &QSlider::valueChanged, this, [this](int pct) {
        m_heightLabel->setText(QStringLiteral("%1 %").arg(pct));
        notifyChanged();
    });
    heightRow->addWidget(m_heightSlider, 1);
    heightRow->addWidget(m_heightLabel);
    form->addRow(QStringLiteral("Height:"), heightRow);

    m_chkGlide = new QCheckBox(QStringLiteral("Smooth caret animation (slide smoothly when moving)"), box);
    connect(m_chkGlide, &QCheckBox::toggled, this, &CursorConfigPage::notifyChanged);
    form->addRow(QString(), m_chkGlide);

    m_chkGlow = new QCheckBox(QStringLiteral("Soft glow around cursor"), box);
    connect(m_chkGlow, &QCheckBox::toggled, this, &CursorConfigPage::notifyChanged);
    form->addRow(QString(), m_chkGlow);

    m_chkRounded = new QCheckBox(QStringLiteral("Rounded cursor ends"), box);
    connect(m_chkRounded, &QCheckBox::toggled, this, &CursorConfigPage::notifyChanged);
    form->addRow(QString(), m_chkRounded);

    m_chkHideInactive = new QCheckBox(QStringLiteral("Hide cursor when editor view is inactive"), box);
    connect(m_chkHideInactive, &QCheckBox::toggled, this, &CursorConfigPage::notifyChanged);
    form->addRow(QString(), m_chkHideInactive);

    root->addWidget(box);
    root->addStretch();

    reset();
}

void CursorConfigPage::updateColorSwatch()
{
    const QColor c = m_color.isValid() ? m_color : CursorSettings::defaults().color;
    const QString textColor = (c.lightness() > 140) ? QStringLiteral("#111111") : QStringLiteral("#ffffff");
    m_colorBtn->setText(c.name().toUpper());
    m_colorBtn->setStyleSheet(QStringLiteral(
                                  "QPushButton { background-color: %1; color: %2; font-weight: bold; "
                                  "border: 1px solid rgba(128,128,128,0.5); border-radius: 4px; padding: 4px 10px; }")
                                  .arg(c.name(), textColor));
}

void CursorConfigPage::loadToUi(const CursorSettings &s)
{
    m_loading = true;
    m_chkEnabled->setChecked(s.enabled);
    m_color = s.color;
    updateColorSwatch();
    m_blinkCombo->setCurrentIndex(static_cast<int>(s.blinkStyle));
    m_shapeCombo->setCurrentIndex(static_cast<int>(s.shape));
    m_spinWidth->setValue(s.widthPx);
    m_heightSlider->setValue(s.heightPercent);
    m_heightLabel->setText(QStringLiteral("%1 %").arg(s.heightPercent));
    m_speedSlider->setValue(s.blinkIntervalMs);
    m_speedLabel->setText(QStringLiteral("%1 ms").arg(s.blinkIntervalMs));
    m_chkGlide->setChecked(s.smoothGlide);
    m_chkGlow->setChecked(s.glowEnabled);
    m_chkRounded->setChecked(s.roundedCaps);
    m_chkHideInactive->setChecked(s.hideWhenInactive);
    m_preview->setPreviewSettings(s);
    m_loading = false;
}

CursorSettings CursorConfigPage::collectFromUi() const
{
    CursorSettings s;
    s.enabled = m_chkEnabled->isChecked();
    s.color = m_color.isValid() ? m_color : CursorSettings::defaults().color;
    s.blinkStyle = static_cast<CursorBlinkStyle>(m_blinkCombo->currentData().toInt());
    s.shape = static_cast<CursorShape>(m_shapeCombo->currentData().toInt());
    s.widthPx = m_spinWidth->value();
    s.heightPercent = m_heightSlider->value();
    s.blinkIntervalMs = m_speedSlider->value();
    s.smoothGlide = m_chkGlide->isChecked();
    s.glowEnabled = m_chkGlow->isChecked();
    s.roundedCaps = m_chkRounded->isChecked();
    s.hideWhenInactive = m_chkHideInactive->isChecked();
    return s;
}

void CursorConfigPage::notifyChanged()
{
    if (m_loading) {
        return;
    }
    m_preview->setPreviewSettings(collectFromUi());
    Q_EMIT changed();
}

void CursorConfigPage::apply()
{
    if (m_plugin) {
        m_plugin->setSettings(collectFromUi(), true);
    }
}

void CursorConfigPage::reset()
{
    if (m_plugin) {
        loadToUi(m_plugin->settings());
    } else {
        loadToUi(CursorSettings::defaults());
    }
}

void CursorConfigPage::defaults()
{
    loadToUi(CursorSettings::defaults());
    Q_EMIT changed();
}

K_PLUGIN_FACTORY_WITH_JSON(CursorPluginFactory, "katecursorplugin.json", registerPlugin<CursorPlugin>();)

#include "plugin.moc"
