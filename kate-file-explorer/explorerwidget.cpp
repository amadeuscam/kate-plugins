#include "explorerwidget.h"

#include "explorermodel.h"
#include "fileops.h"
#include "gitstatus.h"

#include <KActionCollection>
#include <KTextEditor/Application>
#include <KTextEditor/Document>
#include <KTextEditor/Editor>
#include <KTextEditor/MainWindow>
#include <KTextEditor/View>
#include <KXMLGUIClient>
#include <KXMLGUIFactory>
#ifdef HAVE_KF6_TERMINAL_INTERFACE
#include <kde_terminal_interface.h>
#endif

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QInputDialog>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPalette>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>
#include <functional>
#include <memory>

namespace
{
QString promptRenameWithStemSelection(QWidget *parent, const QString &currentName)
{
    QDialog dlg(parent);
    dlg.setWindowTitle(QStringLiteral("Rename"));
    auto *layout = new QVBoxLayout(&dlg);
    layout->addWidget(new QLabel(QStringLiteral("New name:"), &dlg));

    auto *edit = new QLineEdit(currentName, &dlg);
    edit->setMinimumWidth(300);
    const int dot = currentName.lastIndexOf(QLatin1Char('.'));
    if (dot > 0 && dot < currentName.size() - 1) {
        edit->setSelection(0, dot);
    } else {
        edit->selectAll();
    }
    layout->addWidget(edit);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    layout->addWidget(buttons);

    edit->setFocus();
    if (dlg.exec() == QDialog::Accepted) {
        return edit->text().trimmed();
    }
    return QString();
}
} // namespace

