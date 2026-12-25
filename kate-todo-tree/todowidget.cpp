#include "todowidget.h"

#include <KTextEditor/Cursor>
#include <KTextEditor/Document>
#include <KTextEditor/MainWindow>
#include <KTextEditor/View>

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMenu>
#include <QPalette>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace
{
constexpr int kFilePathRole = Qt::UserRole + 1;
constexpr int kLineRole = Qt::UserRole + 2;
constexpr int kColRole = Qt::UserRole + 3;
constexpr int kMessageRole = Qt::UserRole + 4;
constexpr int kRelPathRole = Qt::UserRole + 5;
} // namespace

TodoTreeWidget::TodoTreeWidget(KTextEditor::MainWindow *mainWindow, QWidget *parent)
    : QWidget(parent)
    , m_mainWindow(mainWindow)
{
    setObjectName(QStringLiteral("kateTodoTreeWidget"));

    m_scanner = new TodoScanner(this);
    connect(m_scanner, &TodoScanner::scanStarted, this, [this]() {
        m_titleLabel->setText(QStringLiteral("Escaneando…"));
    });
    connect(m_scanner, &TodoScanner::scanFinished, this, &TodoTreeWidget::onScanFinished);

    m_rescanDebounce.setSingleShot(true);
    m_rescanDebounce.setInterval(400);
    connect(&m_rescanDebounce, &QTimer::timeout, this, &TodoTreeWidget::refreshNow);

    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(4, 4, 4, 4);
    rootLayout->setSpacing(4);

    // Header row
    auto *header = new QHBoxLayout();
    header->setContentsMargins(2, 0, 2, 0);
    header->setSpacing(2);

    m_titleLabel = new QLabel(QStringLiteral("TODOs (0)"), this);
    QFont tf = m_titleLabel->font();
    tf.setBold(true);
    m_titleLabel->setFont(tf);
    header->addWidget(m_titleLabel, 1);

    auto makeBtn = [this, header](const QString &iconName, const QString &fallback, const QString &tip) {
        auto *btn = new QToolButton(this);
        const QIcon ic = QIcon::fromTheme(iconName);
        if (!ic.isNull()) {
            btn->setIcon(ic);
        } else {
            btn->setText(fallback);
        }
        btn->setAutoRaise(true);
        btn->setFocusPolicy(Qt::NoFocus);
        btn->setToolTip(tip);
        header->addWidget(btn);
        return btn;
    };

    m_groupModeBtn = makeBtn(QStringLiteral("view-group"), QStringLiteral("#"), QStringLiteral("Agrupar por etiqueta / por archivo"));
    m_groupModeBtn->setCheckable(true);
    connect(m_groupModeBtn, &QToolButton::toggled, this, [this](bool checked) {
        m_groupByTag = checked;
        rebuildTree();
    });

    auto *expandBtn = makeBtn(QStringLiteral("expand-all"), QStringLiteral("⊞"), QStringLiteral("Expandir todo"));
    connect(expandBtn, &QToolButton::clicked, this, [this]() {
        m_tree->expandAll();
    });

    auto *collapseBtn = makeBtn(QStringLiteral("collapse-all"), QStringLiteral("⊟"), QStringLiteral("Colapsar todo"));
    connect(collapseBtn, &QToolButton::clicked, this, [this]() {
        m_tree->collapseAll();
    });

    auto *refreshBtn = makeBtn(QStringLiteral("view-refresh"), QStringLiteral("↻"), QStringLiteral("Reescanear proyecto"));
    connect(refreshBtn, &QToolButton::clicked, this, &TodoTreeWidget::refreshNow);

    rootLayout->addLayout(header);

    // Tag filter pills
    auto *pillsRow = new QHBoxLayout();
    pillsRow->setContentsMargins(0, 0, 0, 0);
    pillsRow->setSpacing(3);

    const QStringList tags = {QString(), QStringLiteral("TODO"), QStringLiteral("FIXME"), QStringLiteral("BUG"), QStringLiteral("HACK"), QStringLiteral("NOTE")};
    for (const QString &tag : tags) {
        auto *btn = new QToolButton(this);
        btn->setText(tag.isEmpty() ? QStringLiteral("Todos") : tag);
        btn->setCheckable(true);
        btn->setChecked(tag.isEmpty());
        btn->setAutoRaise(true);
        btn->setFocusPolicy(Qt::NoFocus);
        btn->setStyleSheet(QStringLiteral(
            "QToolButton { font-size: 11px; padding: 2px 5px; border: 1px solid rgba(128,128,128,0.35); border-radius: 4px; }"
            "QToolButton:checked { background: rgba(61,174,233,0.28); border-color: rgba(61,174,233,0.75); font-weight: bold; }"));
        connect(btn, &QToolButton::clicked, this, [this, tag]() {
            m_activeTagFilter = tag;
            for (auto it = m_tagButtons.cbegin(); it != m_tagButtons.cend(); ++it) {
                it.value()->setChecked(it.key() == tag);
            }
            rebuildTree();
        });
        m_tagButtons.insert(tag, btn);
        pillsRow->addWidget(btn);
    }
    pillsRow->addStretch();
    rootLayout->addLayout(pillsRow);

    // Filter search box
    m_filterEdit = new QLineEdit(this);
    m_filterEdit->setPlaceholderText(QStringLiteral("Filtrar por texto o archivo…"));
    m_filterEdit->setClearButtonEnabled(true);
    connect(m_filterEdit, &QLineEdit::textChanged, this, [this]() {
        rebuildTree();
    });
    rootLayout->addWidget(m_filterEdit);

    // Tree view
    m_tree = new QTreeWidget(this);
    m_tree->setObjectName(QStringLiteral("kateTodoTreeView"));
    m_tree->setHeaderHidden(true);
    m_tree->setUniformRowHeights(true);
    m_tree->setAnimated(false);
    m_tree->setIndentation(16);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tree, &QTreeWidget::itemActivated, this, &TodoTreeWidget::onItemActivated);
    connect(m_tree, &QTreeWidget::itemClicked, this, &TodoTreeWidget::onItemActivated);
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, &TodoTreeWidget::onContextMenuRequested);
    rootLayout->addWidget(m_tree, 1);

    if (m_mainWindow) {
        connect(m_mainWindow, &KTextEditor::MainWindow::viewChanged, this, [this](KTextEditor::View *v) {
            connectToKateProjectPlugin();
            updateProjectFromContext(v);
            if (v && v->document()) {
                connect(v->document(), &KTextEditor::Document::documentSavedOrUploaded, this, [this]() {
                    m_rescanDebounce.start();
                }, Qt::UniqueConnection);
            }
        });
    }

    connectToKateProjectPlugin();
    updateProjectFromContext(m_mainWindow ? m_mainWindow->activeView() : nullptr);

    QTimer::singleShot(350, this, [this]() {
        connectToKateProjectPlugin();
        onKateProjectChanged();
    });
    QTimer::singleShot(1400, this, [this]() {
        connectToKateProjectPlugin();
        onKateProjectChanged();
    });
}

