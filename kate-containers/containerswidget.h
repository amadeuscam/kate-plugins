#pragma once

#include "composeutil.h"
#include "engine.h"
#include "logpanel.h"
#include "model.h"
#include "settings.h"

#include <QHash>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QWidget>

class QLabel;
class QLineEdit;
class QMenu;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace KTextEditor
{
class MainWindow;
}

// VS Code "Container Tools"-style sidebar: containers (grouped by compose project), images, volumes, networks, pods.
class ContainersWidget : public QWidget
{
    Q_OBJECT

public:
    enum Kind { KindSection = 1, KindProject, KindContainer, KindImage, KindVolume, KindNetwork, KindPod };
    enum Role { RoleKind = Qt::UserRole + 1, RoleId, RoleRef, RoleKey, RoleSearch };

    ContainersWidget(KTextEditor::MainWindow *mainWindow, LogPanel *logs, QWidget *parent = nullptr);
    ~ContainersWidget() override;

    void applySettings(const ContainersSettings &settings);
    ContainerEngine *engine() const { return m_engine; }
    bool isConnected() const { return m_connected; }
    QString engineLabel() const;
    QTreeWidget *tree() const { return m_tree; }

    void refreshNow();
    void applySnapshot(const EngineSnapshot &snapshot); // public for tests
    void focusTree();
    void notify(const QString &text, bool error = false) { showStatus(text, error); }

    struct ResolvedComposeProject {
        QString workDir;
        QStringList files;
        bool valid() const { return !files.isEmpty(); }
    };
    ResolvedComposeProject resolveProjectCompose(const QString &project, bool allowPrompt);

    // Actions driven by the active editor file
    void buildDockerfile(const QString &file);
    void composeFile(const QString &file, const QString &verb); // up | down | logs | restart | build | pull | stop | start
    void runImageDialog(const QString &image = QString());
    void pullImageDialog();

Q_SIGNALS:
    void connectionChanged(bool connected);
    void configureRequested();

private:
    void connectEngine();
    void scheduleReconnect();
    void setConnected(const QString &label);
    void setDisconnected(const QString &reason, bool socketMissing);
    void refreshAll();
    void scheduleRefresh();
    void startEvents();
    void stopEvents();
    void onEventData(const QByteArray &chunk);

    void showStatus(const QString &text, bool error = false);
    void applyFilter();
    bool filterItem(QTreeWidgetItem *item, const QString &needle);
    void onContextMenu(const QPoint &pos);
    void buildContainerMenu(QMenu &menu, const QStringList &ids);
    void buildProjectMenu(QMenu &menu, const QString &project);
    void buildImageMenu(QMenu &menu, const QList<QTreeWidgetItem *> &items);
    void buildSimpleMenu(QMenu &menu, Kind kind, const QStringList &ids, const QStringList &names);
    void buildSectionMenu(QMenu &menu, const QString &section);

    QStringList idsOf(const QList<QTreeWidgetItem *> &items) const;
    void runLifecycle(const QStringList &ids, const QString &verb);
    void removeContainers(const QStringList &ids);
    void removeImages(const QStringList &refs, bool force);
    void removeSimple(Kind kind, const QStringList &ids, const QStringList &names);
    void podAction(const QStringList &ids, const QString &verb);
    void inspectTarget(int kind, const QString &id, const QString &name);
    void openShell(const ContainerInfo &c);
    void tagImage(const QString &ref);
    void pushImage(const QString &ref);
    void pull(const QString &ref);
    void prune(const QString &what);
    void composeProject(const QString &project, const QString &verb);
    QString promptComposeFile(const QString &project, const QString &startDir);
    void composeRun(const QString &title, const QString &project, const QString &workDir, const QStringList &files, const QStringList &verb);
    void createAndStart(const RunOptions &opts, const QString &name, bool allowPull);
    bool askRunOptions(RunOptions *opts, QString *name, const QString &presetImage);
    void openJsonInEditor(const QString &title, const QByteArray &json);
    QString cli() const { return backendCli(m_engine->endpoint().backend); }
    QTreeWidgetItem *makeItem(QTreeWidgetItem *parent, Kind kind, const QString &id, const QString &text, const QString &col1, const QString &keySuffix = QString());

    KTextEditor::MainWindow *m_mainWindow = nullptr;
    QPointer<LogPanel> m_logs;
    ContainerEngine *m_engine = nullptr;
    ContainersSettings m_settings;

    QLabel *m_engineLabel = nullptr;
    QWidget *m_banner = nullptr;
    QLabel *m_bannerText = nullptr;
    QToolButton *m_bannerBtn = nullptr;
    QLineEdit *m_filter = nullptr;
    QTreeWidget *m_tree = nullptr;
    QLabel *m_status = nullptr;
    QTimer m_statusTimer;
    QTimer m_refreshTimer;
    QTimer m_reconnectTimer;

    bool m_connected = false;
    bool m_refreshing = false;
    bool m_refreshQueued = false;
    bool m_rebuilding = false;
    QString m_connectedLabel;
    QPointer<ApiRequest> m_events;
    QByteArray m_eventBuffer;

    QHash<QString, ContainerInfo> m_containers;
    QHash<QString, VolumeInfo> m_volumes;
    QHash<QString, NetworkInfo> m_networks;
    QHash<QString, PodInfo> m_pods;
    QHash<QString, ImageInfo> m_images;
    QHash<QString, bool> m_expanded; // user expand state by item key
};