ExplorerWidget::ExplorerWidget(KTextEditor::MainWindow *mainWindow, QWidget *parent)
    : QWidget(parent)
    , m_mainWindow(mainWindow)
{
    setObjectName(QStringLiteral("kateFileExplorerWidget"));

    QSettings settings(QStringLiteral("kate-plugins"), QStringLiteral("kate-file-explorer"));
    m_showHidden = settings.value(QStringLiteral("showHidden"), true).toBool();

    m_gitTracker = new GitStatusTracker(this);
    m_fsModel = new ExplorerFileModel(this);
    m_fsModel->setGitTracker(m_gitTracker);
    m_fsModel->setFilter(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::AllDirs | (m_showHidden ? QDir::Hidden : QDir::Filters()));

    m_proxy = new ExplorerFilterProxy(this);
    m_proxy->setSourceModel(m_fsModel);

    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(4, 4, 4, 4);
    rootLayout->setSpacing(4);

    // Header row: root folder switcher + VS Code-style action buttons
    auto *headerRow = new QHBoxLayout();
    headerRow->setContentsMargins(2, 0, 2, 0);
    headerRow->setSpacing(2);

    m_rootBtn = new QToolButton(this);
    m_rootBtn->setAutoRaise(true);
    m_rootBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_rootBtn->setIcon(QIcon::fromTheme(QStringLiteral("folder")));
    m_rootBtn->setText(QStringLiteral("Explorer"));
    m_rootBtn->setToolTip(QStringLiteral("Click to open another root folder"));
    QFont rootFont = m_rootBtn->font();
    rootFont.setBold(true);
    m_rootBtn->setFont(rootFont);
    m_rootBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    connect(m_rootBtn, &QToolButton::clicked, this, &ExplorerWidget::openFolderDialog);
    headerRow->addWidget(m_rootBtn, 1);

    auto makeIconBtn = [this, headerRow](const QString &iconName, const QString &fallbackText, const QString &tooltip) {
        auto *btn = new QToolButton(this);
        const QIcon ic = QIcon::fromTheme(iconName);
        if (!ic.isNull()) {
            btn->setIcon(ic);
        } else {
            btn->setText(fallbackText);
        }
        btn->setAutoRaise(true);
        btn->setFocusPolicy(Qt::NoFocus);
        btn->setToolTip(tooltip);
        headerRow->addWidget(btn);
        return btn;
    };

    auto *newFileBtn = makeIconBtn(QStringLiteral("document-new"), QStringLiteral("+F"), QStringLiteral("New file (Ctrl+N)"));
    connect(newFileBtn, &QToolButton::clicked, this, &ExplorerWidget::actionNewFile);

    auto *newFolderBtn = makeIconBtn(QStringLiteral("folder-new"), QStringLiteral("+D"), QStringLiteral("New folder (Ctrl+Shift+N)"));
    connect(newFolderBtn, &QToolButton::clicked, this, &ExplorerWidget::actionNewFolder);

    auto *revealBtn = makeIconBtn(QStringLiteral("go-jump"), QStringLiteral("◎"), QStringLiteral("Reveal active file in tree"));
    connect(revealBtn, &QToolButton::clicked, this, &ExplorerWidget::revealActiveDocument);

    auto *collapseBtn = makeIconBtn(QStringLiteral("collapse-all"), QStringLiteral("⊟"), QStringLiteral("Collapse all folders"));
    connect(collapseBtn, &QToolButton::clicked, this, &ExplorerWidget::actionCollapseAll);

    auto *refreshBtn = makeIconBtn(QStringLiteral("view-refresh"), QStringLiteral("↻"), QStringLiteral("Refresh tree and Git status"));
    connect(refreshBtn, &QToolButton::clicked, this, &ExplorerWidget::actionRefresh);

    m_hiddenBtn = makeIconBtn(QStringLiteral("view-hidden"), QStringLiteral(".*"), QStringLiteral("Show/hide hidden files"));
    m_hiddenBtn->setCheckable(true);
    m_hiddenBtn->setChecked(m_showHidden);
    connect(m_hiddenBtn, &QToolButton::toggled, this, &ExplorerWidget::actionToggleHidden);

    auto *settingsBtn = makeIconBtn(QStringLiteral("configure"), QStringLiteral("⚙"), QStringLiteral("Configure colors and appearance…"));
    connect(settingsBtn, &QToolButton::clicked, this, &ExplorerWidget::configureRequested);

    rootLayout->addLayout(headerRow);

    // Quick filter input
    m_filterEdit = new QLineEdit(this);
    m_filterEdit->setPlaceholderText(QStringLiteral("Filter files…"));
    m_filterEdit->setClearButtonEnabled(true);
    connect(m_filterEdit, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_proxy->setFilterText(text);
        if (!text.trimmed().isEmpty()) {
            m_tree->expandAll();
        }
    });
    rootLayout->addWidget(m_filterEdit);

    // Tree view with full VS Code-style drag-and-drop, multi-selection, and glowing open-file branch lines
    m_tree = new ExplorerTreeView(this);
    m_tree->setObjectName(QStringLiteral("kateFileExplorerTree"));
    m_tree->setModel(m_proxy);
    m_tree->setExplorerModels(m_fsModel, m_proxy);
    m_delegate = new ExplorerItemDelegate(m_tree);
    m_tree->setItemDelegate(m_delegate);
    applyStyleSettings(ExplorerStyleSettings::load());
    m_tree->setHeaderHidden(true);
    m_tree->setUniformRowHeights(true);
    m_tree->setAnimated(false);
    m_tree->setIndentation(16);
    m_tree->setSortingEnabled(true);
    m_tree->sortByColumn(0, Qt::AscendingOrder);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_tree->setDragEnabled(true);
    m_tree->setAcceptDrops(true);
    m_tree->setDropIndicatorShown(true);
    m_tree->setDragDropMode(QAbstractItemView::DragDrop);
    m_tree->setDefaultDropAction(Qt::MoveAction);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->setEditTriggers(QAbstractItemView::NoEditTriggers);

    // Show only filename column (hide Size / Type / Date columns)
    for (int col = 1; col < m_fsModel->columnCount(); ++col) {
        m_tree->hideColumn(col);
    }

    connect(m_tree, &QTreeView::clicked, this, &ExplorerWidget::onItemClicked);
    connect(m_tree, &QTreeView::activated, this, &ExplorerWidget::onItemActivated);
    connect(m_tree, &QTreeView::customContextMenuRequested, this, &ExplorerWidget::onContextMenuRequested);
    connect(m_fsModel, &ExplorerFileModel::filesDropped, this, &ExplorerWidget::onFilesDropped, Qt::QueuedConnection);

    rootLayout->addWidget(m_tree, 1);

    // Clean VS Code-style empty state when Kate opens with no repository/folder selected yet
    m_emptyState = new QWidget(this);
    auto *emptyLay = new QVBoxLayout(m_emptyState);
    emptyLay->setContentsMargins(16, 28, 16, 28);
    emptyLay->setSpacing(10);
    emptyLay->addStretch();

    auto *emptyTitle = new QLabel(QStringLiteral("<b>No folder open</b>"), m_emptyState);
    emptyTitle->setAlignment(Qt::AlignCenter);
    emptyLay->addWidget(emptyTitle);

    auto *emptyDesc = new QLabel(
        QStringLiteral("Select a repository from the Welcome page or open a folder to browse files."),
        m_emptyState);
    emptyDesc->setAlignment(Qt::AlignCenter);
    emptyDesc->setWordWrap(true);
    emptyDesc->setStyleSheet(QStringLiteral("font-size: 11px; opacity: 0.78;"));
    emptyLay->addWidget(emptyDesc);

    auto *emptyOpenBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("folder-open")), QStringLiteral("Open Folder…"), m_emptyState);
    connect(emptyOpenBtn, &QPushButton::clicked, this, &ExplorerWidget::openFolderDialog);
    emptyLay->addWidget(emptyOpenBtn, 0, Qt::AlignHCenter);
    emptyLay->addStretch();
    m_emptyState->setVisible(false);
    rootLayout->addWidget(m_emptyState, 1);

    // Compact transient status label (warnings / confirmations)
    m_statusLabel = new QLabel(this);
    m_statusLabel->setWordWrap(true);
    m_statusLabel->setStyleSheet(QStringLiteral("font-size: 11px; padding: 2px 4px; color: #e2c08d;"));
    m_statusLabel->hide();
    rootLayout->addWidget(m_statusLabel);

    // Tree-scoped keyboard shortcuts (never collide with editor typing)
    auto addTreeShortcut = [this](const QKeySequence &seq, auto slot) {
        auto *act = new QAction(this);
        act->setShortcut(seq);
        act->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        connect(act, &QAction::triggered, this, slot);
        m_tree->addAction(act);
        return act;
    };
    addTreeShortcut(QKeySequence::Cut, &ExplorerWidget::actionCut);
    addTreeShortcut(QKeySequence::Copy, &ExplorerWidget::actionCopy);
    addTreeShortcut(QKeySequence::Paste, &ExplorerWidget::actionPaste);
    addTreeShortcut(QKeySequence(Qt::Key_F2), &ExplorerWidget::actionRename);
    addTreeShortcut(QKeySequence::Delete, &ExplorerWidget::actionMoveToTrash);
    addTreeShortcut(QKeySequence(Qt::SHIFT | Qt::Key_Delete), &ExplorerWidget::actionDeletePermanently);
    addTreeShortcut(QKeySequence(Qt::CTRL | Qt::Key_D), &ExplorerWidget::actionDuplicate);
    addTreeShortcut(QKeySequence(Qt::CTRL | Qt::Key_N), &ExplorerWidget::actionNewFile);
    addTreeShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N), &ExplorerWidget::actionNewFolder);

    auto *escAct = new QAction(this);
    escAct->setShortcut(QKeySequence(Qt::Key_Escape));
    escAct->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(escAct, &QAction::triggered, this, [this]() {
        m_fsModel->clearCutPaths();
        if (!m_filterEdit->text().isEmpty()) {
            m_filterEdit->clear();
        }
    });
    m_tree->addAction(escAct);

    if (QClipboard *cb = QApplication::clipboard()) {
        connect(cb, &QClipboard::dataChanged, this, &ExplorerWidget::onClipboardChanged);
    }

    if (m_mainWindow) {
        connect(m_mainWindow, &KTextEditor::MainWindow::viewCreated, this, [this](KTextEditor::View *v) {
            if (v && v->document()) {
                connect(v->document(), &KTextEditor::Document::documentUrlChanged, this, [this]() {
                    syncOpenDocuments();
                }, Qt::UniqueConnection);
            }
            syncOpenDocuments();
        });
        connect(m_mainWindow, &KTextEditor::MainWindow::viewChanged, this, [this](KTextEditor::View *v) {
            connectToKateProjectPlugin();
            if (!m_rootUserPinned && v && v->document()) {
                syncRootWithActiveDocument(false);
            }
            if (v && v->document()) {
                connect(v->document(), &KTextEditor::Document::documentSavedOrUploaded, m_gitTracker, &GitStatusTracker::scheduleRefresh, Qt::UniqueConnection);
                connect(v->document(), &KTextEditor::Document::documentUrlChanged, this, [this]() {
                    syncOpenDocuments();
                    if (!m_rootUserPinned) {
                        syncRootWithActiveDocument(false);
                    }
                }, Qt::UniqueConnection);
            }
            syncOpenDocuments();
        });
    }

    if (KTextEditor::Editor *ed = KTextEditor::Editor::instance()) {
        if (KTextEditor::Application *app = ed->application()) {
            auto trackDoc = [this](KTextEditor::Document *doc) {
                if (!doc) {
                    return;
                }
                connect(doc, &KTextEditor::Document::documentUrlChanged, this, [this]() {
                    syncOpenDocuments();
                }, Qt::UniqueConnection);
            };
            for (KTextEditor::Document *doc : app->documents()) {
                trackDoc(doc);
            }
            connect(app, &KTextEditor::Application::documentCreated, this, [this, trackDoc](KTextEditor::Document *doc) {
                trackDoc(doc);
                syncOpenDocuments();
            });
            connect(app, &KTextEditor::Application::documentWillBeDeleted, this, [this](KTextEditor::Document *doc) {
                const QString closing = (doc && doc->url().isLocalFile()) ? FileOps::normalizeCleanPath(doc->url().toLocalFile()) : QString();
                syncOpenDocuments(closing);
            });
            connect(app, &KTextEditor::Application::documentDeleted, this, [this](KTextEditor::Document *) {
                syncOpenDocuments();
            });
        }
    }

    applyThemeToModel();

    // Sync with Kate's Project plugin immediately and retry briefly in case kateprojectplugin loads right after us
    connectToKateProjectPlugin();
    QTimer::singleShot(300, this, [this]() {
        connectToKateProjectPlugin();
        if (!m_rootUserPinned && (m_rootIsFallback || m_rootPath.isEmpty())) {
            onKateProjectChanged();
        }
    });
    QTimer::singleShot(1200, this, [this]() {
        connectToKateProjectPlugin();
        if (!m_rootUserPinned && (m_rootIsFallback || m_rootPath.isEmpty())) {
            onKateProjectChanged();
        }
    });

    // Initialize root ONLY from an active Kate project or an already-open local document.
    // Never auto-open a previous folder on startup so the Welcome page remains the clean entry point.
    onKateProjectChanged();
    if (m_rootPath.isEmpty()) {
        syncRootWithActiveDocument(true);
    }
    if (m_rootPath.isEmpty()) {
        m_rootBtn->setText(QStringLiteral("No folder open"));
        m_rootBtn->setToolTip(QStringLiteral("Click to open a folder or repository"));
        m_filterEdit->setVisible(false);
        m_tree->setVisible(false);
        if (m_emptyState) {
            m_emptyState->setVisible(true);
        }
    }
    // Sync open-document highlights after initial root setup
    syncOpenDocuments();
    QTimer::singleShot(450, this, [this]() {
        syncOpenDocuments();
    });
}