TodoTreeWidget::~TodoTreeWidget() = default;

void TodoTreeWidget::connectToKateProjectPlugin()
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

QString TodoTreeWidget::activeKateProjectBaseDir() const
{
    if (!m_kateProjectView) {
        return QString();
    }
    const QString baseDir = QDir::cleanPath(m_kateProjectView->property("projectBaseDir").toString());
    return (!baseDir.isEmpty() && QFileInfo(baseDir).isDir()) ? baseDir : QString();
}

QString TodoTreeWidget::detectProjectRootForFile(const QString &filePath)
{
    if (filePath.isEmpty()) {
        return QString();
    }
    QDir dir = QFileInfo(filePath).absoluteDir();
    const QString fallback = dir.absolutePath();
    for (int depth = 0; depth < 8; ++depth) {
        if (dir.exists(QStringLiteral(".git"))
            || dir.exists(QStringLiteral("pyproject.toml"))
            || dir.exists(QStringLiteral("CMakeLists.txt"))
            || dir.exists(QStringLiteral("package.json"))
            || dir.exists(QStringLiteral("Cargo.toml"))) {
            return dir.absolutePath();
        }
        if (!dir.cdUp()) {
            break;
        }
    }
    return fallback;
}

void TodoTreeWidget::onKateProjectChanged()
{
    connectToKateProjectPlugin();
    const QString projBase = activeKateProjectBaseDir();
    if (!projBase.isEmpty()) {
        setRootPath(projBase);
        return;
    }
    updateProjectFromContext(m_mainWindow ? m_mainWindow->activeView() : nullptr);
}

