#include "dashboardwidget.h"

#include "activitychartwidget.h"
#include "codingtracker.h"

#include <QApplication>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>
#include <QStyle>
#include <QTime>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>

namespace {

QColor blendColors(const QColor &a, const QColor &b, qreal t)
{
    const qreal k = qBound<qreal>(0.0, t, 1.0);
    return QColor::fromRgbF(a.redF() * (1.0 - k) + b.redF() * k,
                            a.greenF() * (1.0 - k) + b.greenF() * k,
                            a.blueF() * (1.0 - k) + b.blueF() * k);
}

QString greetingForCurrentHour()
{
    const int h = QTime::currentTime().hour();
    if (h >= 5 && h < 12) {
        return QStringLiteral("Good morning");
    }
    if (h >= 12 && h < 19) {
        return QStringLiteral("Good afternoon");
    }
    return QStringLiteral("Good evening");
}

QIcon makeStarIcon(const QColor &color, bool filled)
{
    QIcon ic;
    QPixmap pm(32, 32);
    pm.setDevicePixelRatio(2.0);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    QPainterPath star;
    constexpr qreal cx = 8.0, cy = 8.2, rOut = 6.2, rIn = 2.7;
    for (int i = 0; i < 10; ++i) {
        const qreal angle = (-90.0 + i * 36.0) * 3.14159265358979323846 / 180.0;
        const qreal r = (i % 2 == 0) ? rOut : rIn;
        const QPointF pt(cx + r * std::cos(angle), cy + r * std::sin(angle));
        if (i == 0) {
            star.moveTo(pt);
        } else {
            star.lineTo(pt);
        }
    }
    star.closeSubpath();

    if (filled) {
        p.setPen(QPen(color, 1.1));
        p.setBrush(color);
    } else {
        p.setPen(QPen(color, 1.25));
        p.setBrush(Qt::NoBrush);
    }
    p.drawPath(star);
    ic.addPixmap(pm);
    return ic;
}

QIcon makeShieldIcon(const QColor &color)
{
    QIcon ic;
    QPixmap pm(32, 32);
    pm.setDevicePixelRatio(2.0);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    QPainterPath shield;
    shield.moveTo(8.0, 1.6);
    shield.lineTo(13.6, 3.8);
    shield.lineTo(13.6, 8.2);
    shield.quadTo(13.6, 12.6, 8.0, 14.6);
    shield.quadTo(2.4, 12.6, 2.4, 8.2);
    shield.lineTo(2.4, 3.8);
    shield.closeSubpath();

    QColor fill = color;
    fill.setAlpha(42);
    p.setPen(QPen(color, 1.3));
    p.setBrush(fill);
    p.drawPath(shield);

    // Checkmark inside
    QPainterPath chk;
    chk.moveTo(5.3, 8.1);
    chk.lineTo(7.2, 10.0);
    chk.lineTo(10.8, 6.1);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(color, 1.45, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPath(chk);
    ic.addPixmap(pm);
    return ic;
}

void clearLayout(QLayout *layout)
{
    if (!layout) {
        return;
    }
    while (QLayoutItem *item = layout->takeAt(0)) {
        if (QWidget *w = item->widget()) {
            w->deleteLater();
        }
        if (QLayout *child = item->layout()) {
            clearLayout(child);
            delete child;
        }
        delete item;
    }
}

class ClickableRowFrame : public QFrame {
    Q_OBJECT
public:
    explicit ClickableRowFrame(QWidget *parent = nullptr)
        : QFrame(parent)
    {
        setCursor(Qt::PointingHandCursor);
    }
Q_SIGNALS:
    void clicked();

protected:
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && rect().contains(event->pos())) {
            Q_EMIT clicked();
        }
        QFrame::mouseReleaseEvent(event);
    }
};

} // namespace

WelcomeDashboardWidget::WelcomeDashboardWidget(CodingTracker *tracker,
                                               const WelcomeSettings &settings,
                                               QWidget *parent)
    : QWidget(parent)
    , m_tracker(tracker)
    , m_settings(settings)
{
    setObjectName(QStringLiteral("KateWelcomeDashboard"));
    setWindowTitle(QStringLiteral("Welcome"));
    setWindowIcon(QIcon::fromTheme(QStringLiteral("kate")));
    setAutoFillBackground(true);

    setupUi();

    m_toastTimer.setSingleShot(true);
    m_toastTimer.setInterval(3600);
    connect(&m_toastTimer, &QTimer::timeout, this, [this]() {
        if (m_toastLbl) {
            m_toastLbl->clear();
            m_toastLbl->setVisible(false);
        }
    });

    m_notesSaveTimer.setSingleShot(true);
    m_notesSaveTimer.setInterval(500);
    connect(&m_notesSaveTimer, &QTimer::timeout, this, [this]() {
        if (m_notesEdit) {
            WelcomeStorage::saveNotes(m_notesEdit->toPlainText());
            if (m_notesSavedLbl) {
                m_notesSavedLbl->setText(QStringLiteral("Saved locally"));
            }
        }
    });

    connect(&m_envCollector, &EnvStatusCollector::projectBadgesReady, this, [this](const QHash<QString, ProjectGitBadge> &badges) {
        m_projectBadges = badges;
        rebuildProjectsList();
    });
    connect(&m_envCollector, &EnvStatusCollector::localEnvStatusReady, this, [this](const LocalEnvStatus &st) {
        m_envStatus = st;
        updateEnvPills();
    });
    connect(&m_newsFetcher, &NewsFeedFetcher::newsReady, this, [this](const QList<NewsItem> &items, bool) {
        m_newsItems = items;
        if (m_newsStatusLbl) {
            m_newsStatusLbl->setText(QStringLiteral("Read-only RSS"));
        }
        rebuildNewsGrid();
    });
    connect(&m_newsFetcher, &NewsFeedFetcher::fetchStateChanged, this, [this](bool fetching) {
        if (m_newsRefreshBtn) {
            m_newsRefreshBtn->setEnabled(!fetching);
        }
        if (m_newsStatusLbl && fetching && m_newsItems.isEmpty()) {
            m_newsStatusLbl->setText(QStringLiteral("Loading feeds…"));
        }
    });
    connect(&m_newsFetcher, &NewsFeedFetcher::fetchError, this, [this](const QString &msg) {
        if (m_newsStatusLbl) {
            m_newsStatusLbl->setText(QStringLiteral("Offline"));
        }
        if (m_newsItems.isEmpty()) {
            rebuildNewsGrid();
        }
        Q_UNUSED(msg);
    });

    if (m_tracker) {
        connect(m_tracker, &CodingTracker::statsUpdated, this, &WelcomeDashboardWidget::refreshActivityOnly);
    }

    applyNativeTheme();
    applySettings(settings);
}

WelcomeDashboardWidget::~WelcomeDashboardWidget()
{
    if (m_notesSaveTimer.isActive() && m_notesEdit) {
        m_notesSaveTimer.stop();
        WelcomeStorage::saveNotes(m_notesEdit->toPlainText());
    }
}

void WelcomeDashboardWidget::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    updateResponsiveLayout();
    refreshAll();
}

void WelcomeDashboardWidget::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (!m_applyingTheme && event
        && (event->type() == QEvent::ApplicationPaletteChange || event->type() == QEvent::FontChange)) {
        QTimer::singleShot(0, this, &WelcomeDashboardWidget::applyNativeTheme);
    }
}

void WelcomeDashboardWidget::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    updateResponsiveLayout();
}

void WelcomeDashboardWidget::updateResponsiveLayout()
{
    const int availW = m_scrollArea ? m_scrollArea->viewport()->width() : width();
    const bool wantCompact = (availW > 0 && availW < 920);
    if (m_quickGrid && !m_quickButtons.isEmpty()
        && (wantCompact != m_compactQuick || m_quickGrid->count() != m_quickButtons.size())) {
        m_compactQuick = wantCompact;
        while (QLayoutItem *it = m_quickGrid->takeAt(0)) {
            delete it;
        }
        const int cols = wantCompact ? 3 : 6;
        for (int i = 0; i < m_quickButtons.size(); ++i) {
            m_quickGrid->addWidget(m_quickButtons.at(i), i / cols, i % cols);
        }
    }

    const bool wantTwoColNews = (availW <= 0 || availW >= 880);
    if (wantTwoColNews != m_newsTwoCol) {
        m_newsTwoCol = wantTwoColNews;
        rebuildNewsGrid();
    }
}