ExplorerWidget::~ExplorerWidget() = default;

void ExplorerWidget::syncOpenDocuments(const QString &excludePath)
{
    const QString cleanExclude = FileOps::normalizeCleanPath(excludePath);
    QSet<QString> openPaths;
    QString activePath;

    if (KTextEditor::Editor *ed = KTextEditor::Editor::instance()) {
        if (KTextEditor::Application *app = ed->application()) {
            const auto docs = app->documents();
            for (KTextEditor::Document *doc : docs) {
                if (doc && doc->url().isLocalFile()) {
                    const QString p = FileOps::normalizeCleanPath(doc->url().toLocalFile());
                    if (!p.isEmpty() && p != cleanExclude) {
                        openPaths.insert(p);
                    }
                }
            }
        }
    }

    if (m_mainWindow) {
        if (KTextEditor::View *av = m_mainWindow->activeView()) {
            if (av->document() && av->document()->url().isLocalFile()) {
                const QString p = FileOps::normalizeCleanPath(av->document()->url().toLocalFile());
                if (!p.isEmpty() && p != cleanExclude) {
                    activePath = p;
                    openPaths.insert(activePath);
                }
            }
        }
    }

    m_fsModel->setOpenDocuments(openPaths, activePath);
    if (m_tree && m_tree->viewport()) {
        // Force immediate real-time repaint of both rows and tree branch lines
        m_tree->viewport()->update();
    }
}

void ExplorerWidget::applyStyleSettings(const ExplorerStyleSettings &settings)
{
    m_singleClickOpen = settings.singleClickOpen;
    if (m_delegate) {
        m_delegate->setStyleSettings(settings);
    }
    if (m_tree) {
        m_tree->setStyleSettings(settings);
        if (m_tree->viewport()) {
            m_tree->viewport()->update();
        }
    }
}

void ExplorerWidget::applyThemeToModel()
{
    const bool isDark = palette().color(QPalette::Base).lightness() < 128;
    m_fsModel->setDarkTheme(isDark);
}

QString ExplorerWidget::detectProjectRoot(const QString &filePath)
{
    if (filePath.isEmpty()) {
        return QString();
    }
    QFileInfo fi(filePath);
    const QString startDir = fi.isDir() ? fi.absoluteFilePath() : fi.absoluteDir().absolutePath();

    // Pass 1: always prefer enclosing .git root (handles monorepos & nested subpackages)
    QDir gitDir(startDir);
    for (int depth = 0; depth < 12; ++depth) {
        if (gitDir.exists(QStringLiteral(".git"))) {
            return gitDir.absolutePath();
        }
        if (!gitDir.cdUp()) {
            break;
        }
    }

    // Pass 2: fallback to project manifest root when not inside a git repo
    QDir dir(startDir);
    for (int depth = 0; depth < 10; ++depth) {
        if (dir.exists(QStringLiteral("CMakeLists.txt"))
            || dir.exists(QStringLiteral("pyproject.toml"))
            || dir.exists(QStringLiteral("package.json"))
            || dir.exists(QStringLiteral("Cargo.toml"))
            || dir.exists(QStringLiteral("go.mod"))) {
            return dir.absolutePath();
        }
        if (!dir.cdUp()) {
            break;
        }
    }
    return startDir;
}

void ExplorerWidget::connectToKateProjectPlugin()
{
    if (!m_mainWindow || m_kateProjectView) {
        return;
    }
    QObject *projView = m_mainWindow->pluginView(QStringLiteral("kateprojectplugin"));
    if (!projView) {
        return;
    }
    m_kateProjectView = projView;
    const QMetaObject *mo = projView->metaObject();
    if (mo->indexOfSignal("projectFileNameChanged()") >= 0) {
        connect(projView, SIGNAL(projectFileNameChanged()), this, SLOT(onKateProjectChanged()));
    }
    if (mo->indexOfSignal("projectMapChanged()") >= 0) {
        connect(projView, SIGNAL(projectMapChanged()), this, SLOT(onKateProjectChanged()));
    }
    if (mo->indexOfSignal("pluginProjectAdded(QString,QString)") >= 0) {
        connect(projView, SIGNAL(pluginProjectAdded(QString,QString)), this, SLOT(onKateProjectChanged()));
    }
}

