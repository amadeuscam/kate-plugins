#pragma once

#include "envstatuscollector.h"
#include "newsfeedfetcher.h"
#include "welcomesettings.h"
#include "welcomestorage.h"

#include <QColor>
#include <QHash>
#include <QMimeDatabase>
#include <QTimer>
#include <QWidget>

class ActivityChartWidget;
class CodingTracker;
class QFrame;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QScrollArea;
class QToolButton;
class QVBoxLayout;

class WelcomeDashboardWidget : public QWidget {
    Q_OBJECT
public:
    explicit WelcomeDashboardWidget(CodingTracker *tracker,
                                    const WelcomeSettings &settings,
                                    QWidget *parent = nullptr);
    ~WelcomeDashboardWidget() override;

    void applySettings(const WelcomeSettings &settings);
    void refreshAll();
    void refreshActivityOnly();
    void applyNativeTheme();

Q_SIGNALS:
    void newFileRequested();
    void newNotebookRequested();
    void openFileRequested();
    void openFolderDialogRequested();
    void openFolderPathRequested(const QString &dirPath);
    void openFilePathRequested(const QString &filePath);
    void manageSessionsRequested();
    void openSessionRequested(const QString &sessionName);
    void openCopilotPanelRequested();
    void openContainersPanelRequested();
    void openSettingsRequested();

protected:
    void showEvent(QShowEvent *event) override;
    void changeEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void updateResponsiveLayout();
    void setupUi();
    void rebuildProjectsList();
    void rebuildRecentFilesList();
    void rebuildSessionsRow();
    void rebuildNewsGrid();
    void updateEnvPills();
    void applyStylesheet();
    void openCloneRepoDialog();
    void showToast(const QString &msg, bool isError = false);

    CodingTracker *m_tracker = nullptr;
    WelcomeSettings m_settings;
    EnvStatusCollector m_envCollector;
    NewsFeedFetcher m_newsFetcher;
    QMimeDatabase m_mimeDb;
    QHash<QString, ProjectGitBadge> m_projectBadges;
    LocalEnvStatus m_envStatus;
    QList<NewsItem> m_newsItems;
    QString m_newsFilter = QStringLiteral("All"); // "All", "AI", "Dev"

    QScrollArea *m_scrollArea = nullptr;
    QWidget *m_content = nullptr;
    QLabel *m_greetingLbl = nullptr;
    QLabel *m_toastLbl = nullptr;
    QTimer m_toastTimer;

    // Live local status pills
    QWidget *m_envStrip = nullptr;
    QToolButton *m_copilotPill = nullptr;
    QToolButton *m_containersPill = nullptr;

    // Quick start responsive grid
    class QGridLayout *m_quickGrid = nullptr;
    QList<QToolButton *> m_quickButtons;
    bool m_compactQuick = false;

    // Top projects
    QLabel *m_projectsCountLbl = nullptr;
    QVBoxLayout *m_projectsLayout = nullptr;

    // Recent files
    QLineEdit *m_recentFilter = nullptr;
    QVBoxLayout *m_recentLayout = nullptr;
    QList<RecentFileEntry> m_cachedRecent;

    // Coding activity
    QFrame *m_activityCard = nullptr;
    QLabel *m_todayValLbl = nullptr;
    QLabel *m_weekValLbl = nullptr;
    QLabel *m_sessionValLbl = nullptr;
    QLabel *m_activityFooterLbl = nullptr;
    ActivityChartWidget *m_chart = nullptr;

    // Quick notes
    QFrame *m_notesCard = nullptr;
    QPlainTextEdit *m_notesEdit = nullptr;
    QLabel *m_notesSavedLbl = nullptr;
    QTimer m_notesSaveTimer;
    bool m_loadingNotes = false;

    // Sessions & shortcuts
    QVBoxLayout *m_sessionsLayout = nullptr;

    // AI & Dev News card
    QFrame *m_newsCard = nullptr;
    QToolButton *m_newsAllBtn = nullptr;
    QToolButton *m_newsAiBtn = nullptr;
    QToolButton *m_newsDevBtn = nullptr;
    QToolButton *m_newsRefreshBtn = nullptr;
    QLabel *m_newsStatusLbl = nullptr;
    class QGridLayout *m_newsGrid = nullptr;
    bool m_newsTwoCol = true;

    // Native Kate QPalette colors
    bool m_applyingTheme = false;
    QColor m_bgCol = QColor(QStringLiteral("#1b1e20"));
    QColor m_panelCol = QColor(QStringLiteral("#232629"));
    QColor m_buttonCol = QColor(QStringLiteral("#31363b"));
    QColor m_borderCol = QColor(QStringLiteral("#3b4045"));
    QColor m_fgCol = QColor(QStringLiteral("#eff0f1"));
    QColor m_accentCol = QColor(QStringLiteral("#3daee9"));
    bool m_isDark = true;
};