void WelcomeDashboardWidget::setupUi()
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    m_scrollArea = new QScrollArea(this);
    m_scrollArea->setObjectName(QStringLiteral("WelcomeScroll"));
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    m_scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    auto *scrollHost = new QWidget(m_scrollArea);
    scrollHost->setObjectName(QStringLiteral("WelcomeScrollHost"));
    auto *hostLayout = new QVBoxLayout(scrollHost);
    hostLayout->setContentsMargins(18, 16, 18, 20);
    hostLayout->setSpacing(0);

    m_content = new QWidget(scrollHost);
    m_content->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_content->setMinimumWidth(0);
    auto *mainCol = new QVBoxLayout(m_content);
    mainCol->setContentsMargins(0, 0, 0, 0);
    mainCol->setSpacing(12);

    // ── 1. Hero Header + Privacy Badge + Local Environment Status Pills ──────
    auto *heroRow = new QHBoxLayout();
    heroRow->setSpacing(12);

    auto *logoLbl = new QLabel(m_content);
    QIcon kateIcon = QIcon::fromTheme(QStringLiteral("kate"));
    if (kateIcon.isNull()) {
        kateIcon = QIcon::fromTheme(QStringLiteral("accessories-text-editor"));
    }
    logoLbl->setPixmap(kateIcon.pixmap(44, 44));
    logoLbl->setFixedSize(46, 46);
    heroRow->addWidget(logoLbl, 0, Qt::AlignVCenter);

    auto *titleBox = new QVBoxLayout();
    titleBox->setSpacing(2);
    m_greetingLbl = new QLabel(QStringLiteral("Welcome to Kate"), m_content);
    m_greetingLbl->setObjectName(QStringLiteral("WelcomeTitle"));
    QFont tf = font();
    if (tf.pointSizeF() > 2.0) {
        tf.setPointSizeF(tf.pointSizeF() * 1.55);
    }
    tf.setBold(true);
    m_greetingLbl->setFont(tf);
    titleBox->addWidget(m_greetingLbl);

    auto *subRow = new QHBoxLayout();
    subRow->setSpacing(8);
    auto *subLbl = new QLabel(QStringLiteral("Kate — Fast Native IDE"), m_content);
    subLbl->setObjectName(QStringLiteral("WelcomeSubtitle"));
    subRow->addWidget(subLbl);

    auto *privacyBtn = new QToolButton(m_content);
    privacyBtn->setObjectName(QStringLiteral("WelcomePrivacyBadge"));
    privacyBtn->setIcon(makeShieldIcon(QColor(QStringLiteral("#34d399"))));
    privacyBtn->setIconSize(QSize(13, 13));
    privacyBtn->setText(QStringLiteral("100% Local Stats · Zero Telemetry"));
    privacyBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    privacyBtn->setToolTip(QStringLiteral("All coding time, project history, pins, and notes are stored strictly on your disk (~/.config/kate-plugins/). Zero telemetry — the optional News card only reads public RSS feeds."));
    privacyBtn->setCursor(Qt::PointingHandCursor);
    connect(privacyBtn, &QToolButton::clicked, this, &WelcomeDashboardWidget::openSettingsRequested);
    subRow->addWidget(privacyBtn);
    subRow->addStretch(1);
    titleBox->addLayout(subRow);
    heroRow->addLayout(titleBox, 1);

    // Local environment status strip (Copilot + Containers)
    m_envStrip = new QWidget(m_content);
    auto *envLay = new QHBoxLayout(m_envStrip);
    envLay->setContentsMargins(0, 0, 0, 0);
    envLay->setSpacing(6);

    m_copilotPill = new QToolButton(m_envStrip);
    m_copilotPill->setObjectName(QStringLiteral("WelcomeEnvPill"));
    m_copilotPill->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_copilotPill->setCursor(Qt::PointingHandCursor);
    m_copilotPill->setText(QStringLiteral("○ Copilot"));
    m_copilotPill->setToolTip(QStringLiteral("Local Kate Copilot status — click to open Copilot panel"));
    connect(m_copilotPill, &QToolButton::clicked, this, &WelcomeDashboardWidget::openCopilotPanelRequested);
    envLay->addWidget(m_copilotPill);

    m_containersPill = new QToolButton(m_envStrip);
    m_containersPill->setObjectName(QStringLiteral("WelcomeEnvPill"));
    m_containersPill->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_containersPill->setCursor(Qt::PointingHandCursor);
    m_containersPill->setText(QStringLiteral("○ Containers"));
    m_containersPill->setToolTip(QStringLiteral("Local Podman/Docker socket status — click to open Containers panel"));
    connect(m_containersPill, &QToolButton::clicked, this, &WelcomeDashboardWidget::openContainersPanelRequested);
    envLay->addWidget(m_containersPill);

    auto *cfgBtn = new QToolButton(m_envStrip);
    cfgBtn->setObjectName(QStringLiteral("WelcomeIconBtn"));
    cfgBtn->setIcon(QIcon::fromTheme(QStringLiteral("configure")));
    cfgBtn->setToolTip(QStringLiteral("Configure Kate Welcome Dashboard"));
    cfgBtn->setCursor(Qt::PointingHandCursor);
    connect(cfgBtn, &QToolButton::clicked, this, &WelcomeDashboardWidget::openSettingsRequested);
    envLay->addWidget(cfgBtn);

    heroRow->addWidget(m_envStrip, 0, Qt::AlignVCenter);
    mainCol->addLayout(heroRow);

    // Toast notification banner
    m_toastLbl = new QLabel(m_content);
    m_toastLbl->setObjectName(QStringLiteral("WelcomeToast"));
    m_toastLbl->setWordWrap(true);
    m_toastLbl->setVisible(false);
    mainCol->addWidget(m_toastLbl);

    // ── 2. Quick Start Action Strip (responsive 1x6 wide / 2x3 compact) ──────
    m_quickGrid = new QGridLayout();
    m_quickGrid->setHorizontalSpacing(8);
    m_quickGrid->setVerticalSpacing(6);
    auto makeQuickBtn = [this](const QString &icon, const QString &fallback, const QString &text, const QString &tip) {
        auto *b = new QToolButton(m_content);
        b->setObjectName(QStringLiteral("WelcomeQuickBtn"));
        QIcon ic = QIcon::fromTheme(icon);
        if (ic.isNull()) {
            ic = QIcon::fromTheme(fallback);
        }
        b->setIcon(ic);
        b->setIconSize(QSize(15, 15));
        b->setText(text);
        b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        b->setToolTip(tip);
        b->setCursor(Qt::PointingHandCursor);
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        b->setMinimumHeight(32);
        return b;
    };

    auto *btnNew = makeQuickBtn(QStringLiteral("document-new"), QStringLiteral("list-add"), QStringLiteral("New File"), QStringLiteral("Create a new empty file"));
    connect(btnNew, &QToolButton::clicked, this, &WelcomeDashboardWidget::newFileRequested);

    auto *btnNb = makeQuickBtn(QStringLiteral("text-x-python"), QStringLiteral("document-new"), QStringLiteral("New Notebook"), QStringLiteral("Create a new Jupyter Notebook (.ipynb)"));
    connect(btnNb, &QToolButton::clicked, this, &WelcomeDashboardWidget::newNotebookRequested);

    auto *btnOpenFile = makeQuickBtn(QStringLiteral("document-open"), QStringLiteral("folder-open"), QStringLiteral("Open File…"), QStringLiteral("Open an existing file"));
    connect(btnOpenFile, &QToolButton::clicked, this, &WelcomeDashboardWidget::openFileRequested);

    auto *btnOpenFolder = makeQuickBtn(QStringLiteral("folder-open"), QStringLiteral("folder"), QStringLiteral("Open Folder…"), QStringLiteral("Open a project folder in File Explorer & GitStudio"));
    connect(btnOpenFolder, &QToolButton::clicked, this, &WelcomeDashboardWidget::openFolderDialogRequested);

    auto *btnClone = makeQuickBtn(QStringLiteral("vcs-branch"), QStringLiteral("download"), QStringLiteral("Clone Repo…"), QStringLiteral("Clone a Git repository locally and open it"));
    connect(btnClone, &QToolButton::clicked, this, &WelcomeDashboardWidget::openCloneRepoDialog);

    auto *btnSessions = makeQuickBtn(QStringLiteral("document-open-recent"), QStringLiteral("view-list-details"), QStringLiteral("Sessions…"), QStringLiteral("Manage Kate sessions"));
    connect(btnSessions, &QToolButton::clicked, this, &WelcomeDashboardWidget::manageSessionsRequested);

    m_quickButtons = {btnNew, btnNb, btnOpenFile, btnOpenFolder, btnClone, btnSessions};
    for (int i = 0; i < m_quickButtons.size(); ++i) {
        m_quickGrid->addWidget(m_quickButtons.at(i), 0, i);
    }

    mainCol->addLayout(m_quickGrid);

    // ── 3. Main 2-Column Responsive Dashboard Grid ───────────────────────────
    auto *grid = new QHBoxLayout();
    grid->setSpacing(14);

    // Left column (60%): Top Projects + Recent Files
    auto *leftCol = new QVBoxLayout();
    leftCol->setSpacing(14);

    // Card A: Top Projects / Folders
    auto *projCard = new QFrame(m_content);
    projCard->setObjectName(QStringLiteral("WelcomeCard"));
    auto *projCardLay = new QVBoxLayout(projCard);
    projCardLay->setContentsMargins(14, 12, 14, 12);
    projCardLay->setSpacing(8);

    auto *projHdr = new QHBoxLayout();
    auto *projTitle = new QLabel(QStringLiteral("Top Projects & Folders"), projCard);
    projTitle->setObjectName(QStringLiteral("WelcomeCardTitle"));
    QFont cardTitleFont = font();
    cardTitleFont.setBold(true);
    projTitle->setFont(cardTitleFont);
    projHdr->addWidget(projTitle);

    m_projectsCountLbl = new QLabel(projCard);
    m_projectsCountLbl->setObjectName(QStringLiteral("WelcomeCountPill"));
    projHdr->addWidget(m_projectsCountLbl);
    projHdr->addStretch(1);

    auto *addFolderBtn = new QToolButton(projCard);
    addFolderBtn->setObjectName(QStringLiteral("WelcomeSmallBtn"));
    addFolderBtn->setIcon(QIcon::fromTheme(QStringLiteral("list-add")));
    addFolderBtn->setText(QStringLiteral("Add Folder"));
    addFolderBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    addFolderBtn->setCursor(Qt::PointingHandCursor);
    connect(addFolderBtn, &QToolButton::clicked, this, &WelcomeDashboardWidget::openFolderDialogRequested);
    projHdr->addWidget(addFolderBtn);
    projCardLay->addLayout(projHdr);

    m_projectsLayout = new QVBoxLayout();
    m_projectsLayout->setSpacing(5);
    projCardLay->addLayout(m_projectsLayout);
    leftCol->addWidget(projCard);

    // Card B: Recent Files
    auto *recentCard = new QFrame(m_content);
    recentCard->setObjectName(QStringLiteral("WelcomeCard"));
    auto *recentCardLay = new QVBoxLayout(recentCard);
    recentCardLay->setContentsMargins(14, 12, 14, 12);
    recentCardLay->setSpacing(8);

    auto *recHdr = new QHBoxLayout();
    auto *recTitle = new QLabel(QStringLiteral("Recent Files"), recentCard);
    recTitle->setObjectName(QStringLiteral("WelcomeCardTitle"));
    recTitle->setFont(cardTitleFont);
    recHdr->addWidget(recTitle);
    recHdr->addStretch(1);

    m_recentFilter = new QLineEdit(recentCard);
    m_recentFilter->setObjectName(QStringLiteral("WelcomeFilterEdit"));
    m_recentFilter->setPlaceholderText(QStringLiteral("Filter recent files…"));
    m_recentFilter->setClearButtonEnabled(true);
    m_recentFilter->setMaximumWidth(230);
    connect(m_recentFilter, &QLineEdit::textChanged, this, [this]() { rebuildRecentFilesList(); });
    recHdr->addWidget(m_recentFilter);
    recentCardLay->addLayout(recHdr);

    m_recentLayout = new QVBoxLayout();
    m_recentLayout->setSpacing(3);
    recentCardLay->addLayout(m_recentLayout);
    leftCol->addWidget(recentCard, 1);

    grid->addLayout(leftCol, 3);

    // Right column (40%): Coding Activity + Quick Notes + Sessions/Shortcuts
    auto *rightCol = new QVBoxLayout();
    rightCol->setSpacing(14);

    // Card C: Local Coding Activity
    m_activityCard = new QFrame(m_content);
    m_activityCard->setObjectName(QStringLiteral("WelcomeCard"));
    auto *actLay = new QVBoxLayout(m_activityCard);
    actLay->setContentsMargins(14, 12, 14, 12);
    actLay->setSpacing(10);

    auto *actHdr = new QHBoxLayout();
    auto *actTitle = new QLabel(QStringLiteral("Editor Activity"), m_activityCard);
    actTitle->setObjectName(QStringLiteral("WelcomeCardTitle"));
    actTitle->setFont(cardTitleFont);
    actHdr->addWidget(actTitle);

    auto *localPill = new QLabel(QStringLiteral("Local"), m_activityCard);
    localPill->setObjectName(QStringLiteral("WelcomeLocalPill"));
    actHdr->addWidget(localPill);
    actHdr->addStretch(1);

    auto *resetStatsBtn = new QToolButton(m_activityCard);
    resetStatsBtn->setObjectName(QStringLiteral("WelcomeIconBtn"));
    resetStatsBtn->setIcon(QIcon::fromTheme(QStringLiteral("edit-clear")));
    resetStatsBtn->setToolTip(QStringLiteral("Reset local coding time statistics"));
    resetStatsBtn->setCursor(Qt::PointingHandCursor);
    connect(resetStatsBtn, &QToolButton::clicked, this, [this]() {
        if (!m_tracker) {
            return;
        }
        if (QMessageBox::question(this,
                                  QStringLiteral("Reset Local Activity"),
                                  QStringLiteral("Reset all locally recorded coding time and language stats?"))
            == QMessageBox::Yes) {
            m_tracker->resetCodingTime();
            refreshActivityOnly();
            showToast(QStringLiteral("Local activity statistics cleared"));
        }
    });
    actHdr->addWidget(resetStatsBtn);
    actLay->addLayout(actHdr);

    // KPI Trio: Today | Last 7 Days | Session
    auto *kpiRow = new QHBoxLayout();
    kpiRow->setSpacing(8);
    auto makeKpiTile = [this](const QString &caption, QLabel **valOut) {
        auto *tile = new QFrame(m_activityCard);
        tile->setObjectName(QStringLiteral("WelcomeKpiTile"));
        auto *tl = new QVBoxLayout(tile);
        tl->setContentsMargins(10, 7, 10, 7);
        tl->setSpacing(1);
        auto *val = new QLabel(QStringLiteral("0m"), tile);
        val->setObjectName(QStringLiteral("WelcomeKpiValue"));
        QFont vf = font();
        if (vf.pointSizeF() > 2.0) {
            vf.setPointSizeF(vf.pointSizeF() * 1.25);
        }
        vf.setBold(true);
        val->setFont(vf);
        auto *cap = new QLabel(caption, tile);
        cap->setObjectName(QStringLiteral("WelcomeKpiCaption"));
        tl->addWidget(val);
        tl->addWidget(cap);
        *valOut = val;
        return tile;
    };
    kpiRow->addWidget(makeKpiTile(QStringLiteral("Today"), &m_todayValLbl), 1);
    kpiRow->addWidget(makeKpiTile(QStringLiteral("7 Days"), &m_weekValLbl), 1);
    kpiRow->addWidget(makeKpiTile(QStringLiteral("Session"), &m_sessionValLbl), 1);
    actLay->addLayout(kpiRow);

    m_chart = new ActivityChartWidget(m_activityCard);
    actLay->addWidget(m_chart);

    m_activityFooterLbl = new QLabel(m_activityCard);
    m_activityFooterLbl->setObjectName(QStringLiteral("WelcomeMutedFooter"));
    m_activityFooterLbl->setWordWrap(true);
    actLay->addWidget(m_activityFooterLbl);

    rightCol->addWidget(m_activityCard);

    // Card D: Quick Notes (Scratchpad)
    m_notesCard = new QFrame(m_content);
    m_notesCard->setObjectName(QStringLiteral("WelcomeCard"));
    auto *notesLay = new QVBoxLayout(m_notesCard);
    notesLay->setContentsMargins(14, 12, 14, 12);
    notesLay->setSpacing(6);

    auto *notesHdr = new QHBoxLayout();
    auto *notesTitle = new QLabel(QStringLiteral("Quick Notes"), m_notesCard);
    notesTitle->setObjectName(QStringLiteral("WelcomeCardTitle"));
    notesTitle->setFont(cardTitleFont);
    notesHdr->addWidget(notesTitle);
    notesHdr->addStretch(1);

    m_notesSavedLbl = new QLabel(QStringLiteral("Saved locally"), m_notesCard);
    m_notesSavedLbl->setObjectName(QStringLiteral("WelcomeMutedFooter"));
    notesHdr->addWidget(m_notesSavedLbl);
    notesLay->addLayout(notesHdr);

    m_notesEdit = new QPlainTextEdit(m_notesCard);
    m_notesEdit->setObjectName(QStringLiteral("WelcomeNotesEdit"));
    m_notesEdit->setPlaceholderText(QStringLiteral("Today's focus, quick tasks, commands… (auto-saved locally)"));
    m_notesEdit->setMinimumHeight(96);
    m_notesEdit->setMaximumHeight(140);
    connect(m_notesEdit, &QPlainTextEdit::textChanged, this, [this]() {
        if (m_loadingNotes) {
            return;
        }
        if (m_notesSavedLbl) {
            m_notesSavedLbl->setText(QStringLiteral("Saving…"));
        }
        m_notesSaveTimer.start();
    });
    notesLay->addWidget(m_notesEdit);
    rightCol->addWidget(m_notesCard);

    // Card E: Saved Sessions & Quick Shortcuts
    auto *sessCard = new QFrame(m_content);
    sessCard->setObjectName(QStringLiteral("WelcomeCard"));
    auto *sessLay = new QVBoxLayout(sessCard);
    sessLay->setContentsMargins(14, 12, 14, 12);
    sessLay->setSpacing(8);

    auto *sessHdr = new QHBoxLayout();
    auto *sessTitle = new QLabel(QStringLiteral("Sessions & Shortcuts"), sessCard);
    sessTitle->setObjectName(QStringLiteral("WelcomeCardTitle"));
    sessTitle->setFont(cardTitleFont);
    sessHdr->addWidget(sessTitle);
    sessHdr->addStretch(1);
    auto *manageBtn = new QToolButton(sessCard);
    manageBtn->setObjectName(QStringLiteral("WelcomeSmallBtn"));
    manageBtn->setText(QStringLiteral("Manage…"));
    manageBtn->setCursor(Qt::PointingHandCursor);
    connect(manageBtn, &QToolButton::clicked, this, &WelcomeDashboardWidget::manageSessionsRequested);
    sessHdr->addWidget(manageBtn);
    sessLay->addLayout(sessHdr);

    m_sessionsLayout = new QVBoxLayout();
    m_sessionsLayout->setSpacing(4);
    sessLay->addLayout(m_sessionsLayout);

    // Compact keyboard shortcut chips
    auto *scGrid = new QGridLayout();
    scGrid->setHorizontalSpacing(10);
    scGrid->setVerticalSpacing(5);
    const QList<QPair<QString, QString>> shortcuts = {
        {QStringLiteral("Alt+Shift+G"), QStringLiteral("Kate GitStudio")},
        {QStringLiteral("Alt+Shift+D"), QStringLiteral("Containers")},
        {QStringLiteral("Ctrl+Alt+I"), QStringLiteral("AI Inline Edit")},
        {QStringLiteral("Alt+Shift+H"), QStringLiteral("Welcome Dashboard")},
    };
    for (int i = 0; i < shortcuts.size(); ++i) {
        auto *row = new QHBoxLayout();
        row->setSpacing(6);
        auto *keyLbl = new QLabel(shortcuts.at(i).first, sessCard);
        keyLbl->setObjectName(QStringLiteral("WelcomeKeyCap"));
        auto *descLbl = new QLabel(shortcuts.at(i).second, sessCard);
        descLbl->setObjectName(QStringLiteral("WelcomeMutedFooter"));
        row->addWidget(keyLbl);
        row->addWidget(descLbl, 1);
        scGrid->addLayout(row, i / 2, i % 2);
    }
    sessLay->addLayout(scGrid);
    rightCol->addWidget(sessCard);
    rightCol->addStretch(1);

    grid->addLayout(rightCol, 2);
    mainCol->addLayout(grid, 1);

    // ── 4. AI & Programming News Card (Full-width responsive 2-col RSS feed) ──
    m_newsCard = new QFrame(m_content);
    m_newsCard->setObjectName(QStringLiteral("WelcomeCard"));
    auto *newsCardLay = new QVBoxLayout(m_newsCard);
    newsCardLay->setContentsMargins(14, 12, 14, 12);
    newsCardLay->setSpacing(8);

    auto *newsHdr = new QHBoxLayout();
    newsHdr->setSpacing(6);
    auto *newsTitle = new QLabel(QStringLiteral("AI & Dev News"), m_newsCard);
    newsTitle->setObjectName(QStringLiteral("WelcomeCardTitle"));
    newsTitle->setFont(cardTitleFont);
    newsHdr->addWidget(newsTitle);

    auto makeNewsFilterBtn = [this](const QString &label, const QString &filterKey) {
        auto *b = new QToolButton(m_newsCard);
        b->setObjectName(QStringLiteral("WelcomeNewsFilterBtn"));
        b->setText(label);
        b->setCheckable(true);
        b->setChecked(m_newsFilter == filterKey);
        b->setCursor(Qt::PointingHandCursor);
        connect(b, &QToolButton::clicked, this, [this, filterKey]() {
            m_newsFilter = filterKey;
            if (m_newsAllBtn) {
                m_newsAllBtn->setChecked(filterKey == QLatin1String("All"));
            }
            if (m_newsAiBtn) {
                m_newsAiBtn->setChecked(filterKey == QLatin1String("AI"));
            }
            if (m_newsDevBtn) {
                m_newsDevBtn->setChecked(filterKey == QLatin1String("Dev"));
            }
            rebuildNewsGrid();
        });
        return b;
    };

    m_newsAllBtn = makeNewsFilterBtn(QStringLiteral("All"), QStringLiteral("All"));
    m_newsAiBtn = makeNewsFilterBtn(QStringLiteral("AI"), QStringLiteral("AI"));
    m_newsDevBtn = makeNewsFilterBtn(QStringLiteral("Dev"), QStringLiteral("Dev"));
    newsHdr->addWidget(m_newsAllBtn);
    newsHdr->addWidget(m_newsAiBtn);
    newsHdr->addWidget(m_newsDevBtn);
    newsHdr->addStretch(1);

    m_newsStatusLbl = new QLabel(QStringLiteral("Read-only RSS"), m_newsCard);
    m_newsStatusLbl->setObjectName(QStringLiteral("WelcomeMutedFooter"));
    newsHdr->addWidget(m_newsStatusLbl);

    m_newsRefreshBtn = new QToolButton(m_newsCard);
    m_newsRefreshBtn->setObjectName(QStringLiteral("WelcomeIconBtn"));
    m_newsRefreshBtn->setIcon(QIcon::fromTheme(QStringLiteral("view-refresh")));
    m_newsRefreshBtn->setToolTip(QStringLiteral("Refresh AI & Dev RSS feeds"));
    m_newsRefreshBtn->setCursor(Qt::PointingHandCursor);
    connect(m_newsRefreshBtn, &QToolButton::clicked, this, [this]() {
        m_newsFetcher.loadCachedOrFetch(true);
    });
    newsHdr->addWidget(m_newsRefreshBtn);
    newsCardLay->addLayout(newsHdr);

    m_newsGrid = new QGridLayout();
    m_newsGrid->setHorizontalSpacing(14);
    m_newsGrid->setVerticalSpacing(4);
    newsCardLay->addLayout(m_newsGrid);

    mainCol->addWidget(m_newsCard);

    hostLayout->addWidget(m_content, 1);
    m_scrollArea->setWidget(scrollHost);
    outer->addWidget(m_scrollArea);
}