QString ExplorerWidget::activeKateProjectBaseDir() const
{
    if (!m_kateProjectView) {
        return QString();
    }
    const QString baseDir = FileOps::normalizeCleanPath(m_kateProjectView->property("projectBaseDir").toString());
    if (!baseDir.isEmpty() && QFileInfo(baseDir).isDir()) {
        return baseDir;
    }
    return QString();
}

void ExplorerWidget::onKateProjectChanged()
{
    connectToKateProjectPlugin();
    const QString projBase = activeKateProjectBaseDir();
    if (!projBase.isEmpty()) {
        // Explicit project change in Kate (e.g. Open Folder / switching projects) always syncs Explorer
        m_rootUserPinned = false;
        m_rootIsFallback = false;
        setRootPath(projBase, false);
        return;
    }
    if (!m_rootUserPinned) {
        syncRootWithActiveDocument(false);
    }
}

void ExplorerWidget::setRootPath(const QString &path, bool userPinned)
{
    const QString clean = FileOps::normalizeCleanPath(path);
    if (clean.isEmpty() || !QFileInfo(clean).isDir()) {
        return;
    }
    if (userPinned) {
        m_rootUserPinned = true;
        m_rootIsFallback = false;
    }
    if (clean == m_rootPath) {
        if (m_emptyState && m_emptyState->isVisible()) {
            m_emptyState->setVisible(false);
            m_filterEdit->setVisible(true);
            m_tree->setVisible(true);
        }
        return;
    }
    m_rootPath = clean;
    if (m_emptyState) {
        m_emptyState->setVisible(false);
    }
    m_filterEdit->setVisible(true);
    m_tree->setVisible(true);
    m_fsModel->setExplorerRoot(m_rootPath);
    m_proxy->setExplorerRoot(m_rootPath);
    const QModelIndex srcRoot = m_fsModel->setRootPath(m_rootPath);
    m_tree->setRootIndex(m_proxy->mapFromSource(srcRoot));
    m_gitTracker->setRootPath(m_rootPath);

    const QString folderName = QFileInfo(m_rootPath).fileName();
    m_rootBtn->setText(folderName.isEmpty() ? m_rootPath : folderName);
    m_rootBtn->setToolTip(QStringLiteral("%1\n(Click to change root folder)").arg(m_rootPath));

    if (!m_rootIsFallback) {
        QSettings settings(QStringLiteral("kate-plugins"), QStringLiteral("kate-file-explorer"));
        settings.setValue(QStringLiteral("lastRoot"), m_rootPath);
    }
    Q_EMIT rootPathChanged(m_rootPath);
}

void ExplorerWidget::syncRootWithActiveDocument(bool force)
{
    if (!m_mainWindow) {
        return;
    }
    connectToKateProjectPlugin();
    const QString kateProj = activeKateProjectBaseDir();
    if (!kateProj.isEmpty()) {
        if (force || m_rootIsFallback || m_rootPath != kateProj) {
            m_rootIsFallback = false;
            setRootPath(kateProj, false);
        }
        return;
    }

    KTextEditor::View *view = m_mainWindow->activeView();
    if (!view || !view->document() || !view->document()->url().isLocalFile()) {
        return;
    }
    const QString filePath = FileOps::normalizeCleanPath(view->document()->url().toLocalFile());
    if (filePath.isEmpty()) {
        return;
    }
    const QString projRoot = detectProjectRoot(filePath);
    if (projRoot.isEmpty()) {
        return;
    }
    if (!force && !m_rootIsFallback && !m_rootPath.isEmpty() && FileOps::isPathInsideOrEqual(filePath, m_rootPath)) {
        return;
    }
    m_rootIsFallback = false;
    setRootPath(projRoot, false);
}

void ExplorerWidget::focusTree()
{
    m_tree->setFocus();
}

void ExplorerWidget::openFolderDialog()
{
    const QString startDir = m_rootPath.isEmpty() ? QDir::homePath() : m_rootPath;
    const QString chosen = QFileDialog::getExistingDirectory(this, QStringLiteral("Open folder in Explorer"), startDir);
    if (!chosen.isEmpty()) {
        setRootPath(chosen, true);
    }
}

void ExplorerWidget::revealActiveDocument()
{
    if (!m_mainWindow) {
        return;
    }
    KTextEditor::View *view = m_mainWindow->activeView();
    if (!view || !view->document() || !view->document()->url().isLocalFile()) {
        showStatusWarning(QStringLiteral("No active local file to reveal."));
        return;
    }
    const QString filePath = FileOps::normalizeCleanPath(view->document()->url().toLocalFile());
    const bool rootChanged = m_rootIsFallback || m_rootPath.isEmpty() || !FileOps::isPathInsideOrEqual(filePath, m_rootPath);
    if (rootChanged) {
        connectToKateProjectPlugin();
        const QString kateProj = activeKateProjectBaseDir();
        const QString targetRoot = (!kateProj.isEmpty() && FileOps::isPathInsideOrEqual(filePath, kateProj))
            ? kateProj
            : detectProjectRoot(filePath);
        m_rootIsFallback = false;
        setRootPath(targetRoot, false);
        QTimer::singleShot(150, this, [this, filePath]() {
            selectAndRevealPath(filePath);
        });
        return;
    }
    selectAndRevealPath(filePath);
}

void ExplorerWidget::selectAndRevealPath(const QString &path)
{
    const QString clean = FileOps::normalizeCleanPath(path);
    if (clean.isEmpty()) {
        return;
    }
    const QModelIndex srcIdx = m_fsModel->index(clean);
    if (!srcIdx.isValid()) {
        return;
    }
    const QModelIndex proxyIdx = m_proxy->mapFromSource(srcIdx);
    if (!proxyIdx.isValid()) {
        return;
    }
    QModelIndex parent = proxyIdx.parent();
    const QModelIndex rootIdx = m_tree->rootIndex();
    while (parent.isValid() && parent != rootIdx) {
        m_tree->expand(parent);
        parent = parent.parent();
    }
    m_tree->setCurrentIndex(proxyIdx);
    m_tree->scrollTo(proxyIdx, QAbstractItemView::EnsureVisible);
}