void TodoTreeWidget::updateProjectFromContext(KTextEditor::View *view)
{
    const QString kateProj = activeKateProjectBaseDir();
    if (!kateProj.isEmpty()) {
        setRootPath(kateProj);
        return;
    }
    if (view && view->document() && view->document()->url().isLocalFile()) {
        const QString root = detectProjectRootForFile(view->document()->url().toLocalFile());
        if (!root.isEmpty()) {
            setRootPath(root);
        }
    }
}

void TodoTreeWidget::setRootPath(const QString &rootPath)
{
    const QString clean = QDir::cleanPath(QFileInfo(rootPath).absoluteFilePath());
    if (clean.isEmpty() || !QFileInfo(clean).isDir() || clean == m_rootPath) {
        return;
    }
    m_rootPath = clean;
    refreshNow();
}

void TodoTreeWidget::refreshNow()
{
    if (m_rootPath.isEmpty()) {
        return;
    }
    m_scanner->scanAsync(m_rootPath);
}

void TodoTreeWidget::focusTree()
{
    m_tree->setFocus();
}

void TodoTreeWidget::onScanFinished(const QList<TodoItem> &items)
{
    m_allItems = items;
    rebuildTree();
}

void TodoTreeWidget::rebuildTree()
{
    m_tree->clear();
    const bool isDark = palette().color(QPalette::Base).lightness() < 128;
    const QString query = m_filterEdit->text().trimmed();

    QList<TodoItem> filtered;
    for (const auto &it : m_allItems) {
        if (!m_activeTagFilter.isEmpty() && it.tag != m_activeTagFilter) {
            continue;
        }
        if (!query.isEmpty()
            && !it.message.contains(query, Qt::CaseInsensitive)
            && !it.relPath.contains(query, Qt::CaseInsensitive)
            && !it.tag.contains(query, Qt::CaseInsensitive)) {
            continue;
        }
        filtered.append(it);
    }

    const QString projName = m_rootPath.isEmpty() ? QString() : QFileInfo(m_rootPath).fileName();
    m_titleLabel->setText(projName.isEmpty()
                              ? QStringLiteral("TODOs (%1)").arg(filtered.size())
                              : QStringLiteral("%1 · %2").arg(projName).arg(filtered.size()));
    m_titleLabel->setToolTip(m_rootPath);

    if (m_groupByTag) {
        QMap<QString, QList<TodoItem>> byTag;
        for (const auto &it : filtered) {
            byTag[it.tag].append(it);
        }
        for (auto it = byTag.cbegin(); it != byTag.cend(); ++it) {
            auto *group = new QTreeWidgetItem(m_tree);
            group->setText(0, QStringLiteral("%1 (%2)").arg(it.key()).arg(it.value().size()));
            QFont gf = group->font(0);
            gf.setBold(true);
            group->setFont(0, gf);
            group->setForeground(0, TodoScanner::colorForTag(it.key(), isDark));

            for (const auto &todo : it.value()) {
                auto *child = new QTreeWidgetItem(group);
                child->setText(0, QStringLiteral("%1:%2 — %3").arg(todo.relPath).arg(todo.line).arg(todo.message));
                child->setToolTip(0, QStringLiteral("%1:%2\n[%3] %4").arg(todo.filePath).arg(todo.line).arg(todo.tag, todo.message));
                child->setData(0, kFilePathRole, todo.filePath);
                child->setData(0, kRelPathRole, todo.relPath);
                child->setData(0, kLineRole, todo.line);
                child->setData(0, kColRole, todo.column);
                child->setData(0, kMessageRole, todo.message);
            }
            group->setExpanded(true);
        }
    } else {
        QMap<QString, QList<TodoItem>> byFile;
        for (const auto &it : filtered) {
            byFile[it.relPath].append(it);
        }
        for (auto it = byFile.cbegin(); it != byFile.cend(); ++it) {
            auto *group = new QTreeWidgetItem(m_tree);
            group->setIcon(0, QIcon::fromTheme(QStringLiteral("text-x-generic")));
            group->setText(0, QStringLiteral("%1 (%2)").arg(it.key()).arg(it.value().size()));
            QFont gf = group->font(0);
            gf.setBold(true);
            group->setFont(0, gf);

            for (const auto &todo : it.value()) {
                auto *child = new QTreeWidgetItem(group);
                child->setText(0, QStringLiteral("L%1 [%2] %3").arg(todo.line).arg(todo.tag, todo.message));
                child->setForeground(0, TodoScanner::colorForTag(todo.tag, isDark));
                child->setToolTip(0, QStringLiteral("%1:%2\n[%3] %4").arg(todo.filePath).arg(todo.line).arg(todo.tag, todo.message));
                child->setData(0, kFilePathRole, todo.filePath);
                child->setData(0, kRelPathRole, todo.relPath);
                child->setData(0, kLineRole, todo.line);
                child->setData(0, kColRole, todo.column);
                child->setData(0, kMessageRole, todo.message);
            }
            group->setExpanded(true);
        }
    }
}