void WelcomeDashboardWidget::applySettings(const WelcomeSettings &settings)
{
    m_settings = settings;
    if (m_envStrip) {
        m_copilotPill->setVisible(m_settings.showEnvStatus);
        m_containersPill->setVisible(m_settings.showEnvStatus);
    }
    if (m_notesCard) {
        m_notesCard->setVisible(m_settings.showQuickNotes);
    }
    if (m_newsCard) {
        m_newsCard->setVisible(m_settings.showNewsFeed);
    }
    if (m_activityFooterLbl) {
        if (m_settings.trackCodingTime) {
            m_activityFooterLbl->setText(
                QStringLiteral("Auto-pauses after %1m idle · Stored strictly locally (~/.config/kate-plugins/)")
                    .arg(m_settings.idleTimeoutMinutes));
        } else {
            m_activityFooterLbl->setText(QStringLiteral("Time tracking paused in settings (100% local)"));
        }
    }
    refreshAll();
}

void WelcomeDashboardWidget::refreshAll()
{
    if (m_greetingLbl) {
        m_greetingLbl->setText(QStringLiteral("%1 — Welcome to Kate").arg(greetingForCurrentHour()));
    }

    if (m_tracker) {
        m_cachedRecent = WelcomeStorage::loadMergedRecentFiles(m_tracker->stats(), 20);
    }

    rebuildProjectsList();
    rebuildRecentFilesList();
    rebuildSessionsRow();
    refreshActivityOnly();

    // Load local scratchpad notes if not currently being edited
    if (m_notesEdit && !m_notesEdit->hasFocus() && !m_notesSaveTimer.isActive()) {
        m_loadingNotes = true;
        m_notesEdit->setPlainText(WelcomeStorage::loadNotes());
        m_loadingNotes = false;
    }

    // Async probes: Git branch/dirty badges for displayed top projects + local env status
    if (m_tracker) {
        const auto top = WelcomeStorage::topProjects(m_tracker->stats(), m_settings.topProjectsCount);
        QStringList paths;
        paths.reserve(top.size());
        for (const ProjectEntry &p : top) {
            paths.append(p.path);
        }
        if (!paths.isEmpty()) {
            m_envCollector.refreshProjectBadges(paths);
        }
    }
    if (m_settings.showEnvStatus) {
        m_envCollector.refreshLocalEnvStatus();
    }
    if (m_settings.showNewsFeed) {
        m_newsFetcher.loadCachedOrFetch(false);
    }
}