QStringList ExplorerWidget::selectedPaths() const
{
    QStringList paths;
    const auto rows = m_tree->selectionModel() ? m_tree->selectionModel()->selectedRows(0) : QModelIndexList();
    for (const QModelIndex &proxyIdx : rows) {
        const QModelIndex srcIdx = m_proxy->mapToSource(proxyIdx);
        if (!srcIdx.isValid()) {
            continue;
        }
        const QString p = FileOps::normalizeCleanPath(m_fsModel->filePath(srcIdx));
        if (!p.isEmpty() && !paths.contains(p)) {
            paths.append(p);
        }
    }
    return paths;
}

QString ExplorerWidget::primarySelectedPath() const
{
    const QModelIndex cur = m_tree->currentIndex();
    if (cur.isValid() && m_tree->selectionModel() && m_tree->selectionModel()->isSelected(cur)) {
        const QModelIndex srcIdx = m_proxy->mapToSource(cur);
        if (srcIdx.isValid()) {
            return FileOps::normalizeCleanPath(m_fsModel->filePath(srcIdx));
        }
    }
    const QStringList all = selectedPaths();
    return all.isEmpty() ? QString() : all.first();
}

QString ExplorerWidget::targetDirectoryForCreation() const
{
    const QString sel = primarySelectedPath();
    if (sel.isEmpty()) {
        return m_rootPath;
    }
    QFileInfo fi(sel);
    return fi.isDir() ? sel : FileOps::normalizeCleanPath(fi.absolutePath());
}

void ExplorerWidget::showStatusWarning(const QString &message)
{
    m_statusLabel->setText(message);
    m_statusLabel->show();
    QTimer::singleShot(4500, m_statusLabel, &QWidget::hide);
}

void ExplorerWidget::updateOpenDocumentsAfterMove(const QString &oldPath, const QString &newPath)
{
    if (!m_mainWindow || oldPath.isEmpty() || newPath.isEmpty() || oldPath == newPath) {
        return;
    }
    const QString cleanOld = FileOps::normalizeCleanPath(oldPath);
    const QString cleanNew = FileOps::normalizeCleanPath(newPath);

    struct ReopenTarget {
        QPointer<KTextEditor::View> view;
        QPointer<KTextEditor::Document> doc;
        QString targetPath;
    };
    QList<ReopenTarget> targets;
    const auto views = m_mainWindow->views();
    for (KTextEditor::View *v : views) {
        if (!v || !v->document() || !v->document()->url().isLocalFile()) {
            continue;
        }
        const QString docPath = FileOps::normalizeCleanPath(v->document()->url().toLocalFile());
        if (docPath == cleanOld) {
            targets.append({v, v->document(), cleanNew});
        } else if (FileOps::isPathInsideOrEqual(docPath, cleanOld)) {
            const QString suffix = docPath.mid(cleanOld.size());
            targets.append({v, v->document(), cleanNew + suffix});
        }
    }

    for (const auto &t : targets) {
        if (!t.view || !t.doc) {
            continue;
        }
        const bool wasClean = !t.doc->isModified();
        m_mainWindow->openUrl(QUrl::fromLocalFile(t.targetPath));
        if (wasClean && t.view) {
            m_mainWindow->closeView(t.view);
        }
    }
}

void ExplorerWidget::onItemClicked(const QModelIndex &proxyIndex)
{
    if (!m_singleClickOpen || !proxyIndex.isValid()) {
        return;
    }
    // Preserve Ctrl+Click / Shift+Click multi-selection without opening files
    if (QApplication::keyboardModifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) {
        return;
    }
    onItemActivated(proxyIndex);
}

void ExplorerWidget::onItemActivated(const QModelIndex &proxyIndex)
{
    if (!proxyIndex.isValid() || !m_mainWindow) {
        return;
    }
    const QModelIndex srcIdx = m_proxy->mapToSource(proxyIndex);
    if (!srcIdx.isValid()) {
        return;
    }
    const QString path = FileOps::normalizeCleanPath(m_fsModel->filePath(srcIdx));
    QFileInfo fi(path);
    if (fi.isFile()) {
        if (m_lastOpenTimer.isValid() && m_lastOpenTimer.elapsed() < 250 && m_lastOpenedPath == path) {
            return;
        }
        m_lastOpenedPath = path;
        m_lastOpenTimer.restart();
        m_mainWindow->openUrl(QUrl::fromLocalFile(path));
        syncOpenDocuments();
        QTimer::singleShot(0, this, [this]() {
            syncOpenDocuments();
        });
    }
}

void ExplorerWidget::onFilesDropped(const QStringList &sources, const QString &targetDir, Qt::DropAction action)
{
    if (sources.isEmpty() || targetDir.isEmpty()) {
        return;
    }
    const bool isCopy = (action == Qt::CopyAction);
    QString lastCreated;
    QStringList errors;

    for (const QString &src : sources) {
        QString err;
        QString dst;
        if (isCopy) {
            dst = FileOps::copyEntry(src, targetDir, &err);
        } else {
            dst = FileOps::moveEntry(src, targetDir, &err);
            if (!dst.isEmpty() && dst != src) {
                updateOpenDocumentsAfterMove(src, dst);
            }
        }
        if (dst.isEmpty() && !err.isEmpty()) {
            errors.append(err);
        } else if (!dst.isEmpty()) {
            lastCreated = dst;
        }
    }

    m_fsModel->clearCutPaths();
    m_gitTracker->scheduleRefresh();
    if (!lastCreated.isEmpty()) {
        QTimer::singleShot(120, this, [this, lastCreated]() {
            selectAndRevealPath(lastCreated);
        });
    }
    if (!errors.isEmpty()) {
        showStatusWarning(errors.join(QLatin1Char('\n')));
    }
}

void ExplorerWidget::onClipboardChanged()
{
    const auto [paths, isCut] = FileOps::readPathsFromClipboard();
    if (isCut && !paths.isEmpty()) {
        m_fsModel->setCutPaths(paths);
    } else {
        m_fsModel->clearCutPaths();
    }
}