void TodoTreeWidget::jumpToItem(QTreeWidgetItem *item)
{
    if (!item || !m_mainWindow) {
        return;
    }
    const QString filePath = item->data(0, kFilePathRole).toString();
    const int line = item->data(0, kLineRole).toInt();
    const int col = item->data(0, kColRole).toInt();
    if (filePath.isEmpty() || line <= 0) {
        return;
    }
    KTextEditor::View *view = m_mainWindow->openUrl(QUrl::fromLocalFile(filePath));
    if (view) {
        view->setCursorPosition(KTextEditor::Cursor(line - 1, qMax(0, col)));
        view->setFocus();
    }
}

void TodoTreeWidget::onItemActivated(QTreeWidgetItem *item, int /*column*/)
{
    if (item && item->parent()) {
        jumpToItem(item);
    }
}

void TodoTreeWidget::onContextMenuRequested(const QPoint &pos)
{
    QTreeWidgetItem *item = m_tree->itemAt(pos);
    QMenu menu(this);
    if (item && item->parent()) {
        const QString filePath = item->data(0, kFilePathRole).toString();
        const QString relPath = item->data(0, kRelPathRole).toString();
        const int line = item->data(0, kLineRole).toInt();
        const QString msg = item->data(0, kMessageRole).toString();

        menu.addAction(QIcon::fromTheme(QStringLiteral("go-jump")), QStringLiteral("Ir a la línea"), this, [this, item]() {
            jumpToItem(item);
        });
        menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy")), QStringLiteral("Copiar texto"), this, [msg]() {
            if (QApplication::clipboard()) {
                QApplication::clipboard()->setText(msg);
            }
        });
        menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy-path")), QStringLiteral("Copiar ruta:línea"), this, [relPath, filePath, line]() {
            if (QApplication::clipboard()) {
                const QString loc = QStringLiteral("%1:%2").arg(relPath.isEmpty() ? filePath : relPath).arg(line);
                QApplication::clipboard()->setText(loc);
            }
        });
        menu.addSeparator();
    }
    menu.addAction(QIcon::fromTheme(QStringLiteral("view-refresh")), QStringLiteral("Reescanear proyecto"), this, &TodoTreeWidget::refreshNow);
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}