void WelcomeDashboardWidget::refreshActivityOnly()
{
    if (!m_tracker) {
        return;
    }
    if (m_todayValLbl) {
        m_todayValLbl->setText(WelcomeStorage::formatDuration(m_tracker->todaySeconds()));
    }
    if (m_weekValLbl) {
        m_weekValLbl->setText(WelcomeStorage::formatDuration(m_tracker->last7DaysSeconds()));
    }
    if (m_sessionValLbl) {
        m_sessionValLbl->setText(WelcomeStorage::formatDuration(m_tracker->sessionSeconds()));
    }
    if (m_chart) {
        const auto days = WelcomeStorage::lastNDaysActivity(m_tracker->stats(), 7);
        const auto langs = WelcomeStorage::topLanguages(m_tracker->stats(), 5);
        m_chart->setData(days, langs);
    }
}

void WelcomeDashboardWidget::rebuildProjectsList()
{
    clearLayout(m_projectsLayout);
    if (!m_tracker) {
        return;
    }

    const QList<ProjectEntry> top = WelcomeStorage::topProjects(m_tracker->stats(), m_settings.topProjectsCount);
    if (m_projectsCountLbl) {
        m_projectsCountLbl->setText(QStringLiteral("Top %1").arg(top.size()));
        m_projectsCountLbl->setVisible(!top.isEmpty());
    }

    if (top.isEmpty()) {
        auto *empty = new QLabel(QStringLiteral("No projects tracked yet. Click \"Open Folder…\" or \"Add Folder\" to get started."), m_content);
        empty->setObjectName(QStringLiteral("WelcomeMutedFooter"));
        empty->setWordWrap(true);
        empty->setContentsMargins(6, 12, 6, 12);
        m_projectsLayout->addWidget(empty);
        return;
    }

    const QColor starGold(QStringLiteral("#fbbf24"));
    QColor starMuted = m_fgCol;
    starMuted.setAlpha(120);

    for (const ProjectEntry &proj : top) {
        auto *row = new ClickableRowFrame(m_content);
        row->setObjectName(QStringLiteral("WelcomeProjectRow"));
        auto *hl = new QHBoxLayout(row);
        hl->setContentsMargins(10, 8, 8, 8);
        hl->setSpacing(9);

        auto *icLbl = new QLabel(row);
        QIcon folderIc = QIcon::fromTheme(proj.pinned ? QStringLiteral("folder-favorites") : QStringLiteral("folder"));
        if (folderIc.isNull()) {
            folderIc = QIcon::fromTheme(QStringLiteral("folder"));
        }
        icLbl->setPixmap(folderIc.pixmap(20, 20));
        icLbl->setFixedSize(22, 22);
        hl->addWidget(icLbl, 0, Qt::AlignVCenter);

        auto *infoCol = new QVBoxLayout();
        infoCol->setSpacing(2);

        auto *topLine = new QHBoxLayout();
        topLine->setSpacing(6);
        auto *nameLbl = new QLabel(proj.displayName, row);
        nameLbl->setObjectName(QStringLiteral("WelcomeItemName"));
        QFont nf = font();
        nf.setBold(true);
        nameLbl->setFont(nf);
        topLine->addWidget(nameLbl);

        const ProjectGitBadge badge = m_projectBadges.value(proj.path);
        if (badge.isGitRepo && !badge.branch.isEmpty()) {
            auto *brPill = new QLabel(QStringLiteral("⎇ %1").arg(badge.branch), row);
            brPill->setObjectName(QStringLiteral("WelcomeBranchPill"));
            topLine->addWidget(brPill);
            if (badge.dirtyCount > 0) {
                auto *dirtyPill = new QLabel(QStringLiteral("● %1").arg(badge.dirtyCount), row);
                dirtyPill->setObjectName(QStringLiteral("WelcomeDirtyPill"));
                dirtyPill->setToolTip(QStringLiteral("%1 uncommitted change(s)").arg(badge.dirtyCount));
                topLine->addWidget(dirtyPill);
            }
        }
        topLine->addStretch(1);
        infoCol->addLayout(topLine);

        auto *pathLbl = new QLabel(WelcomeStorage::compactPath(proj.path), row);
        pathLbl->setObjectName(QStringLiteral("WelcomeItemPath"));
        pathLbl->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        infoCol->addWidget(pathLbl);

        hl->addLayout(infoCol, 1);

        if (proj.lastOpenedSecs > 0) {
            auto *ageLbl = new QLabel(WelcomeStorage::formatRelativeTime(proj.lastOpenedSecs), row);
            ageLbl->setObjectName(QStringLiteral("WelcomeMutedFooter"));
            hl->addWidget(ageLbl);
        }

        auto *pinBtn = new QToolButton(row);
        pinBtn->setObjectName(QStringLiteral("WelcomeRowActionBtn"));
        pinBtn->setIcon(makeStarIcon(proj.pinned ? starGold : starMuted, proj.pinned));
        pinBtn->setIconSize(QSize(14, 14));
        pinBtn->setToolTip(proj.pinned ? QStringLiteral("Unpin project") : QStringLiteral("Pin to Top Projects"));
        pinBtn->setCursor(Qt::PointingHandCursor);
        const QString pPath = proj.path;
        const bool nextPin = !proj.pinned;
        connect(pinBtn, &QToolButton::clicked, this, [this, pPath, nextPin]() {
            if (!m_tracker) {
                return;
            }
            WelcomeStorage::setProjectPinned(m_tracker->stats(), pPath, nextPin);
            WelcomeStorage::saveStats(m_tracker->stats());
            rebuildProjectsList();
        });
        hl->addWidget(pinBtn);

        auto *rmBtn = new QToolButton(row);
        rmBtn->setObjectName(QStringLiteral("WelcomeRowActionBtn"));
        rmBtn->setIcon(QIcon::fromTheme(QStringLiteral("window-close")));
        rmBtn->setIconSize(QSize(12, 12));
        rmBtn->setToolTip(QStringLiteral("Remove from Top Projects"));
        rmBtn->setCursor(Qt::PointingHandCursor);
        connect(rmBtn, &QToolButton::clicked, this, [this, pPath]() {
            if (!m_tracker) {
                return;
            }
            WelcomeStorage::removeProject(m_tracker->stats(), pPath);
            WelcomeStorage::saveStats(m_tracker->stats());
            rebuildProjectsList();
        });
        hl->addWidget(rmBtn);

        row->setToolTip(QStringLiteral("%1\nVisited %2 time(s) — click to open in File Explorer & Kate GitStudio")
                            .arg(proj.path)
                            .arg(proj.visitCount));
        connect(row, &ClickableRowFrame::clicked, this, [this, pPath]() {
            Q_EMIT openFolderPathRequested(pPath);
        });

        m_projectsLayout->addWidget(row);
    }
}