void ExplorerWidget::onContextMenuRequested(const QPoint &pos)
{
    const QModelIndex idx = m_tree->indexAt(pos);
    if (idx.isValid() && m_tree->selectionModel() && !m_tree->selectionModel()->isSelected(idx)) {
        m_tree->selectionModel()->setCurrentIndex(idx, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    } else if (!idx.isValid()) {
        m_tree->clearSelection();
    }

    const QStringList sel = selectedPaths();
    const bool hasSel = !sel.isEmpty();
    const bool singleSel = (sel.size() == 1);
    const QFileInfo primaryInfo(hasSel ? sel.first() : QString());
    const auto [clipPaths, clipIsCut] = FileOps::readPathsFromClipboard();
    const bool canPaste = !clipPaths.isEmpty();

    QMenu menu(this);

    menu.addAction(QIcon::fromTheme(QStringLiteral("document-new")), QStringLiteral("New File…"), QKeySequence(Qt::CTRL | Qt::Key_N), this, &ExplorerWidget::actionNewFile);
    menu.addAction(QIcon::fromTheme(QStringLiteral("folder-new")), QStringLiteral("New Folder…"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N), this, &ExplorerWidget::actionNewFolder);

    menu.addSeparator();

    QAction *cutAct = menu.addAction(QIcon::fromTheme(QStringLiteral("edit-cut")), QStringLiteral("Cut"), QKeySequence::Cut, this, &ExplorerWidget::actionCut);
    cutAct->setEnabled(hasSel);

    QAction *copyAct = menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy")), QStringLiteral("Copy"), QKeySequence::Copy, this, &ExplorerWidget::actionCopy);
    copyAct->setEnabled(hasSel);

    QAction *pasteAct = menu.addAction(
        QIcon::fromTheme(QStringLiteral("edit-paste")),
        clipIsCut ? QStringLiteral("Paste (move %1)").arg(clipPaths.size())
                  : (canPaste ? QStringLiteral("Paste (%1)").arg(clipPaths.size()) : QStringLiteral("Paste")),
        QKeySequence::Paste,
        this,
        &ExplorerWidget::actionPaste);
    pasteAct->setEnabled(canPaste);

    QAction *dupAct = menu.addAction(QIcon::fromTheme(QStringLiteral("edit-duplicate")), QStringLiteral("Duplicate"), QKeySequence(Qt::CTRL | Qt::Key_D), this, &ExplorerWidget::actionDuplicate);
    dupAct->setEnabled(hasSel);

    menu.addSeparator();

    QAction *renAct = menu.addAction(QIcon::fromTheme(QStringLiteral("edit-rename")), QStringLiteral("Rename…"), QKeySequence(Qt::Key_F2), this, &ExplorerWidget::actionRename);
    renAct->setEnabled(singleSel);

    QAction *trashAct = menu.addAction(QIcon::fromTheme(QStringLiteral("user-trash")), QStringLiteral("Move to Trash"), QKeySequence::Delete, this, &ExplorerWidget::actionMoveToTrash);
    trashAct->setEnabled(hasSel);

    QAction *delAct = menu.addAction(QIcon::fromTheme(QStringLiteral("edit-delete")), QStringLiteral("Delete Permanently…"), QKeySequence(Qt::SHIFT | Qt::Key_Delete), this, &ExplorerWidget::actionDeletePermanently);
    delAct->setEnabled(hasSel);

    menu.addSeparator();

    QAction *copyPathAct = menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy-path")), QStringLiteral("Copy Path"), this, &ExplorerWidget::actionCopyPath);
    copyPathAct->setEnabled(hasSel || !m_rootPath.isEmpty());

    QAction *copyRelAct = menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy")), QStringLiteral("Copy Relative Path"), this, &ExplorerWidget::actionCopyRelativePath);
    copyRelAct->setEnabled(hasSel);

    menu.addSeparator();

    QString contextTargetDir = m_rootPath;
    if (idx.isValid()) {
        const QModelIndex srcIdx = m_proxy->mapToSource(idx);
        if (srcIdx.isValid()) {
            const QString clickedPath = FileOps::normalizeCleanPath(m_fsModel->filePath(srcIdx));
            const QFileInfo clickedInfo(clickedPath);
            contextTargetDir = clickedInfo.isDir() ? clickedPath : FileOps::normalizeCleanPath(clickedInfo.absolutePath());
        }
    } else if (hasSel) {
        contextTargetDir = primaryInfo.isDir() ? sel.first() : FileOps::normalizeCleanPath(primaryInfo.absolutePath());
    }

    menu.addAction(QIcon::fromTheme(QStringLiteral("system-file-manager")), QStringLiteral("Reveal in Dolphin"), this, &ExplorerWidget::actionRevealInFileManager);
    menu.addAction(QIcon::fromTheme(QStringLiteral("utilities-terminal")), QStringLiteral("Open Terminal Here"), this, [this, contextTargetDir]() {
        openTerminalInDirectory(contextTargetDir);
    });

    if (singleSel && primaryInfo.isDir()) {
        menu.addSeparator();
        const QString dirPath = sel.first();
        menu.addAction(QIcon::fromTheme(QStringLiteral("folder-root")), QStringLiteral("Set as Root Folder"), this, [this, dirPath]() {
            setRootPath(dirPath, true);
        });
    } else if (!hasSel) {
        menu.addSeparator();
        menu.addAction(QIcon::fromTheme(QStringLiteral("view-refresh")), QStringLiteral("Sync with Active Project"), this, [this]() {
            m_rootUserPinned = false;
            m_rootIsFallback = true;
            onKateProjectChanged();
            syncRootWithActiveDocument(true);
        });
        menu.addAction(QIcon::fromTheme(QStringLiteral("go-up")), QStringLiteral("Go Up One Level"), this, &ExplorerWidget::actionGoUp);
        menu.addAction(QIcon::fromTheme(QStringLiteral("folder-open")), QStringLiteral("Change Root Folder…"), this, &ExplorerWidget::openFolderDialog);
        menu.addAction(QIcon::fromTheme(QStringLiteral("configure")), QStringLiteral("Configure Colors and Appearance…"), this, [this]() {
            Q_EMIT configureRequested();
        });
    }

    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

void ExplorerWidget::actionNewFile()
{
    const QString targetDir = targetDirectoryForCreation();
    if (targetDir.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString rel = QInputDialog::getText(
        this,
        QStringLiteral("New File"),
        QStringLiteral("Name (supports subpaths like src/utils/new.py)\nin %1:").arg(targetDir),
        QLineEdit::Normal,
        QString(),
        &ok);
    if (!ok || rel.trimmed().isEmpty()) {
        return;
    }
    QString err;
    const QString created = FileOps::createFile(targetDir, rel, &err);
    if (created.isEmpty()) {
        showStatusWarning(err);
        return;
    }
    m_gitTracker->scheduleRefresh();
    if (m_mainWindow) {
        m_mainWindow->openUrl(QUrl::fromLocalFile(created));
    }
    QTimer::singleShot(120, this, [this, created]() {
        selectAndRevealPath(created);
    });
}

void ExplorerWidget::actionNewFolder()
{
    const QString targetDir = targetDirectoryForCreation();
    if (targetDir.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString rel = QInputDialog::getText(
        this,
        QStringLiteral("New Folder"),
        QStringLiteral("Name (supports subpaths like src/components)\nin %1:").arg(targetDir),
        QLineEdit::Normal,
        QString(),
        &ok);
    if (!ok || rel.trimmed().isEmpty()) {
        return;
    }
    QString err;
    const QString created = FileOps::createFolder(targetDir, rel, &err);
    if (created.isEmpty()) {
        showStatusWarning(err);
        return;
    }
    m_gitTracker->scheduleRefresh();
    QTimer::singleShot(120, this, [this, created]() {
        selectAndRevealPath(created);
    });
}

void ExplorerWidget::actionCut()
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty()) {
        return;
    }
    FileOps::writePathsToClipboard(paths, true);
    m_fsModel->setCutPaths(paths);
}

void ExplorerWidget::actionCopy()
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty()) {
        return;
    }
    FileOps::writePathsToClipboard(paths, false);
    m_fsModel->clearCutPaths();
}