void WelcomeDashboardWidget::rebuildRecentFilesList()
{
    clearLayout(m_recentLayout);
    const QString needle = m_recentFilter ? m_recentFilter->text().trimmed() : QString();

    int shown = 0;
    for (const RecentFileEntry &f : m_cachedRecent) {
        if (!needle.isEmpty()
            && !f.fileName.contains(needle, Qt::CaseInsensitive)
            && !f.dirDisplay.contains(needle, Qt::CaseInsensitive)) {
            continue;
        }
        if (shown >= 12) {
            break;
        }

        auto *row = new ClickableRowFrame(m_content);
        row->setObjectName(QStringLiteral("WelcomeFileRow"));
        auto *hl = new QHBoxLayout(row);
        hl->setContentsMargins(8, 5, 6, 5);
        hl->setSpacing(8);

        const QMimeType mime = m_mimeDb.mimeTypeForFile(f.path, QMimeDatabase::MatchExtension);
        QIcon fileIc = QIcon::fromTheme(mime.iconName());
        if (fileIc.isNull()) {
            fileIc = QIcon::fromTheme(QStringLiteral("text-plain"));
        }
        auto *icLbl = new QLabel(row);
        icLbl->setPixmap(fileIc.pixmap(16, 16));
        icLbl->setFixedSize(18, 18);
        hl->addWidget(icLbl);

        auto *nameLbl = new QLabel(f.fileName, row);
        nameLbl->setObjectName(QStringLiteral("WelcomeItemName"));
        QFont nf = font();
        nf.setBold(true);
        nameLbl->setFont(nf);
        hl->addWidget(nameLbl);

        auto *dirLbl = new QLabel(f.dirDisplay, row);
        dirLbl->setObjectName(QStringLiteral("WelcomeItemPath"));
        dirLbl->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        hl->addWidget(dirLbl, 1);

        auto *rmBtn = new QToolButton(row);
        rmBtn->setObjectName(QStringLiteral("WelcomeRowActionBtn"));
        rmBtn->setIcon(QIcon::fromTheme(QStringLiteral("window-close")));
        rmBtn->setIconSize(QSize(11, 11));
        rmBtn->setToolTip(QStringLiteral("Hide from Recent Files"));
        rmBtn->setCursor(Qt::PointingHandCursor);
        const QString fPath = f.path;
        connect(rmBtn, &QToolButton::clicked, this, [this, fPath]() {
            if (!m_tracker) {
                return;
            }
            if (!m_tracker->stats().hiddenRecentFiles.contains(fPath)) {
                m_tracker->stats().hiddenRecentFiles.append(fPath);
                WelcomeStorage::saveStats(m_tracker->stats());
            }
            m_cachedRecent = WelcomeStorage::loadMergedRecentFiles(m_tracker->stats(), 20);
            rebuildRecentFilesList();
        });
        hl->addWidget(rmBtn);

        row->setToolTip(f.path);
        connect(row, &ClickableRowFrame::clicked, this, [this, fPath]() {
            Q_EMIT openFilePathRequested(fPath);
        });

        m_recentLayout->addWidget(row);
        ++shown;
    }

    if (shown == 0) {
        auto *empty = new QLabel(
            needle.isEmpty() ? QStringLiteral("No recent files yet.") : QStringLiteral("No recent files match \"%1\".").arg(needle),
            m_content);
        empty->setObjectName(QStringLiteral("WelcomeMutedFooter"));
        empty->setContentsMargins(6, 10, 6, 10);
        m_recentLayout->addWidget(empty);
    }
}

void WelcomeDashboardWidget::rebuildSessionsRow()
{
    clearLayout(m_sessionsLayout);
    const QList<SavedSessionEntry> sessions = WelcomeStorage::loadSavedSessions();
    if (sessions.isEmpty()) {
        auto *none = new QLabel(QStringLiteral("No saved sessions — use \"Manage…\" to save your current workspace."), m_content);
        none->setObjectName(QStringLiteral("WelcomeMutedFooter"));
        none->setWordWrap(true);
        m_sessionsLayout->addWidget(none);
        return;
    }

    auto *wrap = new QHBoxLayout();
    wrap->setSpacing(6);
    const int limit = std::min<int>(4, static_cast<int>(sessions.size()));
    for (int i = 0; i < limit; ++i) {
        const SavedSessionEntry &s = sessions.at(i);
        auto *b = new QToolButton(m_content);
        b->setObjectName(QStringLiteral("WelcomeSmallBtn"));
        b->setIcon(QIcon::fromTheme(QStringLiteral("document-open-recent")));
        b->setText(s.name);
        b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        b->setCursor(Qt::PointingHandCursor);
        const QString sName = s.name;
        connect(b, &QToolButton::clicked, this, [this, sName]() {
            Q_EMIT openSessionRequested(sName);
        });
        wrap->addWidget(b);
    }
    wrap->addStretch(1);
    m_sessionsLayout->addLayout(wrap);
}