void ExplorerWidget::actionPaste()
{
    const auto [sources, isCut] = FileOps::readPathsFromClipboard();
    if (sources.isEmpty()) {
        return;
    }
    const QString targetDir = targetDirectoryForCreation();
    if (targetDir.isEmpty()) {
        return;
    }

    QString lastCreated;
    QStringList errors;
    for (const QString &src : sources) {
        QString err;
        QString dst;
        if (isCut) {
            dst = FileOps::moveEntry(src, targetDir, &err);
            if (!dst.isEmpty() && dst != src) {
                updateOpenDocumentsAfterMove(src, dst);
            }
        } else {
            dst = FileOps::copyEntry(src, targetDir, &err);
        }
        if (dst.isEmpty() && !err.isEmpty()) {
            errors.append(err);
        } else if (!dst.isEmpty()) {
            lastCreated = dst;
        }
    }

    if (isCut && errors.isEmpty()) {
        m_fsModel->clearCutPaths();
        if (QClipboard *cb = QApplication::clipboard()) {
            cb->clear();
        }
    }
    m_gitTracker->scheduleRefresh();
    if (!lastCreated.isEmpty()) {
        QTimer::singleShot(120, this, [this, lastCreated]() {
            selectAndRevealPath(lastCreated);
        });
    }
    if (!errors.isEmpty()) {
        showStatusWarning(errors.join(QLatin1Char('\n')));
    }
}

void ExplorerWidget::actionDuplicate()
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty()) {
        return;
    }
    QString lastCreated;
    QStringList errors;
    for (const QString &p : paths) {
        QString err;
        const QString dst = FileOps::duplicateEntry(p, &err);
        if (dst.isEmpty() && !err.isEmpty()) {
            errors.append(err);
        } else if (!dst.isEmpty()) {
            lastCreated = dst;
        }
    }
    m_gitTracker->scheduleRefresh();
    if (!lastCreated.isEmpty()) {
        QTimer::singleShot(120, this, [this, lastCreated]() {
            selectAndRevealPath(lastCreated);
        });
    }
    if (!errors.isEmpty()) {
        showStatusWarning(errors.join(QLatin1Char('\n')));
    }
}

void ExplorerWidget::actionRename()
{
    const QStringList paths = selectedPaths();
    if (paths.size() != 1) {
        return;
    }
    const QString oldPath = paths.first();
    const QString oldName = QFileInfo(oldPath).fileName();
    const QString newName = promptRenameWithStemSelection(this, oldName);
    if (newName.isEmpty() || newName == oldName) {
        return;
    }
    QString err;
    const QString newPath = FileOps::renamePath(oldPath, newName, &err);
    if (newPath.isEmpty()) {
        showStatusWarning(err);
        return;
    }
    updateOpenDocumentsAfterMove(oldPath, newPath);
    m_gitTracker->scheduleRefresh();
    QTimer::singleShot(120, this, [this, newPath]() {
        selectAndRevealPath(newPath);
    });
}

void ExplorerWidget::actionMoveToTrash()
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty()) {
        return;
    }
    const QString prompt = (paths.size() == 1)
        ? QStringLiteral("Move '%1' to Trash?").arg(QFileInfo(paths.first()).fileName())
        : QStringLiteral("Move %1 items to Trash?").arg(paths.size());
    if (QMessageBox::question(this, QStringLiteral("Move to Trash"), prompt) != QMessageBox::Yes) {
        return;
    }
    QString err;
    if (!FileOps::trashEntries(paths, &err)) {
        showStatusWarning(err);
    }
    m_fsModel->clearCutPaths();
    m_gitTracker->scheduleRefresh();
}

void ExplorerWidget::actionDeletePermanently()
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty()) {
        return;
    }
    const QString prompt = (paths.size() == 1)
        ? QStringLiteral("PERMANENTLY delete '%1'? This action cannot be undone.").arg(QFileInfo(paths.first()).fileName())
        : QStringLiteral("PERMANENTLY delete %1 items? This action cannot be undone.").arg(paths.size());
    if (QMessageBox::warning(this, QStringLiteral("Delete Permanently"), prompt, QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
        != QMessageBox::Yes) {
        return;
    }
    QString err;
    if (!FileOps::deleteEntriesPermanently(paths, &err)) {
        showStatusWarning(err);
    }
    m_fsModel->clearCutPaths();
    m_gitTracker->scheduleRefresh();
}

void ExplorerWidget::actionCopyPath()
{
    const QStringList paths = selectedPaths();
    const QString text = paths.isEmpty() ? m_rootPath : paths.join(QLatin1Char('\n'));
    if (!text.isEmpty() && QApplication::clipboard()) {
        QApplication::clipboard()->setText(text);
    }
}

void ExplorerWidget::actionCopyRelativePath()
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty() || m_rootPath.isEmpty()) {
        return;
    }
    const QDir rootDir(m_rootPath);
    QStringList rels;
    for (const QString &p : paths) {
        rels.append(rootDir.relativeFilePath(p));
    }
    if (QApplication::clipboard()) {
        QApplication::clipboard()->setText(rels.join(QLatin1Char('\n')));
    }
}