void WelcomeDashboardWidget::rebuildNewsGrid()
{
    if (!m_newsGrid) {
        return;
    }
    clearLayout(m_newsGrid);

    QList<NewsItem> filtered;
    for (const NewsItem &it : m_newsItems) {
        if (m_newsFilter != QLatin1String("All") && it.category != m_newsFilter) {
            continue;
        }
        filtered.append(it);
    }

    if (filtered.isEmpty()) {
        auto *empty = new QLabel(
            m_newsFetcher.isFetching()
                ? QStringLiteral("Loading latest AI & programming headlines…")
                : QStringLiteral("No headlines available yet. Click refresh or check your internet connection."),
            m_newsCard);
        empty->setObjectName(QStringLiteral("WelcomeMutedFooter"));
        empty->setContentsMargins(6, 10, 6, 10);
        m_newsGrid->addWidget(empty, 0, 0);
        return;
    }

    const int cols = m_newsTwoCol ? 2 : 1;
    const int limit = std::min<int>(m_newsTwoCol ? 10 : 7, static_cast<int>(filtered.size()));

    for (int i = 0; i < limit; ++i) {
        const NewsItem &item = filtered.at(i);
        auto *row = new ClickableRowFrame(m_newsCard);
        row->setObjectName(QStringLiteral("WelcomeNewsRow"));
        auto *hl = new QHBoxLayout(row);
        hl->setContentsMargins(8, 5, 8, 5);
        hl->setSpacing(8);

        // Source / category pill
        const QString badgeText = (item.category == QLatin1String("AI") && item.source == QLatin1String("SimonW"))
            ? QStringLiteral("AI")
            : item.source;
        auto *srcPill = new QLabel(badgeText, row);
        if (item.category == QLatin1String("AI")) {
            srcPill->setObjectName(item.source == QLatin1String("HF")
                                       ? QStringLiteral("WelcomeNewsPillHf")
                                       : QStringLiteral("WelcomeNewsPillAi"));
        } else {
            srcPill->setObjectName(item.source == QLatin1String("HN")
                                       ? QStringLiteral("WelcomeNewsPillHn")
                                       : QStringLiteral("WelcomeNewsPillDev"));
        }
        srcPill->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        hl->addWidget(srcPill);

        auto *titleLbl = new QLabel(item.title, row);
        titleLbl->setObjectName(QStringLiteral("WelcomeItemName"));
        titleLbl->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        hl->addWidget(titleLbl, 1);

        if (item.publishedSecs > 0) {
            auto *ageLbl = new QLabel(WelcomeStorage::formatRelativeTime(item.publishedSecs), row);
            ageLbl->setObjectName(QStringLiteral("WelcomeMutedFooter"));
            ageLbl->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
            hl->addWidget(ageLbl);
        }

        row->setToolTip(QStringLiteral("%1\n[%2 · %3]\n%4").arg(item.title, item.source, item.category, item.url));
        const QString articleUrl = item.url;
        connect(row, &ClickableRowFrame::clicked, this, [articleUrl]() {
            QDesktopServices::openUrl(QUrl(articleUrl));
        });

        m_newsGrid->addWidget(row, i / cols, i % cols);
    }
    m_newsGrid->setColumnStretch(0, 1);
    if (cols == 2) {
        m_newsGrid->setColumnStretch(1, 1);
    }
}

void WelcomeDashboardWidget::updateEnvPills()
{
    if (m_copilotPill) {
        if (m_envStatus.copilotOnline) {
            QString model = m_envStatus.copilotModel;
            if (model.size() > 16) {
                model = model.left(15) + QStringLiteral("…");
            }
            m_copilotPill->setText(model.isEmpty() ? QStringLiteral("● Copilot")
                                                   : QStringLiteral("● %1").arg(model));
            m_copilotPill->setProperty("online", true);
            m_copilotPill->setToolTip(QStringLiteral("Kate Copilot backend online (%1 / %2) — click to open")
                                          .arg(m_envStatus.copilotProvider, m_envStatus.copilotModel));
        } else {
            m_copilotPill->setText(QStringLiteral("○ Copilot · Offline"));
            m_copilotPill->setProperty("online", false);
            m_copilotPill->setToolTip(QStringLiteral("Kate Copilot backend is not running — click to open Copilot"));
        }
        m_copilotPill->style()->unpolish(m_copilotPill);
        m_copilotPill->style()->polish(m_copilotPill);
    }

    if (m_containersPill) {
        if (m_envStatus.containersAvailable) {
            const QString eng = m_envStatus.containerEngine.isEmpty() ? QStringLiteral("Containers") : m_envStatus.containerEngine;
            m_containersPill->setText(QStringLiteral("● %1 (%2)").arg(eng).arg(m_envStatus.runningContainers));
            m_containersPill->setProperty("online", m_envStatus.runningContainers > 0);
            m_containersPill->setToolTip(QStringLiteral("Local %1 socket detected (%2 running) — click to open Containers")
                                             .arg(eng)
                                             .arg(m_envStatus.runningContainers));
        } else {
            m_containersPill->setText(QStringLiteral("○ Containers · Idle"));
            m_containersPill->setProperty("online", false);
            m_containersPill->setToolTip(QStringLiteral("No active Podman/Docker socket — click to open Containers"));
        }
        m_containersPill->style()->unpolish(m_containersPill);
        m_containersPill->style()->polish(m_containersPill);
    }
}

void WelcomeDashboardWidget::openCloneRepoDialog()
{
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Clone Git Repository"));
    dlg.setMinimumWidth(460);

    auto *lay = new QVBoxLayout(&dlg);
    auto *form = new QFormLayout();
    auto *urlEdit = new QLineEdit(&dlg);
    urlEdit->setPlaceholderText(QStringLiteral("https://github.com/user/repo.git or git@github.com:user/repo.git"));
    form->addRow(QStringLiteral("Repository URL:"), urlEdit);

    auto *destRow = new QHBoxLayout();
    auto *destEdit = new QLineEdit(QDir::homePath() + QStringLiteral("/Documents/repos"), &dlg);
    if (!QDir(destEdit->text()).exists()) {
        destEdit->setText(QDir::homePath());
    }
    auto *browseBtn = new QPushButton(QStringLiteral("Browse…"), &dlg);
    connect(browseBtn, &QPushButton::clicked, &dlg, [&]() {
        const QString picked = QFileDialog::getExistingDirectory(&dlg, QStringLiteral("Select Parent Directory"), destEdit->text());
        if (!picked.isEmpty()) {
            destEdit->setText(picked);
        }
    });
    destRow->addWidget(destEdit, 1);
    destRow->addWidget(browseBtn);
    form->addRow(QStringLiteral("Clone into folder:"), destRow);
    lay->addLayout(form);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Clone"));
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    lay->addWidget(buttons);

    if (dlg.exec() != QDialog::Accepted) {
        return;
    }

    const QString url = urlEdit->text().trimmed();
    const QString parentDir = destEdit->text().trimmed();
    if (url.isEmpty() || parentDir.isEmpty() || !QDir(parentDir).exists()) {
        showToast(QStringLiteral("Enter a valid repository URL and existing destination folder."), true);
        return;
    }

    // Derive repo directory name
    QString repoName = url;
    while (repoName.endsWith(QLatin1Char('/'))) {
        repoName.chop(1);
    }
    const int slash = std::max(repoName.lastIndexOf(QLatin1Char('/')), repoName.lastIndexOf(QLatin1Char(':')));
    if (slash >= 0) {
        repoName = repoName.mid(slash + 1);
    }
    if (repoName.endsWith(QStringLiteral(".git"), Qt::CaseInsensitive)) {
        repoName.chop(4);
    }
    if (repoName.isEmpty()) {
        repoName = QStringLiteral("cloned-repo");
    }
    const QString targetDir = QDir(parentDir).filePath(repoName);

    showToast(QStringLiteral("Cloning %1…").arg(repoName));

    auto *proc = new QProcess(this);
    proc->setWorkingDirectory(parentDir);
    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this, [this, proc, targetDir, repoName](int code, QProcess::ExitStatus st) {
        const QString err = QString::fromUtf8(proc->readAllStandardError()).trimmed();
        proc->deleteLater();
        if (st == QProcess::NormalExit && code == 0 && QDir(targetDir).exists()) {
            showToast(QStringLiteral("Cloned '%1' successfully").arg(repoName));
            Q_EMIT openFolderPathRequested(targetDir);
        } else {
            showToast(err.isEmpty() ? QStringLiteral("git clone failed (exit %1)").arg(code) : err.section(QLatin1Char('\n'), -1), true);
        }
    });
    proc->start(QStringLiteral("git"), {QStringLiteral("clone"), url, targetDir});
}

void WelcomeDashboardWidget::showToast(const QString &msg, bool isError)
{
    if (!m_toastLbl) {
        return;
    }
    m_toastLbl->setStyleSheet(isError
                                  ? QStringLiteral("background-color: rgba(239,68,68,0.20); color: #fca5a5; border: 1px solid rgba(239,68,68,0.4); border-radius: 6px; padding: 6px 10px;")
                                  : QStringLiteral("background-color: rgba(52,211,153,0.18); color: #6ee7b7; border: 1px solid rgba(52,211,153,0.35); border-radius: 6px; padding: 6px 10px;"));
    m_toastLbl->setText(msg);
    m_toastLbl->setVisible(true);
    m_toastTimer.start();
}