void ExplorerWidget::actionRevealInFileManager()
{
    const QString sel = primarySelectedPath();
    const QString target = sel.isEmpty() ? m_rootPath : sel;
    if (target.isEmpty()) {
        return;
    }
    if (!QStandardPaths::findExecutable(QStringLiteral("dolphin")).isEmpty()) {
        QProcess::startDetached(QStringLiteral("dolphin"), {QStringLiteral("--select"), target});
        return;
    }
    const QFileInfo fi(target);
    const QString dir = fi.isDir() ? target : fi.absolutePath();
    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

void ExplorerWidget::actionOpenInTerminal()
{
    openTerminalInDirectory(targetDirectoryForCreation());
}

void ExplorerWidget::openTerminalInDirectory(const QString &dir)
{
    const QString cleanDir = FileOps::normalizeCleanPath(dir);
    if (cleanDir.isEmpty() || !QFileInfo(cleanDir).isDir()) {
        return;
    }

#ifdef HAVE_KF6_TERMINAL_INTERFACE
    // Prefer Kate's built-in embedded Terminal panel (katekonsoleplugin)
    if (m_mainWindow && m_mainWindow->window()) {
        auto findKateAction = [this](const QString &name) -> QAction * {
            if (!m_mainWindow || !m_mainWindow->guiFactory()) {
                return nullptr;
            }
            const auto clients = m_mainWindow->guiFactory()->clients();
            for (KXMLGUIClient *client : clients) {
                if (!client || !client->actionCollection()) {
                    continue;
                }
                if (QAction *act = client->actionCollection()->action(name)) {
                    return act;
                }
            }
            return nullptr;
        };

        // Konsole::Part (implements TerminalInterface) is a direct QObject child of KateConsole
        // inside KateMainWindow, NOT a child of Konsole's internal QTabWidget.
        auto findActiveTerminal = [this]() -> QPair<TerminalInterface *, QWidget *> {
            if (!m_mainWindow || !m_mainWindow->window()) {
                return {nullptr, nullptr};
            }
            const auto allObjs = m_mainWindow->window()->findChildren<QObject *>();
            TerminalInterface *fallbackTi = nullptr;
            QWidget *fallbackHost = nullptr;
            for (QObject *obj : allObjs) {
                if (auto *ti = qobject_cast<TerminalInterface *>(obj)) {
                    QWidget *host = qobject_cast<QWidget *>(obj->parent());
                    if (host && host->isVisible()) {
                        return {ti, host};
                    }
                    if (!fallbackTi) {
                        fallbackTi = ti;
                        fallbackHost = host;
                    }
                }
            }
            return {fallbackTi, fallbackHost};
        };

        auto sendCdAndFocus = [cleanDir](TerminalInterface *term, QWidget *focusTarget) {
            if (!term) {
                return;
            }
            const QString curCwd = FileOps::normalizeCleanPath(term->currentWorkingDirectory());
            if (curCwd.isEmpty() || curCwd != cleanDir) {
                QString escaped = cleanDir;
                escaped.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
                term->sendInput(QStringLiteral(" cd '%1'\n").arg(escaped));
            }
            if (focusTarget) {
                focusTarget->setFocus();
            }
        };

        QPointer<QAction> toggleFocusAct = findKateAction(QStringLiteral("katekonsole_tools_toggle_focus"));
        QPointer<QAction> newTabAct = findKateAction(QStringLiteral("katekonsole_tools_new_tab"));
        auto [term, host] = findActiveTerminal();

        if (term || toggleFocusAct) {
            const bool panelVisible = host && host->isVisible();
            if (!panelVisible && toggleFocusAct) {
                toggleFocusAct->trigger();
                auto runner = std::make_shared<std::function<void(int)>>();
                *runner = [this, findActiveTerminal, sendCdAndFocus, newTabAct, runner](int remaining) {
                    auto [t, h] = findActiveTerminal();
                    if (t && t->terminalProcessId() > 0) {
                        if (t->foregroundProcessId() > 0 && newTabAct) {
                            newTabAct->trigger();
                            QTimer::singleShot(300, this, [findActiveTerminal, sendCdAndFocus]() {
                                auto [t2, h2] = findActiveTerminal();
                                sendCdAndFocus(t2, h2);
                            });
                        } else {
                            sendCdAndFocus(t, h);
                        }
                        return;
                    }
                    if (remaining > 0) {
                        QTimer::singleShot(150, this, [runner, remaining]() {
                            (*runner)(remaining - 1);
                        });
                    }
                };
                QTimer::singleShot(180, this, [runner]() {
                    (*runner)(12);
                });
                return;
            }

            if (term && term->terminalProcessId() > 0) {
                if (term->foregroundProcessId() > 0 && newTabAct) {
                    newTabAct->trigger();
                    QTimer::singleShot(300, this, [findActiveTerminal, sendCdAndFocus]() {
                        auto [t2, h2] = findActiveTerminal();
                        sendCdAndFocus(t2, h2);
                    });
                } else {
                    sendCdAndFocus(term, host);
                }
                return;
            }
        }
    }
#endif

    // Fallback: external terminal when Kate's built-in Terminal plugin is disabled
    if (!QStandardPaths::findExecutable(QStringLiteral("konsole")).isEmpty()) {
        QProcess::startDetached(QStringLiteral("konsole"), {QStringLiteral("--workdir"), cleanDir});
        return;
    }
    for (const QString &term : {QStringLiteral("xdg-terminal-exec"), QStringLiteral("kitty"), QStringLiteral("alacritty"), QStringLiteral("gnome-terminal")}) {
        if (!QStandardPaths::findExecutable(term).isEmpty()) {
            QProcess::startDetached(term, {}, cleanDir);
            return;
        }
    }
    showStatusWarning(QStringLiteral("No terminal emulator found (konsole)."));
}

void ExplorerWidget::actionRefresh()
{
    applyThemeToModel();
    m_gitTracker->refreshNow();
    if (!m_rootPath.isEmpty()) {
        // Re-sync filter/view gently
        m_proxy->invalidate();
    }
}

void ExplorerWidget::actionCollapseAll()
{
    m_tree->collapseAll();
}

void ExplorerWidget::actionGoUp()
{
    if (m_rootPath.isEmpty()) {
        return;
    }
    QDir dir(m_rootPath);
    if (dir.cdUp()) {
        setRootPath(dir.absolutePath(), true);
    }
}

void ExplorerWidget::actionToggleHidden(bool checked)
{
    m_showHidden = checked;
    m_fsModel->setFilter(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::AllDirs | (m_showHidden ? QDir::Hidden : QDir::Filters()));
    QSettings settings(QStringLiteral("kate-plugins"), QStringLiteral("kate-file-explorer"));
    settings.setValue(QStringLiteral("showHidden"), m_showHidden);
}