void WelcomeDashboardWidget::applyNativeTheme()
{
    if (m_applyingTheme) {
        return;
    }
    m_applyingTheme = true;

    const QPalette pal = QApplication::palette();
    const QColor winBg = pal.color(QPalette::Window);
    const QColor baseBg = pal.color(QPalette::Base);
    const QColor btnBg = pal.color(QPalette::Button);
    const QColor midCol = pal.color(QPalette::Mid);
    const QColor txtCol = pal.color(QPalette::WindowText);
    const QColor hiCol = pal.color(QPalette::Highlight);

    m_isDark = winBg.lightness() < 128;
    m_panelCol = winBg.isValid() ? winBg : m_panelCol;
    m_bgCol = baseBg.isValid() ? baseBg : m_bgCol;
    m_buttonCol = btnBg.isValid() ? btnBg : m_buttonCol;
    m_fgCol = txtCol.isValid() ? txtCol : m_fgCol;
    m_borderCol = midCol.isValid() ? blendColors(m_panelCol, midCol, 0.70) : blendColors(m_panelCol, m_fgCol, 0.16);
    m_accentCol = hiCol.isValid() ? hiCol : m_accentCol;

    if (m_chart) {
        m_chart->setPaletteColors(m_fgCol, m_bgCol, m_borderCol, m_accentCol, m_isDark);
    }

    applyStylesheet();
    rebuildProjectsList();
    m_applyingTheme = false;
}

void WelcomeDashboardWidget::applyStylesheet()
{
    const QColor cardBg = m_isDark ? blendColors(m_panelCol, m_bgCol, 0.45) : m_bgCol;
    const QColor tileBg = m_isDark ? blendColors(m_bgCol, m_panelCol, 0.35) : blendColors(m_panelCol, m_bgCol, 0.5);
    const QColor rowHover = m_isDark ? blendColors(cardBg, m_fgCol, 0.08) : blendColors(cardBg, m_fgCol, 0.06);
    QColor mutedFg = m_fgCol;
    mutedFg.setAlpha(155);
    const QString mutedRgba = QStringLiteral("rgba(%1,%2,%3,0.62)").arg(m_fgCol.red()).arg(m_fgCol.green()).arg(m_fgCol.blue());
    const QString scrollThumb = m_isDark ? QStringLiteral("rgba(239,240,241,0.22)") : QStringLiteral("rgba(35,38,41,0.22)");

    setStyleSheet(QStringLiteral(
                      "#KateWelcomeDashboard, #WelcomeScroll, #WelcomeScrollHost { background-color: %1; color: %2; }"
                      "#WelcomeTitle { color: %2; }"
                      "#WelcomeSubtitle, #WelcomeItemPath, #WelcomeKpiCaption, #WelcomeMutedFooter { color: %6; }"
                      "#WelcomePrivacyBadge { background-color: rgba(52,211,153,0.14); color: #34d399; border: 1px solid rgba(52,211,153,0.34); border-radius: 10px; padding: 2px 8px; font-weight: 600; }"
                      "#WelcomePrivacyBadge:hover { background-color: rgba(52,211,153,0.22); }"
                      "#WelcomeEnvPill { background-color: %3; color: %6; border: 1px solid %4; border-radius: 11px; padding: 3px 10px; font-weight: 500; }"
                      "#WelcomeEnvPill[online=\"true\"] { color: #34d399; border-color: rgba(52,211,153,0.40); background-color: rgba(52,211,153,0.10); }"
                      "#WelcomeEnvPill:hover { border-color: %5; color: %2; }"
                      "#WelcomeQuickBtn { background-color: %3; color: %2; border: 1px solid %4; border-radius: 6px; padding: 6px 10px; font-weight: 600; }"
                      "#WelcomeQuickBtn:hover { border-color: %5; background-color: rgba(%7,%8,%9,0.16); }"
                      "#WelcomeCard { background-color: %10; border: 1px solid %4; border-radius: 8px; }"
                      "#WelcomeCardTitle { color: %2; }"
                      "#WelcomeCountPill { background-color: rgba(%7,%8,%9,0.18); color: %5; border-radius: 8px; padding: 1px 7px; font-weight: 600; }"
                      "#WelcomeLocalPill { background-color: rgba(52,211,153,0.14); color: #34d399; border-radius: 8px; padding: 1px 7px; font-weight: 600; }"
                      "#WelcomeProjectRow, #WelcomeFileRow, #WelcomeNewsRow { background: transparent; border: 1px solid transparent; border-radius: 6px; }"
                      "#WelcomeProjectRow:hover, #WelcomeFileRow:hover, #WelcomeNewsRow:hover { background-color: %11; border-color: %4; }"
                      "#WelcomeNewsFilterBtn { background: transparent; color: %6; border: 1px solid transparent; border-radius: 10px; padding: 2px 9px; font-weight: 600; }"
                      "#WelcomeNewsFilterBtn:hover { color: %2; background-color: rgba(128,128,128,0.16); }"
                      "#WelcomeNewsFilterBtn:checked { color: %5; background-color: rgba(%7,%8,%9,0.20); border-color: %5; }"
                      "#WelcomeNewsPillAi { background-color: rgba(167,139,250,0.18); color: #c4b5fd; border-radius: 5px; padding: 1px 6px; font-weight: 600; }"
                      "#WelcomeNewsPillHf { background-color: rgba(245,158,11,0.18); color: #fbbf24; border-radius: 5px; padding: 1px 6px; font-weight: 600; }"
                      "#WelcomeNewsPillHn { background-color: rgba(249,115,22,0.18); color: #fb923c; border-radius: 5px; padding: 1px 6px; font-weight: 600; }"
                      "#WelcomeNewsPillDev { background-color: rgba(56,189,248,0.18); color: #38bdf8; border-radius: 5px; padding: 1px 6px; font-weight: 600; }"
                      "#WelcomeItemName { color: %2; }"
                      "#WelcomeBranchPill { background-color: rgba(%7,%8,%9,0.18); color: %5; border-radius: 6px; padding: 1px 6px; font-weight: 600; }"
                      "#WelcomeDirtyPill { background-color: rgba(251,191,36,0.18); color: #fbbf24; border-radius: 6px; padding: 1px 6px; font-weight: 600; }"
                      "#WelcomeKpiTile { background-color: %12; border: 1px solid %4; border-radius: 6px; }"
                      "#WelcomeKpiValue { color: %2; }"
                      "#WelcomeSmallBtn, #WelcomeIconBtn, #WelcomeRowActionBtn { background: transparent; color: %2; border: 1px solid transparent; border-radius: 4px; padding: 2px 6px; }"
                      "#WelcomeSmallBtn:hover, #WelcomeIconBtn:hover, #WelcomeRowActionBtn:hover { background-color: rgba(128,128,128,0.18); border-color: %4; }"
                      "#WelcomeFilterEdit { background-color: %12; color: %2; border: 1px solid %4; border-radius: 5px; padding: 3px 8px; }"
                      "#WelcomeFilterEdit:focus { border-color: %5; }"
                      "#WelcomeNotesEdit { background-color: %12; color: %2; border: 1px solid %4; border-radius: 6px; padding: 6px 8px; }"
                      "#WelcomeNotesEdit:focus { border-color: %5; }"
                      "#WelcomeKeyCap { background-color: %3; color: %2; border: 1px solid %4; border-radius: 4px; padding: 1px 6px; font-family: monospace; font-weight: 600; }"
                      "QScrollBar:vertical { background: transparent; width: 8px; margin: 2px; }"
                      "QScrollBar::handle:vertical { background: %13; border-radius: 4px; min-height: 24px; }"
                      "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }")
                      .arg(m_panelCol.name(),
                           m_fgCol.name(),
                           m_buttonCol.name(),
                           m_borderCol.name(),
                           m_accentCol.name(),
                           mutedRgba,
                           QString::number(m_accentCol.red()),
                           QString::number(m_accentCol.green()),
                           QString::number(m_accentCol.blue()),
                           cardBg.name(),
                           rowHover.name(),
                           tileBg.name(),
                           scrollThumb));
}

#include "dashboardwidget.moc"
