#include "gitlenswidget.h"

#include "aicommitgenerator.h"
#include "blameparser.h"
#include "gitdelegates.h"
#include "gitdiffwidget.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStyledItemDelegate>
#include <QTabWidget>
#include <QThread>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>
#include <functional>
#include <map>
#include <memory>

namespace {

using namespace GitLensRoles;

QColor blendColors(const QColor &a, const QColor &b, qreal t)
{
    const qreal k = qBound<qreal>(0.0, t, 1.0);
    return QColor::fromRgbF(a.redF() * (1.0 - k) + b.redF() * k,
                            a.greenF() * (1.0 - k) + b.greenF() * k,
                            a.blueF() * (1.0 - k) + b.blueF() * k);
}

QIcon makeSparklesIcon(const QColor &color, bool busy = false, int phase = 0)
{
    QIcon icon;
    const auto renderSize = [&](int sz) {
        QPixmap pm(sz * 2, sz * 2);
        pm.setDevicePixelRatio(2.0);
        pm.fill(Qt::transparent);

        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.scale(sz / 16.0, sz / 16.0);

        auto drawFourPointStar = [&](qreal cx, qreal cy, qreal outerR, qreal innerR, const QColor &c) {
            QPainterPath star;
            star.moveTo(cx, cy - outerR);
            star.quadTo(cx + innerR, cy - innerR, cx + outerR, cy);
            star.quadTo(cx + innerR, cy + innerR, cx, cy + outerR);
            star.quadTo(cx - innerR, cy + innerR, cx - outerR, cy);
            star.quadTo(cx - innerR, cy - innerR, cx, cy - outerR);
            star.closeSubpath();
            p.setPen(Qt::NoPen);
            p.setBrush(c);
            p.drawPath(star);
        };

        if (busy) {
            // Subtle animated sparkle pulse while generating
            const qreal alphas[3] = {
                (phase % 3 == 0) ? 1.0 : 0.45,
                (phase % 3 == 1) ? 1.0 : 0.45,
                (phase % 3 == 2) ? 1.0 : 0.45,
            };
            QColor c0 = color;
            c0.setAlphaF(alphas[0]);
            QColor c1 = color;
            c1.setAlphaF(alphas[1]);
            QColor c2 = color;
            c2.setAlphaF(alphas[2]);
            drawFourPointStar(7.0, 8.2, 5.2, 0.9, c0);
            drawFourPointStar(12.6, 3.6, 2.6, 0.45, c1);
            drawFourPointStar(12.8, 12.2, 2.0, 0.35, c2);
        } else {
            drawFourPointStar(6.8, 8.2, 5.2, 0.9, color);
            QColor secondary = color;
            secondary.setAlphaF(0.88);
            drawFourPointStar(12.6, 3.6, 2.5, 0.45, secondary);
            drawFourPointStar(12.6, 12.2, 1.9, 0.35, secondary);
        }

        icon.addPixmap(pm);
    };
    renderSize(16);
    renderSize(20);
    return icon;
}

struct CompactTreeNode {
    QString name;
    std::map<QString, std::unique_ptr<CompactTreeNode>> dirs;
    struct FileLeaf {
        QString relPath;
        QString fileName;
        QString status;
        bool staged = false;
        bool untracked = false;
        int insertions = 0;
        int deletions = 0;
        QString oldPath;
    };
    QList<FileLeaf> files;

    int totalFiles() const
    {
        int n = files.size();
        for (const auto &kv : dirs) {
            n += kv.second->totalFiles();
        }
        return n;
    }
};

void insertIntoCompactTree(CompactTreeNode &root,
                           const QString &relPath,
                           const QString &status,
                           bool staged,
                           bool untracked,
                           int insertions = 0,
                           int deletions = 0,
                           const QString &oldPath = {})
{
    const QStringList parts = relPath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (parts.isEmpty()) {
        return;
    }
    CompactTreeNode *cur = &root;
    for (int i = 0; i + 1 < parts.size(); ++i) {
        const QString &seg = parts.at(i);
        auto it = cur->dirs.find(seg);
        if (it == cur->dirs.end()) {
            auto node = std::make_unique<CompactTreeNode>();
            node->name = seg;
            cur = cur->dirs.emplace(seg, std::move(node)).first->second.get();
        } else {
            cur = it->second.get();
        }
    }
    cur->files.append({relPath, parts.last(), status, staged, untracked, insertions, deletions, oldPath});
}

void populateCompactTreeItems(QTreeWidgetItem *parent, const CompactTreeNode &node, QTreeWidget *topTree = nullptr)
{
    for (const auto &kv : node.dirs) {
        // Compact single-child intermediate folders (VS Code explorer.compactFolders)
        const CompactTreeNode *cur = kv.second.get();
        QString compactLabel = cur->name;
        while (cur->files.isEmpty() && cur->dirs.size() == 1) {
            cur = cur->dirs.cbegin()->second.get();
            compactLabel += QLatin1Char('/') + cur->name;
        }
        auto *folderItem = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(topTree);
        folderItem->setData(0, ItemKind, QStringLiteral("folder"));
        folderItem->setData(0, ItemDisplay, compactLabel);
        folderItem->setData(0, ItemCount, cur->totalFiles());
        folderItem->setToolTip(0, compactLabel);
        populateCompactTreeItems(folderItem, *cur);
    }

    for (const auto &f : node.files) {
        auto *fileItem = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(topTree);
        fileItem->setData(0, ItemKind, QStringLiteral("file"));
        fileItem->setData(0, ItemPath, f.relPath);
        fileItem->setData(0, ItemDisplay, f.fileName);
        fileItem->setData(0, ItemSubtext, QString()); // Path already shown by parent folder
        fileItem->setData(0, ItemStatus, f.status);
        fileItem->setData(0, ItemStaged, f.staged);
        fileItem->setData(0, ItemUntracked, f.untracked);
        if (f.insertions > 0) {
            fileItem->setData(0, ItemIns, f.insertions);
        }
        if (f.deletions > 0) {
            fileItem->setData(0, ItemDel, f.deletions);
        }
        fileItem->setToolTip(0, f.oldPath.isEmpty() ? f.relPath : QStringLiteral("%1 → %2").arg(f.oldPath, f.relPath));
    }
}

QColor statusBadgeColor(const QString &status)
{
    if (status == QLatin1String("A") || status == QLatin1String("?") || status == QLatin1String("U")) {
        return QColor(QStringLiteral("#34d399"));
    }
    if (status == QLatin1String("D")) {
        return QColor(QStringLiteral("#f87171"));
    }
    if (status == QLatin1String("R") || status == QLatin1String("C")) {
        return QColor(QStringLiteral("#a78bfa"));
    }
    return QColor(QStringLiteral("#fbbf24"));
}

QIcon makeCommitEyeIcon(const QColor &color)
{
    QIcon ic;
    QPixmap pm(32, 32);
    pm.setDevicePixelRatio(2.0);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    QPainterPath eye;
    eye.moveTo(1.5, 8.0);
    eye.cubicTo(4.2, 3.6, 11.8, 3.6, 14.5, 8.0);
    eye.cubicTo(11.8, 12.4, 4.2, 12.4, 1.5, 8.0);
    p.setPen(QPen(color, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawPath(eye);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawEllipse(QPointF(8.0, 8.0), 2.2, 2.2);
    ic.addPixmap(pm);
    return ic;
}

// Custom delegate painting a VS Code GitLens / Git Graph lane column + ref badges + commit summary/meta + Eye button
class CommitGraphDelegate : public QStyledItemDelegate {
public:
    CommitGraphDelegate(const QList<GitCommit> *commits,
                        const QList<GitGraphRow> *graphRows,
                        std::function<void(int)> openDiffCb,
                        QObject *parent = nullptr)
        : QStyledItemDelegate(parent)
        , m_commits(commits)
        , m_graphRows(graphRows)
        , m_openDiffCb(std::move(openDiffCb))
    {
    }

    static QRect eyeButtonRect(const QRect &rowRect)
    {
        constexpr int btnSz = 22;
        return QRect(rowRect.right() - btnSz - 6, rowRect.top() + 3, btnSz, btnSz);
    }

    void setThemeColors(const QColor &fg, const QColor &bg, const QColor &accent, bool isDark)
    {
        m_fg = fg;
        m_bg = bg;
        m_accent = accent;
        m_isDark = isDark;
    }

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        Q_UNUSED(index);
        const int h = std::max(44, option.fontMetrics.height() * 2 + 12);
        return QSize(option.rect.width(), h);
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        if (!painter || !m_commits || !m_graphRows) {
            return;
        }
        const int rowIdx = index.data(CommitIndex).toInt();
        if (rowIdx < 0 || rowIdx >= m_commits->size()) {
            return;
        }

        const GitCommit &c = m_commits->at(rowIdx);
        const bool hasGraph = (rowIdx < m_graphRows->size());

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);

        const QRect r = option.rect;
        if (option.state.testFlag(QStyle::State_Selected)) {
            QColor sel = m_accent;
            sel.setAlpha(m_isDark ? 48 : 38);
            painter->fillRect(r, sel);
            painter->fillRect(QRect(r.left(), r.top(), 3, r.height()), m_accent);
        } else if (option.state.testFlag(QStyle::State_MouseOver)) {
            QColor hov = m_fg;
            hov.setAlpha(18);
            painter->fillRect(r, hov);
        }

        constexpr int kLaneSpacing = 12;
        int graphWidth = 10;
        if (hasGraph) {
            const GitGraphRow &g = m_graphRows->at(rowIdx);
            const int visibleLanes = std::min(7, g.maxLane + 1);
            graphWidth = 14 + visibleLanes * kLaneSpacing;

            const qreal cy = r.top() + r.height() * 0.5;
            const auto laneX = [&](int lane) -> qreal {
                return r.left() + 12.0 + std::min(lane, 7) * kLaneSpacing;
            };

            for (const auto &in : g.incomingLanes) {
                const qreal x = laneX(in.first);
                painter->setPen(QPen(GitGraphLayout::colorForIndex(in.second), 1.8, Qt::SolidLine, Qt::RoundCap));
                painter->drawLine(QPointF(x, r.top()), QPointF(x, cy));
            }

            for (const GitGraphEdge &e : g.outgoingEdges) {
                const qreal x1 = laneX(e.fromLane);
                const qreal x2 = laneX(e.toLane);
                painter->setPen(QPen(GitGraphLayout::colorForIndex(e.colorIndex), 1.8, Qt::SolidLine, Qt::RoundCap));
                if (e.fromLane == e.toLane) {
                    painter->drawLine(QPointF(x1, cy), QPointF(x2, r.bottom() + 1.0));
                } else {
                    QPainterPath path;
                    path.moveTo(x1, cy);
                    const qreal mid = (cy + r.bottom()) * 0.5;
                    path.cubicTo(x1, mid, x2, mid, x2, r.bottom() + 1.0);
                    painter->setBrush(Qt::NoBrush);
                    painter->drawPath(path);
                }
            }

            const qreal cx = laneX(g.lane);
            const QColor nodeCol = GitGraphLayout::colorForIndex(g.colorIndex);
            if (g.isMerge) {
                painter->setBrush(m_bg);
                painter->setPen(QPen(nodeCol, 2.2));
                painter->drawEllipse(QPointF(cx, cy), 4.2, 4.2);
            } else {
                painter->setBrush(nodeCol);
                painter->setPen(QPen(m_bg, 1.4));
                painter->drawEllipse(QPointF(cx, cy), 4.0, 4.0);
            }
        }

        const int textLeft = r.left() + graphWidth + 2;
        const bool showEye = option.state.testFlag(QStyle::State_Selected) || option.state.testFlag(QStyle::State_MouseOver);
        const QRect eyeR = eyeButtonRect(r);
        const int textRight = r.right() - 8;
        const int topTextRight = showEye ? (eyeR.left() - 6) : textRight;
        const int topHalfH = r.height() / 2;

        int curX = textLeft;
        QFont pillFont = option.font;
        if (pillFont.pointSizeF() > 2.0) {
            pillFont.setPointSizeF(std::max(7.5, pillFont.pointSizeF() * 0.88));
        }
        pillFont.setBold(true);
        const QFontMetrics pillFm(pillFont);

        int shownPills = 0;
        for (const QString &ref : c.refs) {
            if (shownPills >= 2 || curX > textRight - 80) {
                break;
            }
            QString label = ref;
            QColor pillCol = QColor(QStringLiteral("#38bdf8"));
            if (label.startsWith(QLatin1String("HEAD -> "))) {
                label = label.mid(8);
                pillCol = QColor(QStringLiteral("#22c55e"));
            } else if (label.startsWith(QLatin1String("tag: "))) {
                label = label.mid(5);
                pillCol = QColor(QStringLiteral("#f59e0b"));
            } else if (label == QLatin1String("HEAD")) {
                pillCol = QColor(QStringLiteral("#f97316"));
            }
            const QString elidedPill = pillFm.elidedText(label, Qt::ElideRight, 95);
            const int pw = pillFm.horizontalAdvance(elidedPill) + 10;
            const int ph = pillFm.height() + 2;
            const QRectF pr(curX, r.top() + (topHalfH - ph) * 0.5 + 1.0, pw, ph);

            QColor pillBg = pillCol;
            pillBg.setAlpha(m_isDark ? 48 : 34);
            painter->setBrush(pillBg);
            painter->setPen(QPen(pillCol, 1.0));
            painter->drawRoundedRect(pr, 4.0, 4.0);
            painter->setFont(pillFont);
            painter->setPen(m_isDark ? pillCol.lighter(135) : pillCol.darker(145));
            painter->drawText(pr, Qt::AlignCenter, elidedPill);

            curX += pw + 5;
            ++shownPills;
        }

        QFont sumFont = option.font;
        sumFont.setBold(true);
        painter->setFont(sumFont);
        painter->setPen(m_fg);
        const QFontMetrics sumFm(sumFont);
        const int sumAvail = std::max(20, topTextRight - curX);
        painter->drawText(QRect(curX, r.top() + 3, sumAvail, topHalfH),
                          Qt::AlignLeft | Qt::AlignVCenter,
                          sumFm.elidedText(c.summary, Qt::ElideRight, sumAvail));

        // Actionable Eye icon button on hovered/selected commit row to open full diff in editor tab
        if (showEye) {
            QColor btnBg = m_accent;
            btnBg.setAlpha(option.state.testFlag(QStyle::State_Selected) ? 48 : 30);
            QColor btnBorder = m_accent;
            btnBorder.setAlpha(120);
            painter->setBrush(btnBg);
            painter->setPen(QPen(btnBorder, 1.0));
            painter->drawRoundedRect(eyeR, 4.0, 4.0);
            makeCommitEyeIcon(m_fg).paint(painter, eyeR.adjusted(3, 3, -3, -3));
        }

        QFont metaFont = option.font;
        if (metaFont.pointSizeF() > 2.0) {
            metaFont.setPointSizeF(std::max(8.0, metaFont.pointSizeF() * 0.92));
        }
        const QFontMetrics metaFm(metaFont);
        QFont shaFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        if (metaFont.pointSizeF() > 2.0) {
            shaFont.setPointSizeF(metaFont.pointSizeF());
        }
        const QFontMetrics shaFm(shaFont);
        const int shaW = shaFm.horizontalAdvance(c.shortHash) + 8;

        QColor shaCol = m_accent;
        shaCol.setAlpha(210);
        painter->setFont(shaFont);
        painter->setPen(shaCol);
        painter->drawText(QRect(textRight - shaW, r.top() + topHalfH - 1, shaW, r.height() - topHalfH),
                          Qt::AlignRight | Qt::AlignVCenter,
                          c.shortHash);

        QColor metaCol = m_fg;
        metaCol.setAlpha(155);
        painter->setFont(metaFont);
        painter->setPen(metaCol);
        const QString metaStr = QStringLiteral("%1 · %2").arg(c.author, formatGitRelativeAge(c.timestamp));
        const int metaAvail = std::max(20, textRight - textLeft - shaW - 6);
        painter->drawText(QRect(textLeft, r.top() + topHalfH - 1, metaAvail, r.height() - topHalfH),
                          Qt::AlignLeft | Qt::AlignVCenter,
                          metaFm.elidedText(metaStr, Qt::ElideRight, metaAvail));

        QColor sep = m_fg;
        sep.setAlpha(18);
        painter->fillRect(QRect(textLeft, r.bottom(), r.width() - graphWidth, 1), sep);

        painter->restore();
    }

    bool editorEvent(QEvent *event, QAbstractItemModel *model, const QStyleOptionViewItem &option, const QModelIndex &index) override
    {
        if (event && event->type() == QEvent::MouseButtonRelease && m_openDiffCb) {
            auto *me = static_cast<QMouseEvent *>(event);
            if (me->button() == Qt::LeftButton && eyeButtonRect(option.rect).contains(me->pos())) {
                const int rowIdx = index.data(CommitIndex).toInt();
                m_openDiffCb(rowIdx);
                return true;
            }
        }
        return QStyledItemDelegate::editorEvent(event, model, option, index);
    }

private:
    const QList<GitCommit> *m_commits = nullptr;
    const QList<GitGraphRow> *m_graphRows = nullptr;
    std::function<void(int)> m_openDiffCb;
    QColor m_fg = QColor(QStringLiteral("#dbe4f0"));
    QColor m_bg = QColor(QStringLiteral("#0f1419"));
    QColor m_accent = QColor(QStringLiteral("#4fc1ff"));
    bool m_isDark = true;
};

} // namespace

GitLensWidget::GitLensWidget(QWidget *parent)
    : QWidget(parent)
{
    m_pool.setMaxThreadCount(qBound(2, QThread::idealThreadCount() / 2, 4));
    setupUi();

    m_gitWatchDebounce.setSingleShot(true);
    m_gitWatchDebounce.setInterval(350);
    connect(&m_gitWatchDebounce, &QTimer::timeout, this, [this]() {
        watchGitDir(m_repoRoot);
        refreshAll();
    });
    connect(&m_gitWatcher, &QFileSystemWatcher::fileChanged, this, [this]() { m_gitWatchDebounce.start(); });
    connect(&m_gitWatcher, &QFileSystemWatcher::directoryChanged, this, [this]() { m_gitWatchDebounce.start(); });

    m_filterDebounce.setSingleShot(true);
    m_filterDebounce.setInterval(260);
    connect(&m_filterDebounce, &QTimer::timeout, this, &GitLensWidget::refreshCommits);

    m_lineHistoryDebounce.setSingleShot(true);
    m_lineHistoryDebounce.setInterval(350);
    connect(&m_lineHistoryDebounce, &QTimer::timeout, this, [this]() {
        if (m_lineModeBtn && m_lineModeBtn->isChecked() && m_tabs->currentIndex() == 2) {
            refreshFileHistory();
        }
    });

    m_toastTimer.setSingleShot(true);
    m_toastTimer.setInterval(3200);
    connect(&m_toastTimer, &QTimer::timeout, this, [this]() {
        if (m_toastLbl) {
            m_toastLbl->clear();
            m_toastLbl->setVisible(false);
        }
    });

    m_aiGenerator = new AiCommitGenerator(this);
    connect(m_aiGenerator, &AiCommitGenerator::busyChanged, this, [this](bool) {
        updateAiCommitButtonUi();
    });
    connect(m_aiGenerator, &AiCommitGenerator::generated, this, [this](const QString &msg, const QString &, const QString &model, bool stagedOnly) {
        if (m_commitMsgEdit) {
            m_commitMsgEdit->setText(msg);
            m_commitMsgEdit->setFocus();
            m_commitMsgEdit->selectAll();
        }
        const QString tag = model.isEmpty() ? QStringLiteral("AI") : model;
        if (stagedOnly) {
            showToast(QStringLiteral("AI commit message ready (%1)").arg(tag));
        } else {
            showToast(QStringLiteral("AI summary from working changes (%1) — stage files to commit").arg(tag));
        }
    });
    connect(m_aiGenerator, &AiCommitGenerator::failed, this, [this](const QString &err) {
        showToast(err, true);
    });

    m_aiAnimTimer.setInterval(180);
    connect(&m_aiAnimTimer, &QTimer::timeout, this, [this]() {
        m_aiAnimPhase = (m_aiAnimPhase + 1) % 3;
        if (m_aiCommitBtn) {
            m_aiCommitBtn->setIcon(makeSparklesIcon(m_accentCol, true, m_aiAnimPhase));
        }
    });

    applyStylesheet();
    updateAiCommitButtonUi();
}

GitLensWidget::~GitLensWidget()
{
    ++m_repoGen;
    ++m_commitGen;
    ++m_historyGen;
    ++m_detailGen;
    ++m_aiGen;
    if (m_aiGenerator) {
        m_aiGenerator->cancel();
    }
    m_pool.waitForDone(2000);
}

void GitLensWidget::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (m_repoRoot.isEmpty()) {
        Q_EMIT detectRepoRequested();
    } else {
        refreshStatus();
        if (m_commits.isEmpty() && !m_summary.unbornHead) {
            refreshCommits();
        }
    }
}

void GitLensWidget::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (!m_applyingStyle && event
        && (event->type() == QEvent::ApplicationPaletteChange || event->type() == QEvent::FontChange)) {
        QTimer::singleShot(0, this, [this]() { applyTheme(KSyntaxHighlighting::Theme{}); });
    }
}

bool GitLensWidget::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_commitMsgEdit && m_commitInputFrame && event) {
        if (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut) {
            m_commitInputFrame->setProperty("focused", event->type() == QEvent::FocusIn);
            m_commitInputFrame->style()->unpolish(m_commitInputFrame);
            m_commitInputFrame->style()->polish(m_commitInputFrame);
        }
    }
    return QWidget::eventFilter(watched, event);
}

void GitLensWidget::watchGitDir(const QString &repoRoot)
{
    if (!m_gitWatcher.files().isEmpty()) {
        m_gitWatcher.removePaths(m_gitWatcher.files());
    }
    if (!m_gitWatcher.directories().isEmpty()) {
        m_gitWatcher.removePaths(m_gitWatcher.directories());
    }
    if (repoRoot.isEmpty()) {
        return;
    }
    const QDir gitDir(QDir(repoRoot).filePath(QStringLiteral(".git")));
    if (!gitDir.exists()) {
        return;
    }
    for (const QString &f : {QStringLiteral("HEAD"), QStringLiteral("index"), QStringLiteral("MERGE_HEAD")}) {
        const QString p = gitDir.filePath(f);
        if (QFileInfo::exists(p)) {
            m_gitWatcher.addPath(p);
        }
    }
    const QString refsHeads = gitDir.filePath(QStringLiteral("refs/heads"));
    if (QDir(refsHeads).exists()) {
        m_gitWatcher.addPath(refsHeads);
    }
}

void GitLensWidget::setupUi()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ── Repository Header (2 clean compact rows: Repo/Branch + Direct Fetch/Pull/Push/Blame) ──
    m_headerBar = new QWidget(this);
    m_headerBar->setObjectName(QStringLiteral("GitLensHeader"));
    auto *hdrVBox = new QVBoxLayout(m_headerBar);
    hdrVBox->setContentsMargins(8, 6, 8, 5);
    hdrVBox->setSpacing(5);

    auto *hb = new QHBoxLayout();
    hb->setContentsMargins(0, 0, 0, 0);
    hb->setSpacing(5);

    m_repoBranchBtn = new QToolButton(m_headerBar);
    m_repoBranchBtn->setObjectName(QStringLiteral("GitBranchPill"));
    m_repoBranchBtn->setText(QStringLiteral("Open Git Repo…"));
    m_repoBranchBtn->setToolTip(QStringLiteral("Click to open or switch Git repository"));
    m_repoBranchBtn->setCursor(Qt::PointingHandCursor);
    QFont bf = m_repoBranchBtn->font();
    bf.setBold(true);
    m_repoBranchBtn->setFont(bf);
    connect(m_repoBranchBtn, &QToolButton::clicked, this, &GitLensWidget::openRepoDialog);
    hb->addWidget(m_repoBranchBtn);

    m_aheadBehindPill = new QLabel(m_headerBar);
    m_aheadBehindPill->setObjectName(QStringLiteral("GitAheadBehindPill"));
    m_aheadBehindPill->setVisible(false);
    hb->addWidget(m_aheadBehindPill);

    m_dirtyPill = new QLabel(m_headerBar);
    m_dirtyPill->setObjectName(QStringLiteral("GitDirtyPill"));
    m_dirtyPill->setVisible(false);
    hb->addWidget(m_dirtyPill);

    hb->addStretch(1);

    m_blameGutterBtn = new QToolButton(m_headerBar);
    m_blameGutterBtn->setAutoRaise(true);
    m_blameGutterBtn->setCheckable(true);
    m_blameGutterBtn->setIcon(QIcon::fromTheme(QStringLiteral("view-history")));
    m_blameGutterBtn->setText(QStringLiteral("Blame"));
    m_blameGutterBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_blameGutterBtn->setToolTip(QStringLiteral("Toggle File Blame Heatmap gutter (Alt+Shift+B)"));
    connect(m_blameGutterBtn, &QToolButton::clicked, this, &GitLensWidget::toggleBlameGutterRequested);
    hb->addWidget(m_blameGutterBtn);

    m_refreshBtn = new QToolButton(m_headerBar);
    m_refreshBtn->setAutoRaise(true);
    m_refreshBtn->setIcon(QIcon::fromTheme(QStringLiteral("view-refresh")));
    m_refreshBtn->setToolTip(QStringLiteral("Detect repository & refresh Kate GitStudio"));
    connect(m_refreshBtn, &QToolButton::clicked, this, [this]() {
        m_userPinned = false;
        Q_EMIT detectRepoRequested();
        refreshAll();
    });
    hb->addWidget(m_refreshBtn);
    hdrVBox->addLayout(hb);

    // Direct unified segmented Fetch | Pull | Push bar (full width, monochrome icons, zero floating gaps)
    auto *syncFrame = new QFrame(m_headerBar);
    syncFrame->setObjectName(QStringLiteral("GitSyncBar"));
    auto *remoteBar = new QHBoxLayout(syncFrame);
    remoteBar->setContentsMargins(0, 0, 0, 0);
    remoteBar->setSpacing(0);
    auto makeRemoteBtn = [syncFrame](const QString &icon, const QString &fallbackIcon, const QString &label, const QString &tip, const QString &objName) {
        auto *b = new QToolButton(syncFrame);
        b->setObjectName(objName);
        b->setAutoRaise(false);
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        b->setFixedHeight(25);
        QIcon ic = QIcon::fromTheme(icon);
        if (ic.isNull()) {
            ic = QIcon::fromTheme(fallbackIcon);
        }
        b->setIcon(ic);
        b->setIconSize(QSize(14, 14));
        b->setText(label);
        b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        b->setToolTip(tip);
        b->setCursor(Qt::PointingHandCursor);
        return b;
    };

    m_fetchBtn = makeRemoteBtn(QStringLiteral("download"), QStringLiteral("view-refresh"), QStringLiteral("Fetch"), QStringLiteral("Fetch from remote (git fetch)"), QStringLiteral("GitSyncLeft"));
    connect(m_fetchBtn, &QToolButton::clicked, this, [this]() { doRemoteOp(QStringLiteral("fetch")); });
    remoteBar->addWidget(m_fetchBtn, 1);

    m_pullBtn = makeRemoteBtn(QStringLiteral("vcs-pull"), QStringLiteral("go-down"), QStringLiteral("Pull"), QStringLiteral("Pull from remote (git pull)"), QStringLiteral("GitSyncMid"));
    connect(m_pullBtn, &QToolButton::clicked, this, [this]() { doRemoteOp(QStringLiteral("pull")); });
    remoteBar->addWidget(m_pullBtn, 1);

    m_pushBtn = makeRemoteBtn(QStringLiteral("vcs-push"), QStringLiteral("go-up"), QStringLiteral("Push"), QStringLiteral("Push to remote (git push)"), QStringLiteral("GitSyncRight"));
    connect(m_pushBtn, &QToolButton::clicked, this, [this]() { doRemoteOp(QStringLiteral("push")); });
    remoteBar->addWidget(m_pushBtn, 1);
    hdrVBox->addWidget(syncFrame);

    root->addWidget(m_headerBar);

    m_toastLbl = new QLabel(this);
    m_toastLbl->setObjectName(QStringLiteral("GitLensToast"));
    m_toastLbl->setWordWrap(true);
    m_toastLbl->setVisible(false);
    root->addWidget(m_toastLbl);

    // ── Main Tabs: 0=Changes, 1=Commits, 2=History, 3=Refs ──────────────────
    m_tabs = new QTabWidget(this);
    m_tabs->setDocumentMode(true);
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int idx) {
        if (idx == 0) {
            refreshStatus();
        } else if (idx == 1 && (m_commitsDirty || m_commits.isEmpty())) {
            refreshCommits();
        } else if (idx == 2 && (m_historyDirty || m_fileHistory.isEmpty())) {
            refreshFileHistory();
        } else if (idx == 3 && m_refsDirty) {
            refreshRefs();
        }
    });

    // ── Tab 1: Commits (Graph + Changed Files; Eye button opens full diff tab) ──
    auto *commitsTab = new QWidget(m_tabs);
    auto *commitsLayout = new QVBoxLayout(commitsTab);
    commitsLayout->setContentsMargins(0, 4, 0, 0);
    commitsLayout->setSpacing(4);

    auto *filterRow = new QHBoxLayout();
    filterRow->setContentsMargins(6, 0, 6, 0);
    filterRow->setSpacing(6);
    m_commitFilter = new QLineEdit(commitsTab);
    m_commitFilter->setPlaceholderText(QStringLiteral("Filter commits (message, author, SHA)…"));
    m_commitFilter->setClearButtonEnabled(true);
    connect(m_commitFilter, &QLineEdit::textChanged, this, [this]() { m_filterDebounce.start(); });
    filterRow->addWidget(m_commitFilter, 1);

    m_allBranchesChk = new QCheckBox(QStringLiteral("All"), commitsTab);
    m_allBranchesChk->setToolTip(QStringLiteral("Show commits from all branches"));
    m_allBranchesChk->setChecked(true);
    connect(m_allBranchesChk, &QCheckBox::toggled, this, &GitLensWidget::refreshCommits);
    filterRow->addWidget(m_allBranchesChk);
    commitsLayout->addLayout(filterRow);

    m_commitsEmptyLbl = new QLabel(commitsTab);
    m_commitsEmptyLbl->setWordWrap(true);
    m_commitsEmptyLbl->setAlignment(Qt::AlignCenter);
    m_commitsEmptyLbl->setContentsMargins(14, 18, 14, 18);
    m_commitsEmptyLbl->setVisible(false);
    commitsLayout->addWidget(m_commitsEmptyLbl);

    auto *commitSplit = new QSplitter(Qt::Vertical, commitsTab);

    m_commitsList = new QListWidget(commitSplit);
    m_commitsList->setObjectName(QStringLiteral("GitCommitsList"));
    m_commitsList->setUniformItemSizes(true);
    m_commitsList->setMouseTracking(true);
    m_commitsList->setFrameShape(QFrame::NoFrame);
    m_commitsList->setItemDelegate(new CommitGraphDelegate(
        &m_commits,
        &m_graphRows,
        [this](int rowIdx) {
            if (rowIdx >= 0 && rowIdx < m_commits.size()) {
                openCommitDiffInTab(m_commits.at(rowIdx).hash);
            }
        },
        m_commitsList));
    m_commitsList->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_commitsList, &QListWidget::currentRowChanged, this, &GitLensWidget::onCommitSelected);
    connect(m_commitsList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
        if (!item) {
            return;
        }
        const int idx = item->data(CommitIndex).toInt();
        if (idx >= 0 && idx < m_commits.size()) {
            openCommitDiffInTab(m_commits.at(idx).hash);
        }
    });
    connect(m_commitsList, &QWidget::customContextMenuRequested, this, &GitLensWidget::showCommitContextMenu);

    // Commit Changed Files container (bottom half of Commits tab; clicking a file or the Eye button opens full diff tab in editor)
    auto *commitFilesBox = new QWidget(commitSplit);
    auto *commitFilesLay = new QVBoxLayout(commitFilesBox);
    commitFilesLay->setContentsMargins(0, 0, 0, 0);
    commitFilesLay->setSpacing(2);

    auto *cfBar = new QHBoxLayout();
    cfBar->setContentsMargins(6, 3, 6, 2);
    cfBar->setSpacing(4);

    m_commitFilesCountLbl = new QLabel(QStringLiteral("Files"), commitFilesBox);
    QFont cfFont = m_commitFilesCountLbl->font();
    cfFont.setBold(true);
    m_commitFilesCountLbl->setFont(cfFont);
    cfBar->addWidget(m_commitFilesCountLbl);

    m_commitFilesFilterEdit = new QLineEdit(commitFilesBox);
    m_commitFilesFilterEdit->setPlaceholderText(QStringLiteral("Filter commit files…"));
    m_commitFilesFilterEdit->setClearButtonEnabled(true);
    connect(m_commitFilesFilterEdit, &QLineEdit::textChanged, this, &GitLensWidget::populateCommitFilesTree);
    cfBar->addWidget(m_commitFilesFilterEdit, 1);

    m_commitFilesFullDiffBtn = new QToolButton(commitFilesBox);
    m_commitFilesFullDiffBtn->setAutoRaise(true);
    m_commitFilesFullDiffBtn->setIcon(makeCommitEyeIcon(m_fgCol));
    m_commitFilesFullDiffBtn->setToolTip(QStringLiteral("Open full commit diff in editor tab"));
    m_commitFilesFullDiffBtn->setCursor(Qt::PointingHandCursor);
    m_commitFilesFullDiffBtn->setVisible(false);
    connect(m_commitFilesFullDiffBtn, &QToolButton::clicked, this, [this]() {
        if (!m_currentCommitDetails.commit.hash.isEmpty()) {
            openCommitDiffInTab(m_currentCommitDetails.commit.hash);
        }
    });
    cfBar->addWidget(m_commitFilesFullDiffBtn);

    m_commitFilesCollapseBtn = new QToolButton(commitFilesBox);
    m_commitFilesCollapseBtn->setAutoRaise(true);
    m_commitFilesCollapseBtn->setIcon(QIcon::fromTheme(QStringLiteral("collapse-all")));
    m_commitFilesCollapseBtn->setToolTip(QStringLiteral("Collapse all folders"));
    connect(m_commitFilesCollapseBtn, &QToolButton::clicked, this, [this]() {
        if (!m_commitFilesTree) {
            return;
        }
        m_commitFilesAllExpanded = !m_commitFilesAllExpanded;
        if (m_commitFilesAllExpanded) {
            m_commitFilesTree->expandAll();
            m_commitFilesCollapseBtn->setIcon(QIcon::fromTheme(QStringLiteral("collapse-all")));
            m_commitFilesCollapseBtn->setToolTip(QStringLiteral("Collapse all folders"));
        } else {
            m_commitFilesTree->collapseAll();
            m_commitFilesCollapseBtn->setIcon(QIcon::fromTheme(QStringLiteral("expand-all")));
            m_commitFilesCollapseBtn->setToolTip(QStringLiteral("Expand all folders"));
        }
    });
    cfBar->addWidget(m_commitFilesCollapseBtn);

    m_commitFilesTreeModeBtn = new QToolButton(commitFilesBox);
    m_commitFilesTreeModeBtn->setAutoRaise(true);
    m_commitFilesTreeModeBtn->setCheckable(true);
    m_commitFilesTreeModeBtn->setChecked(m_commitFilesTreeMode);
    m_commitFilesTreeModeBtn->setIcon(QIcon::fromTheme(QStringLiteral("view-list-tree")));
    m_commitFilesTreeModeBtn->setToolTip(QStringLiteral("Toggle Folder Tree / Flat List view"));
    connect(m_commitFilesTreeModeBtn, &QToolButton::toggled, this, [this](bool treeMode) {
        m_commitFilesTreeMode = treeMode;
        m_commitFilesTreeModeBtn->setIcon(QIcon::fromTheme(treeMode ? QStringLiteral("view-list-tree") : QStringLiteral("view-list-details")));
        m_commitFilesCollapseBtn->setVisible(treeMode);
        populateCommitFilesTree();
    });
    cfBar->addWidget(m_commitFilesTreeModeBtn);
    commitFilesLay->addLayout(cfBar);

    m_commitFilesTree = new QTreeWidget(commitFilesBox);
    m_commitFilesTree->setObjectName(QStringLiteral("GitFilesTree"));
    m_commitFilesTree->setHeaderHidden(true);
    m_commitFilesTree->setRootIsDecorated(false);
    m_commitFilesTree->setColumnCount(1);
    m_commitFilesTree->setIndentation(14);
    m_commitFilesTree->setMouseTracking(true);
    m_commitFilesTree->setAnimated(true);
    m_commitFilesTree->setUniformRowHeights(false);
    m_commitFilesTree->setFrameShape(QFrame::NoFrame);
    m_commitFilesDelegate = new GitFileRowDelegate(false, m_commitFilesTree);
    m_commitFilesTree->setItemDelegate(m_commitFilesDelegate);
    m_commitFilesTree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_commitFileClickTimer.setSingleShot(true);
    connect(&m_commitFileClickTimer, &QTimer::timeout, this, [this]() {
        if (!m_pendingCommitFileRel.isEmpty() && !m_currentCommitDetails.commit.hash.isEmpty()) {
            const QString rel = m_pendingCommitFileRel;
            m_pendingCommitFileRel.clear();
            openCommitDiffInTab(m_currentCommitDetails.commit.hash, rel);
        }
    });
    connect(m_commitFilesTree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *item) {
        if (!item) {
            return;
        }
        const QString kind = item->data(0, ItemKind).toString();
        if (kind == QLatin1String("folder")) {
            item->setExpanded(!item->isExpanded());
            return;
        }
        const QString rel = item->data(0, ItemPath).toString();
        if (!rel.isEmpty() && !m_currentCommitDetails.commit.hash.isEmpty()) {
            m_pendingCommitFileRel = rel;
            m_commitFileClickTimer.start(std::min(220, QApplication::doubleClickInterval()));
        }
    });
    commitFilesLay->addWidget(m_commitFilesTree, 1);
    connect(m_commitFilesTree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item) {
        m_commitFileClickTimer.stop();
        m_pendingCommitFileRel.clear();
        if (!item) {
            return;
        }
        const QString rel = item->data(0, ItemPath).toString();
        if (rel.isEmpty() || m_repoRoot.isEmpty()) {
            return;
        }
        const QString absPath = QDir(m_repoRoot).filePath(rel);
        if (QFileInfo::exists(absPath)) {
            Q_EMIT openFileRequested(absPath);
        } else if (!m_currentCommitDetails.commit.hash.isEmpty()) {
            openFileAtRevision(m_currentCommitDetails.commit.hash, rel);
        }
    });
    connect(m_commitFilesTree, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QTreeWidgetItem *item = m_commitFilesTree->itemAt(pos);
        if (!item || m_currentCommitDetails.commit.hash.isEmpty()) {
            return;
        }
        const QString rel = item->data(0, ItemPath).toString();
        if (rel.isEmpty()) {
            return;
        }
        QMenu menu(this);
        menu.addAction(QIcon::fromTheme(QStringLiteral("vcs-diff")), QStringLiteral("Compare with Working Tree"), this, [this, rel]() {
            compareCommitWithWorking(m_currentCommitDetails.commit.hash, rel);
        });
        menu.addAction(QIcon::fromTheme(QStringLiteral("document-open")), QStringLiteral("Open File at This Revision"), this, [this, rel]() {
            openFileAtRevision(m_currentCommitDetails.commit.hash, rel);
        });
        menu.addAction(QIcon::fromTheme(QStringLiteral("document-edit")), QStringLiteral("Open Current File"), this, [this, rel]() {
            Q_EMIT openFileRequested(QDir(m_repoRoot).filePath(rel));
        });
        menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy")), QStringLiteral("Copy Relative Path"), this, [rel]() {
            QApplication::clipboard()->setText(rel);
        });
        menu.exec(m_commitFilesTree->viewport()->mapToGlobal(pos));
    });

    commitSplit->addWidget(m_commitsList);
    commitSplit->addWidget(commitFilesBox);
    commitSplit->setStretchFactor(0, 3);
    commitSplit->setStretchFactor(1, 2);
    commitsLayout->addWidget(commitSplit, 1);

    // ── Tab 0: Working Changes (Stage / Unstage / Discard / Stash / Commit) ──
    auto *statusTab = new QWidget(m_tabs);
    auto *statusLayout = new QVBoxLayout(statusTab);
    statusLayout->setContentsMargins(0, 4, 0, 0);
    statusLayout->setSpacing(4);

    auto *commitBox = new QHBoxLayout();
    commitBox->setContentsMargins(6, 0, 6, 0);
    commitBox->setSpacing(4);

    // Unified VS Code-style commit input with trailing AI Sparkles button inside the box
    m_commitInputFrame = new QFrame(statusTab);
    m_commitInputFrame->setObjectName(QStringLiteral("GitCommitInputFrame"));
    m_commitInputFrame->setProperty("focused", false);
    auto *commitInputLayout = new QHBoxLayout(m_commitInputFrame);
    commitInputLayout->setContentsMargins(0, 0, 2, 0);
    commitInputLayout->setSpacing(0);

    m_commitMsgEdit = new QLineEdit(m_commitInputFrame);
    m_commitMsgEdit->setObjectName(QStringLiteral("GitCommitMsgEdit"));
    m_commitMsgEdit->setPlaceholderText(QStringLiteral("Commit message (Enter to commit staged)…"));
    m_commitMsgEdit->installEventFilter(this);
    connect(m_commitMsgEdit, &QLineEdit::returnPressed, this, &GitLensWidget::doCommit);
    commitInputLayout->addWidget(m_commitMsgEdit, 1);

    m_aiCommitBtn = new QToolButton(m_commitInputFrame);
    m_aiCommitBtn->setObjectName(QStringLiteral("GitAiCommitBtn"));
    m_aiCommitBtn->setAutoRaise(true);
    m_aiCommitBtn->setFixedSize(24, 22);
    m_aiCommitBtn->setIconSize(QSize(15, 15));
    m_aiCommitBtn->setCursor(Qt::PointingHandCursor);
    m_aiCommitBtn->setToolTip(QStringLiteral("Generate commit message with AI (Kate Copilot)"));
    connect(m_aiCommitBtn, &QToolButton::clicked, this, &GitLensWidget::doGenerateCommitMessage);
    commitInputLayout->addWidget(m_aiCommitBtn);

    commitBox->addWidget(m_commitInputFrame, 1);

    m_commitBtn = new QPushButton(QStringLiteral("Commit"), statusTab);
    connect(m_commitBtn, &QPushButton::clicked, this, &GitLensWidget::doCommit);
    commitBox->addWidget(m_commitBtn);
    statusLayout->addLayout(commitBox);

    auto *actionsBar = new QHBoxLayout();
    actionsBar->setContentsMargins(6, 0, 6, 0);
    actionsBar->setSpacing(3);
    auto makeActBtn = [statusTab](const QString &icon, const QString &text, const QString &tip) {
        auto *b = new QToolButton(statusTab);
        b->setAutoRaise(true);
        b->setIcon(QIcon::fromTheme(icon));
        b->setText(text);
        b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        b->setToolTip(tip);
        return b;
    };

    m_stageSelBtn = makeActBtn(QStringLiteral("list-add"), QStringLiteral("Stage"), QStringLiteral("Stage selected file"));
    connect(m_stageSelBtn, &QToolButton::clicked, this, &GitLensWidget::doStageSelected);
    actionsBar->addWidget(m_stageSelBtn);

    m_unstageSelBtn = makeActBtn(QStringLiteral("list-remove"), QStringLiteral("Unstage"), QStringLiteral("Unstage selected file"));
    connect(m_unstageSelBtn, &QToolButton::clicked, this, &GitLensWidget::doUnstageSelected);
    actionsBar->addWidget(m_unstageSelBtn);

    m_discardSelBtn = makeActBtn(QStringLiteral("edit-undo"), QStringLiteral("Discard"), QStringLiteral("Discard changes in selected file"));
    connect(m_discardSelBtn, &QToolButton::clicked, this, &GitLensWidget::doDiscardSelected);
    actionsBar->addWidget(m_discardSelBtn);

    actionsBar->addStretch(1);

    m_stageAllBtn = makeActBtn(QStringLiteral("checkbox"), QStringLiteral("Stage All"), QStringLiteral("Stage all modified and untracked files"));
    connect(m_stageAllBtn, &QToolButton::clicked, this, &GitLensWidget::doStageAll);
    actionsBar->addWidget(m_stageAllBtn);

    m_stashPushBtn = makeActBtn(QStringLiteral("vcs-stash"), QStringLiteral("Stash"), QStringLiteral("Stash working tree changes"));
    connect(m_stashPushBtn, &QToolButton::clicked, this, &GitLensWidget::doStashPush);
    actionsBar->addWidget(m_stashPushBtn);
    statusLayout->addLayout(actionsBar);

    auto *statusFilterRow = new QHBoxLayout();
    statusFilterRow->setContentsMargins(6, 0, 6, 0);
    statusFilterRow->setSpacing(4);
    m_statusFilterEdit = new QLineEdit(statusTab);
    m_statusFilterEdit->setPlaceholderText(QStringLiteral("Filter changed files…"));
    m_statusFilterEdit->setClearButtonEnabled(true);
    connect(m_statusFilterEdit, &QLineEdit::textChanged, this, [this]() { populateStatusTree(); });
    statusFilterRow->addWidget(m_statusFilterEdit, 1);

    m_collapseBtn = new QToolButton(statusTab);
    m_collapseBtn->setAutoRaise(true);
    m_collapseBtn->setIcon(QIcon::fromTheme(QStringLiteral("collapse-all")));
    m_collapseBtn->setToolTip(QStringLiteral("Collapse all folders"));
    connect(m_collapseBtn, &QToolButton::clicked, this, [this]() {
        if (!m_statusTree) {
            return;
        }
        m_allExpanded = !m_allExpanded;
        if (m_allExpanded) {
            m_statusTree->expandAll();
            m_collapseBtn->setIcon(QIcon::fromTheme(QStringLiteral("collapse-all")));
            m_collapseBtn->setToolTip(QStringLiteral("Collapse all folders"));
        } else {
            // Keep top-level section groups expanded, collapse all folders inside them
            for (int i = 0; i < m_statusTree->topLevelItemCount(); ++i) {
                QTreeWidgetItem *group = m_statusTree->topLevelItem(i);
                group->setExpanded(true);
                for (int j = 0; j < group->childCount(); ++j) {
                    group->child(j)->setExpanded(false);
                }
            }
            m_collapseBtn->setIcon(QIcon::fromTheme(QStringLiteral("expand-all")));
            m_collapseBtn->setToolTip(QStringLiteral("Expand all folders"));
        }
    });
    statusFilterRow->addWidget(m_collapseBtn);

    m_treeModeBtn = new QToolButton(statusTab);
    m_treeModeBtn->setAutoRaise(true);
    m_treeModeBtn->setCheckable(true);
    m_treeModeBtn->setChecked(m_treeViewMode);
    m_treeModeBtn->setIcon(QIcon::fromTheme(QStringLiteral("view-list-tree")));
    m_treeModeBtn->setToolTip(QStringLiteral("Toggle Tree view / Flat List view"));
    connect(m_treeModeBtn, &QToolButton::toggled, this, [this](bool treeMode) {
        m_treeViewMode = treeMode;
        m_treeModeBtn->setIcon(QIcon::fromTheme(treeMode ? QStringLiteral("view-list-tree") : QStringLiteral("view-list-details")));
        m_collapseBtn->setVisible(treeMode);
        populateStatusTree();
    });
    statusFilterRow->addWidget(m_treeModeBtn);
    statusLayout->addLayout(statusFilterRow);

    m_statusEmptyLbl = new QLabel(statusTab);
    m_statusEmptyLbl->setWordWrap(true);
    m_statusEmptyLbl->setAlignment(Qt::AlignCenter);
    m_statusEmptyLbl->setContentsMargins(14, 16, 14, 16);
    m_statusEmptyLbl->setVisible(false);
    statusLayout->addWidget(m_statusEmptyLbl);

    m_statusTree = new QTreeWidget(statusTab);
    m_statusTree->setObjectName(QStringLiteral("GitFilesTree"));
    m_statusTree->setHeaderHidden(true);
    m_statusTree->setRootIsDecorated(false);
    m_statusTree->setColumnCount(1);
    m_statusTree->setIndentation(14);
    m_statusTree->setMouseTracking(true);
    m_statusTree->setAnimated(true);
    m_statusTree->setFrameShape(QFrame::NoFrame);
    m_statusDelegate = new GitFileRowDelegate(true, m_statusTree);
    m_statusTree->setItemDelegate(m_statusDelegate);
    m_statusClickTimer.setSingleShot(true);
    connect(&m_statusClickTimer, &QTimer::timeout, this, [this]() {
        if (!m_pendingStatusDiffRel.isEmpty()) {
            const QString rel = m_pendingStatusDiffRel;
            const bool staged = m_pendingStatusDiffStaged;
            m_pendingStatusDiffRel.clear();
            openStatusDiffInTab(rel, staged);
        }
    });
    connect(m_statusTree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *item) {
        if (!item) {
            return;
        }
        if (m_statusDelegate && m_statusDelegate->consumeHandledClick()) {
            m_statusClickTimer.stop();
            m_pendingStatusDiffRel.clear();
            return;
        }
        const QString kind = item->data(0, ItemKind).toString();
        if (kind == QLatin1String("folder") || kind == QLatin1String("group")) {
            item->setExpanded(!item->isExpanded());
            return;
        }
        const QString rel = item->data(0, ItemPath).toString();
        if (!rel.isEmpty()) {
            m_pendingStatusDiffRel = rel;
            m_pendingStatusDiffStaged = item->data(0, ItemStaged).toBool();
            m_statusClickTimer.start(std::min(220, QApplication::doubleClickInterval()));
        }
    });
    connect(m_statusDelegate, &GitFileRowDelegate::viewDiffClicked, this, [this](const QString &rel, bool staged) {
        m_statusClickTimer.stop();
        m_pendingStatusDiffRel.clear();
        openStatusDiffInTab(rel, staged);
    });
    connect(m_statusDelegate, &GitFileRowDelegate::stageClicked, this, [this](const QString &rel) {
        m_statusClickTimer.stop();
        m_pendingStatusDiffRel.clear();
        runGitMutation([rel](const QString &root, QString *err) { return GitEngine::stageFile(root, rel, err); }, {}, false);
    });
    connect(m_statusDelegate, &GitFileRowDelegate::unstageClicked, this, [this](const QString &rel) {
        m_statusClickTimer.stop();
        m_pendingStatusDiffRel.clear();
        runGitMutation([rel](const QString &root, QString *err) { return GitEngine::unstageFile(root, rel, err); }, {}, false);
    });
    connect(m_statusDelegate, &GitFileRowDelegate::discardClicked, this, [this](const QString &rel, bool untracked) {
        m_statusClickTimer.stop();
        m_pendingStatusDiffRel.clear();
        if (QMessageBox::question(this, QStringLiteral("Discard Changes"), QStringLiteral("Discard local changes to '%1'? This cannot be undone.").arg(rel))
            != QMessageBox::Yes) {
            return;
        }
        runGitMutation([rel, untracked](const QString &root, QString *err) { return GitEngine::discardFile(root, rel, untracked, err); }, {}, false);
    });
    m_statusTree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_statusTree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *, QTreeWidgetItem *) {
        updateChangesToolbarState();
    });
    connect(m_statusTree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item) {
        m_statusClickTimer.stop();
        m_pendingStatusDiffRel.clear();
        if (!item) {
            return;
        }
        const QString rel = item->data(0, ItemPath).toString();
        if (!rel.isEmpty() && !m_repoRoot.isEmpty()) {
            Q_EMIT openFileRequested(QDir(m_repoRoot).filePath(rel));
        }
    });
    connect(m_statusTree, &QWidget::customContextMenuRequested, this, &GitLensWidget::showStatusContextMenu);

    statusLayout->addWidget(m_statusTree, 1);

    // Order tabs: 0=Changes, 1=Commits, 2=History, 3=Refs
    m_tabs->addTab(statusTab, QIcon::fromTheme(QStringLiteral("vcs-locally-modified")), QStringLiteral("Changes"));
    m_tabs->addTab(commitsTab, QIcon::fromTheme(QStringLiteral("vcs-commit")), QStringLiteral("Commits"));

    // ── Tab 2: File & Line History ───────────────────────────────────────────
    auto *historyTab = new QWidget(m_tabs);
    auto *histLayout = new QVBoxLayout(historyTab);
    histLayout->setContentsMargins(0, 4, 0, 0);
    histLayout->setSpacing(4);

    auto *histBar = new QHBoxLayout();
    histBar->setContentsMargins(6, 0, 6, 0);
    histBar->setSpacing(4);

    m_historyFileLbl = new QLabel(QStringLiteral("No active file"), historyTab);
    QFont hf = m_historyFileLbl->font();
    hf.setBold(true);
    m_historyFileLbl->setFont(hf);
    histBar->addWidget(m_historyFileLbl, 1);

    m_fileModeBtn = new QToolButton(historyTab);
    m_fileModeBtn->setText(QStringLiteral("File"));
    m_fileModeBtn->setCheckable(true);
    m_fileModeBtn->setChecked(true);
    m_fileModeBtn->setAutoRaise(true);
    connect(m_fileModeBtn, &QToolButton::clicked, this, [this]() {
        m_fileModeBtn->setChecked(true);
        m_lineModeBtn->setChecked(false);
        refreshFileHistory();
    });
    histBar->addWidget(m_fileModeBtn);

    m_lineModeBtn = new QToolButton(historyTab);
    m_lineModeBtn->setText(QStringLiteral("Line"));
    m_lineModeBtn->setCheckable(true);
    m_lineModeBtn->setAutoRaise(true);
    m_lineModeBtn->setToolTip(QStringLiteral("Show commit history for the current cursor line (git log -L)"));
    connect(m_lineModeBtn, &QToolButton::clicked, this, [this]() {
        m_lineModeBtn->setChecked(true);
        m_fileModeBtn->setChecked(false);
        refreshFileHistory();
    });
    histBar->addWidget(m_lineModeBtn);
    histLayout->addLayout(histBar);

    m_historyEmptyLbl = new QLabel(historyTab);
    m_historyEmptyLbl->setWordWrap(true);
    m_historyEmptyLbl->setAlignment(Qt::AlignCenter);
    m_historyEmptyLbl->setContentsMargins(14, 16, 14, 16);
    m_historyEmptyLbl->setVisible(false);
    histLayout->addWidget(m_historyEmptyLbl);

    auto *histSplit = new QSplitter(Qt::Vertical, historyTab);
    m_historyList = new QListWidget(histSplit);
    m_historyList->setFrameShape(QFrame::NoFrame);
    m_historyList->setUniformItemSizes(true);
    m_historyDelegate = new GitHistoryDelegate(&m_fileHistory, m_historyList);
    m_historyList->setItemDelegate(m_historyDelegate);
    m_historyList->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_historyList, &QListWidget::currentRowChanged, this, &GitLensWidget::onHistoryCommitSelected);
    connect(m_historyList, &QWidget::customContextMenuRequested, this, &GitLensWidget::showHistoryContextMenu);

    m_historyDiff = new GitDiffWidget(true, histSplit);
    connect(m_historyDiff, &GitDiffWidget::openInFullTabRequested, this, &GitLensWidget::openDiffTabRequested);

    histSplit->addWidget(m_historyList);
    histSplit->addWidget(m_historyDiff);
    histSplit->setStretchFactor(0, 2);
    histSplit->setStretchFactor(1, 3);
    histLayout->addWidget(histSplit, 1);

    m_tabs->addTab(historyTab, QIcon::fromTheme(QStringLiteral("view-history")), QStringLiteral("History"));

    // ── Tab 3: Branches, Tags & Stashes ──────────────────────────────────────
    auto *refsTab = new QWidget(m_tabs);
    auto *refsLayout = new QVBoxLayout(refsTab);
    refsLayout->setContentsMargins(0, 4, 0, 0);
    refsLayout->setSpacing(0);

    m_refsTree = new QTreeWidget(refsTab);
    m_refsTree->setHeaderHidden(true);
    m_refsTree->setColumnCount(2);
    m_refsTree->header()->setStretchLastSection(false);
    m_refsTree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_refsTree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_refsTree->setFrameShape(QFrame::NoFrame);
    m_refsTree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_refsTree, &QWidget::customContextMenuRequested, this, &GitLensWidget::showRefsContextMenu);
    connect(m_refsTree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item) {
        if (!item) {
            return;
        }
        const QString kind = item->data(0, ItemKind).toString();
        const QString hash = item->data(0, RefHash).toString();
        const QString ref = item->data(0, RefName).toString();
        if (kind == QLatin1String("stash") && !ref.isEmpty()) {
            const QString diff = GitEngine::loadStashDiff(m_repoRoot, ref);
            Q_EMIT openDiffTabRequested(QStringLiteral("Stash %1").arg(ref), item->text(0), diff, hash);
        } else if (!hash.isEmpty()) {
            inspectCommit(hash);
        }
    });
    refsLayout->addWidget(m_refsTree, 1);

    m_tabs->addTab(refsTab, QIcon::fromTheme(QStringLiteral("vcs-branch")), QStringLiteral("Refs"));

    root->addWidget(m_tabs, 1);

    updateChangesToolbarState();
}

void GitLensWidget::openRepoDialog()
{
    const QString startDir = !m_repoRoot.isEmpty() ? m_repoRoot : QDir::homePath();
    const QString picked = QFileDialog::getExistingDirectory(this, QStringLiteral("Select Git Repository Folder"), startDir);
    if (picked.isEmpty()) {
        return;
    }
    const QString root = GitEngine::findRepoRoot(picked);
    if (root.isEmpty()) {
        showToast(QStringLiteral("'%1' is not inside a Git repository.").arg(QFileInfo(picked).fileName()), true);
        return;
    }
    setRepositoryRoot(root, true);
}

void GitLensWidget::setRepositoryRoot(const QString &repoRoot, bool userPinned)
{
    const QString cleaned = repoRoot.isEmpty() ? QString() : QDir::cleanPath(repoRoot);
    if (userPinned) {
        m_userPinned = !cleaned.isEmpty();
    }
    const bool changed = (cleaned != m_repoRoot);
    if (changed) {
        ++m_aiGen;
        m_aiContextLoading = false;
        if (m_aiGenerator) {
            m_aiGenerator->cancel();
        }
        updateAiCommitButtonUi();
    }
    m_repoRoot = cleaned;
    if (!m_activeAbsFile.isEmpty() && !m_repoRoot.isEmpty()) {
        m_activeRelFile = GitEngine::relativePathInRepo(m_repoRoot, m_activeAbsFile);
    } else if (m_repoRoot.isEmpty()) {
        m_activeRelFile.clear();
    }
    if (changed) {
        if (!m_repoRoot.isEmpty()) {
            QSettings cfg(QStringLiteral("kate-plugins"), QStringLiteral("kate-git-blame"));
            cfg.setValue(QStringLiteral("lastRepoRoot"), m_repoRoot);
        }
        watchGitDir(m_repoRoot);
        refreshAll();
    }
}

void GitLensWidget::setActiveDocument(const QString &absFilePath, int zeroBasedLine)
{
    m_activeAbsFile = absFilePath;
    m_activeLine = std::max(0, zeroBasedLine);

    const QString foundRoot = absFilePath.isEmpty() ? QString() : GitEngine::findRepoRoot(absFilePath);
    if (!m_userPinned && !foundRoot.isEmpty()) {
        const bool rootChanged = (foundRoot != m_repoRoot);
        m_repoRoot = foundRoot;
        m_activeRelFile = GitEngine::relativePathInRepo(m_repoRoot, absFilePath);
        if (m_historyFileLbl) {
            m_historyFileLbl->setText(m_activeRelFile.isEmpty() ? QStringLiteral("No tracked file") : QFileInfo(m_activeRelFile).fileName());
            m_historyFileLbl->setToolTip(m_activeRelFile);
        }
        if (rootChanged) {
            if (!m_repoRoot.isEmpty()) {
                QSettings cfg(QStringLiteral("kate-plugins"), QStringLiteral("kate-git-blame"));
                cfg.setValue(QStringLiteral("lastRepoRoot"), m_repoRoot);
            }
            watchGitDir(m_repoRoot);
            refreshAll();
        } else if (m_tabs->currentIndex() == 2) {
            refreshFileHistory();
        } else {
            m_historyDirty = true;
        }
        return;
    }

    // Keep current repoRoot if user pinned or active file is outside git, just update relative path
    m_activeRelFile = (!m_repoRoot.isEmpty() && !absFilePath.isEmpty()) ? GitEngine::relativePathInRepo(m_repoRoot, absFilePath) : QString();
    if (m_historyFileLbl) {
        m_historyFileLbl->setText(m_activeRelFile.isEmpty() ? QStringLiteral("No tracked file") : QFileInfo(m_activeRelFile).fileName());
        m_historyFileLbl->setToolTip(m_activeRelFile);
    }
    if (m_tabs->currentIndex() == 2) {
        refreshFileHistory();
    } else {
        m_historyDirty = true;
    }
}

void GitLensWidget::setActiveCursorLine(int zeroBasedLine)
{
    if (m_activeLine == zeroBasedLine) {
        return;
    }
    m_activeLine = std::max(0, zeroBasedLine);
    if (m_lineModeBtn && m_lineModeBtn->isChecked()) {
        m_lineHistoryDebounce.start();
    }
}

void GitLensWidget::setBlameGutterChecked(bool checked)
{
    if (m_blameGutterBtn) {
        QSignalBlocker b(m_blameGutterBtn);
        m_blameGutterBtn->setChecked(checked);
    }
}

void GitLensWidget::refreshAll()
{
    m_commitsDirty = true;
    m_historyDirty = true;
    m_refsDirty = true;
    if (m_repoRoot.isEmpty()) {
        m_summary = {};
        m_statusEntries.clear();
        m_commits.clear();
        m_graphRows.clear();
        m_fileHistory.clear();
        updateHeaderBadges();
        populateCommitsList();
        populateStatusTree();
        populateFileHistoryList();
        m_refsTree->clear();
        return;
    }
    // Always refresh status (header badges + Changes tab counter); lazily refresh only the currently visible secondary tab.
    refreshStatus();
    const int curTab = m_tabs ? m_tabs->currentIndex() : 0;
    if (curTab == 1) {
        refreshCommits();
    } else if (curTab == 2) {
        refreshFileHistory();
    } else if (curTab == 3) {
        refreshRefs();
    }
}

void GitLensWidget::refreshStatus()
{
    if (m_repoRoot.isEmpty()) {
        updateHeaderBadges();
        populateStatusTree();
        return;
    }
    const quint64 gen = ++m_repoGen;
    const QString root = m_repoRoot;
    QPointer<GitLensWidget> self(this);
    (void)QtConcurrent::run(&m_pool, [self, gen, root]() {
        QList<GitStatusEntry> entries;
        const GitRepoSummary summary = GitEngine::loadStatus(root, &entries);
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, gen, summary, entries]() {
                if (!self || gen != self->m_repoGen) {
                    return;
                }
                const bool wasEmpty = !self->m_summary.valid;
                self->m_summary = summary;
                self->m_statusEntries = entries;
                self->updateHeaderBadges();
                self->populateStatusTree();
                // On an initial/unborn repo with 0 commits but pending files, focus the Changes tab automatically!
                if (wasEmpty && summary.valid && summary.unbornHead && !entries.isEmpty()) {
                    self->m_tabs->setCurrentIndex(0);
                }
            },
            Qt::QueuedConnection);
    });
}

void GitLensWidget::refreshCommits()
{
    m_commitsDirty = false;
    if (m_repoRoot.isEmpty()) {
        m_commits.clear();
        m_graphRows.clear();
        populateCommitsList();
        return;
    }
    const quint64 gen = ++m_commitGen;
    const QString root = m_repoRoot;
    const QString query = m_commitFilter ? m_commitFilter->text() : QString();
    const bool allBranches = m_allBranchesChk ? m_allBranchesChk->isChecked() : true;
    QPointer<GitLensWidget> self(this);

    (void)QtConcurrent::run(&m_pool, [self, gen, root, query, allBranches]() {
        const QList<GitCommit> commits = GitEngine::loadCommits(root, 180, query, QString(), allBranches);
        QList<GitGraphCommitInput> graphIn;
        graphIn.reserve(commits.size());
        for (const GitCommit &c : commits) {
            graphIn.append({c.hash, c.parents});
        }
        const QList<GitGraphRow> rows = GitGraphLayout::compute(graphIn);
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, gen, commits, rows]() {
                if (!self || gen != self->m_commitGen) {
                    return;
                }
                self->m_commits = commits;
                self->m_graphRows = rows;
                self->populateCommitsList();
            },
            Qt::QueuedConnection);
    });
}

void GitLensWidget::refreshFileHistory()
{
    m_historyDirty = false;
    if (m_repoRoot.isEmpty() || m_activeRelFile.isEmpty()) {
        m_fileHistory.clear();
        populateFileHistoryList();
        return;
    }

    const quint64 gen = ++m_historyGen;
    const QString root = m_repoRoot;
    const QString rel = m_activeRelFile;
    const bool lineMode = m_lineModeBtn && m_lineModeBtn->isChecked();
    const int oneBasedLine = m_activeLine + 1;
    QPointer<GitLensWidget> self(this);

    if (m_historyFileLbl) {
        m_historyFileLbl->setText(lineMode
                                      ? QStringLiteral("%1 : L%2").arg(QFileInfo(rel).fileName()).arg(oneBasedLine)
                                      : QFileInfo(rel).fileName());
    }

    (void)QtConcurrent::run(&m_pool, [self, gen, root, rel, lineMode, oneBasedLine]() {
        const QList<GitCommit> list = lineMode
            ? GitEngine::loadLineHistory(root, rel, oneBasedLine, 60)
            : GitEngine::loadCommits(root, 120, QString(), rel, false);
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, gen, list]() {
                if (!self || gen != self->m_historyGen) {
                    return;
                }
                self->m_fileHistory = list;
                self->populateFileHistoryList();
            },
            Qt::QueuedConnection);
    });
}

void GitLensWidget::refreshRefs()
{
    m_refsDirty = false;
    if (m_repoRoot.isEmpty()) {
        m_refsTree->clear();
        return;
    }
    const QString root = m_repoRoot;
    QPointer<GitLensWidget> self(this);
    (void)QtConcurrent::run(&m_pool, [self, root]() {
        QList<GitBranchInfo> branches;
        QList<GitTagInfo> tags;
        QList<GitStashInfo> stashes;
        GitEngine::loadRefs(root, &branches, &tags, &stashes);
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, branches, tags, stashes]() {
                if (!self) {
                    return;
                }
                self->m_branches = branches;
                self->m_tags = tags;
                self->m_stashes = stashes;
                self->populateRefsTree();
            },
            Qt::QueuedConnection);
    });
}

void GitLensWidget::updateHeaderBadges()
{
    if (!m_summary.valid) {
        m_repoBranchBtn->setText(QStringLiteral("Open Git Repo…"));
        m_repoBranchBtn->setToolTip(QStringLiteral("No Git repository detected — click to select a Git folder"));
        m_aheadBehindPill->setVisible(false);
        m_dirtyPill->setVisible(false);
        if (m_pullBtn) {
            m_pullBtn->setText(QStringLiteral("Pull"));
        }
        if (m_pushBtn) {
            m_pushBtn->setText(QStringLiteral("Push"));
        }
        m_tabs->setTabText(0, QStringLiteral("Changes"));
        return;
    }
    const QString br = m_summary.branch.isEmpty() ? QStringLiteral("HEAD") : m_summary.branch;
    const QString repoName = m_summary.repoName.isEmpty() ? QFileInfo(m_summary.repoRoot).fileName() : m_summary.repoName;
    m_repoBranchBtn->setText(QStringLiteral("%1 · ⎇ %2").arg(repoName, br));
    m_repoBranchBtn->setToolTip(QStringLiteral("%1\nClick to switch repository").arg(m_summary.repoRoot));

    if (m_pullBtn) {
        m_pullBtn->setText(m_summary.behind > 0 ? QStringLiteral("Pull ↓%1").arg(m_summary.behind) : QStringLiteral("Pull"));
    }
    if (m_pushBtn) {
        m_pushBtn->setText(m_summary.ahead > 0 ? QStringLiteral("Push ↑%1").arg(m_summary.ahead) : QStringLiteral("Push"));
    }

    if (m_summary.ahead > 0 || m_summary.behind > 0) {
        QStringList parts;
        if (m_summary.ahead > 0) {
            parts << QStringLiteral("↑%1").arg(m_summary.ahead);
        }
        if (m_summary.behind > 0) {
            parts << QStringLiteral("↓%1").arg(m_summary.behind);
        }
        m_aheadBehindPill->setText(parts.join(QLatin1Char(' ')));
        m_aheadBehindPill->setVisible(true);
    } else {
        m_aheadBehindPill->setVisible(false);
    }

    const int dirty = m_summary.stagedCount + m_summary.unstagedCount + m_summary.untrackedCount;
    if (dirty > 0) {
        m_dirtyPill->setText(QStringLiteral("● %1").arg(dirty));
        m_dirtyPill->setToolTip(QStringLiteral("%1 staged, %2 modified, %3 untracked")
                                    .arg(m_summary.stagedCount)
                                    .arg(m_summary.unstagedCount)
                                    .arg(m_summary.untrackedCount));
        m_dirtyPill->setVisible(true);
    } else {
        m_dirtyPill->setVisible(false);
    }

    m_tabs->setTabText(0, dirty > 0 ? QStringLiteral("Changes (%1)").arg(dirty) : QStringLiteral("Changes"));
}

void GitLensWidget::populateCommitsList()
{
    QSignalBlocker b(m_commitsList);
    m_commitsList->clear();
    for (int i = 0; i < m_commits.size(); ++i) {
        auto *item = new QListWidgetItem(m_commitsList);
        item->setData(CommitIndex, i);
        item->setToolTip(QStringLiteral("%1\n%2 · %3\n%4")
                             .arg(m_commits.at(i).summary,
                                  m_commits.at(i).author,
                                  m_commits.at(i).dateTime,
                                  m_commits.at(i).hash));
    }

    if (m_commits.isEmpty()) {
        if (m_repoRoot.isEmpty()) {
            m_commitsEmptyLbl->setText(QStringLiteral("No Git repository detected.\nOpen a file inside a Git repository or click \"Open Git Repo…\" above."));
        } else if (!m_commitFilter->text().trimmed().isEmpty()) {
            m_commitsEmptyLbl->setText(QStringLiteral("No commits matching \"%1\".").arg(m_commitFilter->text().trimmed()));
        } else {
            m_commitsEmptyLbl->setText(QStringLiteral("No commits yet on branch '%1'.\nSwitch to the Changes tab to stage and create your first commit.")
                                           .arg(m_summary.branch.isEmpty() ? QStringLiteral("main") : m_summary.branch));
        }
        m_commitsEmptyLbl->setVisible(true);
        m_commitFilesTree->clear();
        if (m_commitFilesFullDiffBtn) {
            m_commitFilesFullDiffBtn->setVisible(false);
        }
    } else {
        m_commitsEmptyLbl->setVisible(false);
        // Auto-select the latest commit so the inspector & diff are immediately useful
        m_commitsList->setCurrentRow(0);
        onCommitSelected(0);
    }
}

void GitLensWidget::populateFileHistoryList()
{
    QSignalBlocker b(m_historyList);
    m_historyList->clear();
    for (int i = 0; i < m_fileHistory.size(); ++i) {
        const GitCommit &c = m_fileHistory.at(i);
        auto *item = new QListWidgetItem(m_historyList);
        item->setData(CommitIndex, i);
        item->setToolTip(QStringLiteral("%1\n%2 <%3>\n%4\n%5").arg(c.summary, c.author, c.email, c.dateTime, c.hash));
    }

    if (m_fileHistory.isEmpty()) {
        if (m_repoRoot.isEmpty()) {
            m_historyEmptyLbl->setText(QStringLiteral("No Git repository detected."));
        } else if (m_activeRelFile.isEmpty()) {
            m_historyEmptyLbl->setText(QStringLiteral("Open a file inside '%1' to view its commit history.").arg(QFileInfo(m_repoRoot).fileName()));
        } else {
            m_historyEmptyLbl->setText(QStringLiteral("No commits found for '%1' yet (untracked or uncommitted file).").arg(QFileInfo(m_activeRelFile).fileName()));
        }
        m_historyEmptyLbl->setVisible(true);
        m_historyDiff->clearDiff(m_historyEmptyLbl->text());
    } else {
        m_historyEmptyLbl->setVisible(false);
    }
}

void GitLensWidget::populateStatusTree()
{
    m_statusTree->clear();

    if (m_repoRoot.isEmpty()) {
        m_statusEmptyLbl->setText(QStringLiteral("No Git repository detected.\nOpen a file inside a Git repo or click \"Open Git Repo…\"."));
        m_statusEmptyLbl->setVisible(true);
        updateChangesToolbarState();
        return;
    }

    const QString filter = m_statusFilterEdit ? m_statusFilterEdit->text().trimmed() : QString();

    auto makeGroup = [this](const QString &title, const QString &statusKey) {
        auto *g = new QTreeWidgetItem(m_statusTree);
        g->setData(0, ItemKind, QStringLiteral("group"));
        g->setData(0, ItemDisplay, title);
        g->setData(0, ItemStatus, statusKey);
        g->setFlags(Qt::ItemIsEnabled);
        return g;
    };

    auto *stagedRoot = makeGroup(QStringLiteral("Staged Changes"), QStringLiteral("A"));
    auto *unstagedRoot = makeGroup(QStringLiteral("Changes"), QStringLiteral("M"));
    auto *untrackedRoot = makeGroup(QStringLiteral("Untracked"), QStringLiteral("U"));

    CompactTreeNode stagedTree, unstagedTree, untrackedTree;
    int nStaged = 0, nUnstaged = 0, nUntracked = 0;

    auto addFlatLeaf = [](QTreeWidgetItem *parent, const QString &relPath, const QString &status, bool staged, bool untracked) {
        const QFileInfo fi(relPath);
        const QString dirPath = (fi.path() == QLatin1String(".")) ? QString() : fi.path();
        auto *it = new QTreeWidgetItem(parent);
        it->setData(0, ItemKind, QStringLiteral("file"));
        it->setData(0, ItemPath, relPath);
        it->setData(0, ItemDisplay, fi.fileName());
        it->setData(0, ItemSubtext, dirPath);
        it->setData(0, ItemStatus, status);
        it->setData(0, ItemStaged, staged);
        it->setData(0, ItemUntracked, untracked);
        it->setToolTip(0, relPath);
    };

    for (const GitStatusEntry &e : m_statusEntries) {
        if (!filter.isEmpty() && !e.path.contains(filter, Qt::CaseInsensitive)) {
            continue;
        }
        if (e.isStaged) {
            const QString st = QString(e.indexStatus);
            if (m_treeViewMode) {
                insertIntoCompactTree(stagedTree, e.path, st, true, false);
            } else {
                addFlatLeaf(stagedRoot, e.path, st, true, false);
            }
            ++nStaged;
        }
        if (e.isUnstaged) {
            const QString st = QString(e.workTreeStatus);
            if (m_treeViewMode) {
                insertIntoCompactTree(unstagedTree, e.path, st, false, false);
            } else {
                addFlatLeaf(unstagedRoot, e.path, st, false, false);
            }
            ++nUnstaged;
        }
        if (e.isUntracked) {
            if (m_treeViewMode) {
                insertIntoCompactTree(untrackedTree, e.path, QStringLiteral("U"), false, true);
            } else {
                addFlatLeaf(untrackedRoot, e.path, QStringLiteral("U"), false, true);
            }
            ++nUntracked;
        }
    }

    if (m_treeViewMode) {
        populateCompactTreeItems(stagedRoot, stagedTree);
        populateCompactTreeItems(unstagedRoot, unstagedTree);
        populateCompactTreeItems(untrackedRoot, untrackedTree);
    }

    stagedRoot->setData(0, ItemCount, nStaged);
    unstagedRoot->setData(0, ItemCount, nUnstaged);
    untrackedRoot->setData(0, ItemCount, nUntracked);
    stagedRoot->setHidden(nStaged == 0);
    unstagedRoot->setHidden(nUnstaged == 0);
    untrackedRoot->setHidden(nUntracked == 0);

    // Expand all folders by default so every file is immediately visible; user can collapse anytime via button
    m_statusTree->expandAll();
    m_allExpanded = true;
    if (m_collapseBtn) {
        m_collapseBtn->setIcon(QIcon::fromTheme(QStringLiteral("collapse-all")));
        m_collapseBtn->setToolTip(QStringLiteral("Collapse all folders"));
    }

    const bool clean = (nStaged + nUnstaged + nUntracked == 0);
    if (clean && !filter.isEmpty()) {
        m_statusEmptyLbl->setText(QStringLiteral("No changed files match \"%1\".").arg(filter));
    } else {
        m_statusEmptyLbl->setText(QStringLiteral("Working tree is clean on branch '%1'.").arg(m_summary.branch));
    }
    m_statusEmptyLbl->setVisible(clean);
    updateChangesToolbarState();
}

void GitLensWidget::updateChangesToolbarState()
{
    QTreeWidgetItem *cur = m_statusTree ? m_statusTree->currentItem() : nullptr;
    const bool hasFile = cur && cur->data(0, ItemKind).toString() == QLatin1String("file") && !cur->data(0, ItemPath).toString().isEmpty();
    const bool staged = hasFile && cur->data(0, ItemStaged).toBool();

    if (m_stageSelBtn) {
        m_stageSelBtn->setEnabled(hasFile && !staged);
    }
    if (m_unstageSelBtn) {
        m_unstageSelBtn->setEnabled(hasFile && staged);
    }
    if (m_discardSelBtn) {
        m_discardSelBtn->setEnabled(hasFile && !staged);
    }
    if (m_stageAllBtn) {
        m_stageAllBtn->setEnabled(!m_repoRoot.isEmpty() && (m_summary.unstagedCount + m_summary.untrackedCount > 0));
    }
    if (m_stashPushBtn) {
        m_stashPushBtn->setEnabled(!m_repoRoot.isEmpty() && !m_summary.unbornHead && (m_summary.stagedCount + m_summary.unstagedCount > 0));
    }
    if (m_commitBtn) {
        m_commitBtn->setEnabled(!m_repoRoot.isEmpty());
    }
    if (m_aiCommitBtn) {
        m_aiCommitBtn->setEnabled(!m_repoRoot.isEmpty() && !m_statusEntries.isEmpty());
    }
}

void GitLensWidget::populateRefsTree()
{
    m_refsTree->clear();
    if (m_repoRoot.isEmpty()) {
        return;
    }
    QFont bold = font();
    bold.setBold(true);

    auto *localRoot = new QTreeWidgetItem(m_refsTree, {QStringLiteral("Local Branches"), QString()});
    auto *remoteRoot = new QTreeWidgetItem(m_refsTree, {QStringLiteral("Remote Branches"), QString()});
    auto *tagsRoot = new QTreeWidgetItem(m_refsTree, {QStringLiteral("Tags"), QString()});
    auto *stashRoot = new QTreeWidgetItem(m_refsTree, {QStringLiteral("Stashes"), QString()});
    for (auto *g : {localRoot, remoteRoot, tagsRoot, stashRoot}) {
        g->setFont(0, bold);
    }

    int nLocal = 0, nRemote = 0;
    for (const GitBranchInfo &b : m_branches) {
        auto *parent = b.isRemote ? remoteRoot : localRoot;
        const QString label = b.isCurrent ? QStringLiteral("● %1").arg(b.name) : b.name;
        auto *it = new QTreeWidgetItem(parent, {label, formatGitRelativeAge(b.lastTimestamp)});
        if (b.isCurrent) {
            it->setFont(0, bold);
            it->setForeground(0, QColor(QStringLiteral("#4ade80")));
        }
        it->setToolTip(0, QStringLiteral("%1 (%2)\n%3").arg(b.name, b.lastHash, b.lastSubject));
        it->setData(0, ItemKind, b.isRemote ? QStringLiteral("remote") : QStringLiteral("branch"));
        it->setData(0, RefName, b.name);
        it->setData(0, RefHash, b.lastHash);
        b.isRemote ? ++nRemote : ++nLocal;
    }

    for (const GitTagInfo &t : m_tags) {
        auto *it = new QTreeWidgetItem(tagsRoot, {t.name, formatGitRelativeAge(t.timestamp)});
        it->setIcon(0, QIcon::fromTheme(QStringLiteral("tag")));
        it->setToolTip(0, QStringLiteral("%1 (%2)\n%3").arg(t.name, t.hash, t.subject));
        it->setData(0, ItemKind, QStringLiteral("tag"));
        it->setData(0, RefName, t.name);
        it->setData(0, RefHash, t.hash);
    }

    for (const GitStashInfo &s : m_stashes) {
        auto *it = new QTreeWidgetItem(stashRoot, {QStringLiteral("%1: %2").arg(s.ref, s.message), formatGitRelativeAge(s.timestamp)});
        it->setData(0, ItemKind, QStringLiteral("stash"));
        it->setData(0, RefName, s.ref);
        it->setData(0, RefHash, s.hash);
    }

    localRoot->setText(0, QStringLiteral("Local Branches (%1)").arg(nLocal));
    remoteRoot->setText(0, QStringLiteral("Remote Branches (%1)").arg(nRemote));
    tagsRoot->setText(0, QStringLiteral("Tags (%1)").arg(m_tags.size()));
    stashRoot->setText(0, QStringLiteral("Stashes (%1)").arg(m_stashes.size()));
    localRoot->setExpanded(true);
    stashRoot->setExpanded(!m_stashes.isEmpty());
}

void GitLensWidget::onCommitSelected(int row)
{
    if (row < 0 || row >= m_commits.size()) {
        return;
    }
    inspectCommit(m_commits.at(row).hash, {}, false);
}

void GitLensWidget::openCommitDiffInTab(const QString &hash, const QString &focusedRelPath)
{
    if (m_repoRoot.isEmpty() || hash.isEmpty()) {
        return;
    }
    const QString root = m_repoRoot;
    QPointer<GitLensWidget> self(this);
    (void)QtConcurrent::run(&m_pool, [self, root, hash, focusedRelPath]() {
        const GitCommitDetails details = GitEngine::loadCommitDetails(root, hash, focusedRelPath);
        if (!self || !details.valid) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, details, focusedRelPath]() {
                if (!self) {
                    return;
                }
                const QString title = focusedRelPath.isEmpty()
                    ? QStringLiteral("%1 — %2").arg(details.commit.shortHash, details.commit.summary)
                    : QStringLiteral("%1 @ %2").arg(QFileInfo(focusedRelPath).fileName(), details.commit.shortHash);
                const QString subtitle = QStringLiteral("%1 · %2 · %3 %4")
                                             .arg(details.commit.author, details.commit.dateTime)
                                             .arg(details.files.size())
                                             .arg(details.files.size() == 1 ? QStringLiteral("file") : QStringLiteral("files"));
                Q_EMIT self->openDiffTabRequested(title, subtitle, details.diffText, details.commit.hash);
            },
            Qt::QueuedConnection);
    });
}

void GitLensWidget::inspectCommit(const QString &hash, const QString &focusedRelPath, bool openInMainTab)
{
    if (m_repoRoot.isEmpty() || hash.isEmpty()) {
        return;
    }
    m_tabs->setCurrentIndex(1);
    const quint64 gen = ++m_detailGen;
    const QString root = m_repoRoot;
    QPointer<GitLensWidget> self(this);

    (void)QtConcurrent::run(&m_pool, [self, gen, root, hash, focusedRelPath, openInMainTab]() {
        const GitCommitDetails details = GitEngine::loadCommitDetails(root, hash, focusedRelPath);
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, gen, details, focusedRelPath, openInMainTab]() {
                if (!self || gen != self->m_detailGen) {
                    return;
                }
                self->m_currentCommitDetails = details;
                self->populateCommitFilesTree();
                if (self->m_commitFilesFullDiffBtn) {
                    self->m_commitFilesFullDiffBtn->setVisible(details.valid && !details.commit.hash.isEmpty());
                }
                if (openInMainTab && details.valid) {
                    const QString title = focusedRelPath.isEmpty()
                        ? QStringLiteral("%1 — %2").arg(details.commit.shortHash, details.commit.summary)
                        : QStringLiteral("%1 @ %2").arg(QFileInfo(focusedRelPath).fileName(), details.commit.shortHash);
                    const QString subtitle = QStringLiteral("%1 · %2 · %3 %4")
                                                 .arg(details.commit.author, details.commit.dateTime)
                                                 .arg(details.files.size())
                                                 .arg(details.files.size() == 1 ? QStringLiteral("file") : QStringLiteral("files"));
                    Q_EMIT self->openDiffTabRequested(title, subtitle, details.diffText, details.commit.hash);
                }
            },
            Qt::QueuedConnection);
    });
}

void GitLensWidget::populateCommitFilesTree()
{
    if (!m_commitFilesTree) {
        return;
    }
    m_commitFilesTree->clear();

    const QList<GitFileChange> &files = m_currentCommitDetails.files;
    const QString filter = m_commitFilesFilterEdit ? m_commitFilesFilterEdit->text().trimmed() : QString();

    if (m_commitFilesCountLbl) {
        m_commitFilesCountLbl->setText(files.isEmpty() ? QStringLiteral("Files")
                                                       : QStringLiteral("Files (%1)").arg(files.size()));
    }

    QList<GitFileChange> matched;
    matched.reserve(files.size());
    for (const GitFileChange &fc : files) {
        if (filter.isEmpty() || fc.path.contains(filter, Qt::CaseInsensitive)) {
            matched.append(fc);
        }
    }

    if (m_commitFilesTreeMode) {
        CompactTreeNode root;
        for (const GitFileChange &fc : matched) {
            insertIntoCompactTree(root, fc.path, fc.status, false, false, fc.insertions, fc.deletions, fc.oldPath);
        }
        populateCompactTreeItems(nullptr, root, m_commitFilesTree);
        m_commitFilesAllExpanded = true;
        m_commitFilesTree->expandAll();
        if (m_commitFilesCollapseBtn) {
            m_commitFilesCollapseBtn->setIcon(QIcon::fromTheme(QStringLiteral("collapse-all")));
            m_commitFilesCollapseBtn->setToolTip(QStringLiteral("Collapse all folders"));
        }
    } else {
        for (const GitFileChange &fc : matched) {
            const QFileInfo fi(fc.path);
            const QString dirPath = (fi.path() == QLatin1String(".")) ? QString() : fi.path();
            auto *it = new QTreeWidgetItem(m_commitFilesTree);
            it->setData(0, ItemKind, QStringLiteral("file"));
            it->setData(0, ItemPath, fc.path);
            it->setData(0, ItemDisplay, fi.fileName());
            it->setData(0, ItemSubtext, dirPath);
            it->setData(0, ItemStatus, fc.status);
            it->setData(0, ItemIns, fc.insertions);
            it->setData(0, ItemDel, fc.deletions);
            it->setToolTip(0, fc.oldPath.isEmpty() ? fc.path : QStringLiteral("%1 → %2").arg(fc.oldPath, fc.path));
        }
    }
}

void GitLensWidget::onCommitFileSelected(QTreeWidgetItem *item)
{
    if (!item || m_currentCommitDetails.commit.hash.isEmpty()) {
        return;
    }
    const QString rel = item->data(0, ItemPath).toString();
    if (rel.isEmpty()) {
        return;
    }
    openCommitDiffInTab(m_currentCommitDetails.commit.hash, rel);
}

void GitLensWidget::onHistoryCommitSelected(int row)
{
    if (row < 0 || row >= m_fileHistory.size() || m_repoRoot.isEmpty()) {
        return;
    }
    const QString hash = m_fileHistory.at(row).hash;
    const QString rel = m_activeRelFile;
    const QString root = m_repoRoot;
    const quint64 gen = ++m_detailGen;
    QPointer<GitLensWidget> self(this);

    m_historyDiff->clearDiff(QStringLiteral("Loading diff…"));
    (void)QtConcurrent::run(&m_pool, [self, gen, root, hash, rel]() {
        const GitCommitDetails details = GitEngine::loadCommitDetails(root, hash, rel);
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, gen, details, rel]() {
                if (!self || gen != self->m_detailGen) {
                    return;
                }
                self->m_historyDiff->setCommitDetails(details, rel);
            },
            Qt::QueuedConnection);
    });
}

void GitLensWidget::openStatusDiffInTab(const QString &relPath, bool staged)
{
    if (relPath.isEmpty() || m_repoRoot.isEmpty()) {
        return;
    }
    const QString root = m_repoRoot;
    QPointer<GitLensWidget> self(this);

    (void)QtConcurrent::run(&m_pool, [self, root, relPath, staged]() {
        const QString diff = GitEngine::loadWorkingDiff(root, relPath, staged);
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, relPath, staged, diff]() {
                if (!self) {
                    return;
                }
                Q_EMIT self->openDiffTabRequested(
                    QStringLiteral("%1 (%2)").arg(QFileInfo(relPath).fileName(), staged ? QStringLiteral("Staged") : QStringLiteral("Working Tree")),
                    relPath,
                    diff,
                    QString());
            },
            Qt::QueuedConnection);
    });
}

void GitLensWidget::compareCommitWithWorking(const QString &hash, const QString &relPath)
{
    if (m_repoRoot.isEmpty() || hash.isEmpty() || relPath.isEmpty()) {
        return;
    }
    const QString root = m_repoRoot;
    QPointer<GitLensWidget> self(this);
    (void)QtConcurrent::run(&m_pool, [self, root, hash, relPath]() {
        const QString diff = GitEngine::loadCompareWithWorking(root, hash, relPath);
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, hash, relPath, diff]() {
                if (!self) {
                    return;
                }
                Q_EMIT self->openDiffTabRequested(
                    QStringLiteral("%1 (%2 ↔ Working Tree)").arg(QFileInfo(relPath).fileName(), hash.left(7)),
                    relPath,
                    diff,
                    hash);
            },
            Qt::QueuedConnection);
    });
}

void GitLensWidget::showFileHistoryTab(bool lineHistoryMode)
{
    m_tabs->setCurrentIndex(2);
    m_fileModeBtn->setChecked(!lineHistoryMode);
    m_lineModeBtn->setChecked(lineHistoryMode);
    refreshFileHistory();
}

void GitLensWidget::runGitMutation(std::function<bool(const QString &root, QString *err)> op,
                                   const QString &successToast,
                                   bool refreshAllTabs,
                                   std::function<void()> onSuccess)
{
    if (m_repoRoot.isEmpty() || !op) {
        return;
    }
    const QString root = m_repoRoot;
    QPointer<GitLensWidget> self(this);
    (void)QtConcurrent::run(&m_pool, [self, root, op = std::move(op), successToast, refreshAllTabs, onSuccess = std::move(onSuccess)]() {
        QString err;
        const bool ok = op(root, &err);
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, ok, err, successToast, refreshAllTabs, onSuccess]() {
                if (!self) {
                    return;
                }
                if (ok) {
                    if (onSuccess) {
                        onSuccess();
                    }
                    if (!successToast.isEmpty()) {
                        self->showToast(successToast);
                    }
                    if (refreshAllTabs) {
                        self->refreshAll();
                    } else {
                        self->refreshStatus();
                    }
                    Q_EMIT self->repoMutated();
                } else {
                    self->showToast(err.isEmpty() ? QStringLiteral("Git operation failed.") : err, true);
                }
            },
            Qt::QueuedConnection);
    });
}

void GitLensWidget::openFileAtRevision(const QString &hash, const QString &relPath)
{
    if (m_repoRoot.isEmpty() || hash.isEmpty() || relPath.isEmpty()) {
        return;
    }
    const QString root = m_repoRoot;
    QPointer<GitLensWidget> self(this);
    (void)QtConcurrent::run(&m_pool, [self, root, hash, relPath]() {
        QString err;
        const QString content = GitEngine::loadFileAtRevision(root, hash, relPath, &err);
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, hash, relPath, content, err]() {
                if (!self) {
                    return;
                }
                if (!err.isEmpty()) {
                    self->showToast(err, true);
                    return;
                }
                Q_EMIT self->openRevisionContentRequested(QStringLiteral("%1@%2").arg(QFileInfo(relPath).fileName(), hash.left(7)), content);
            },
            Qt::QueuedConnection);
    });
}

void GitLensWidget::doStageSelected()
{
    QTreeWidgetItem *cur = m_statusTree->currentItem();
    if (!cur || m_repoRoot.isEmpty()) {
        return;
    }
    const QString rel = cur->data(0, ItemPath).toString();
    if (rel.isEmpty()) {
        return;
    }
    runGitMutation([rel](const QString &root, QString *err) { return GitEngine::stageFile(root, rel, err); }, {}, false);
}

void GitLensWidget::doUnstageSelected()
{
    QTreeWidgetItem *cur = m_statusTree->currentItem();
    if (!cur || m_repoRoot.isEmpty()) {
        return;
    }
    const QString rel = cur->data(0, ItemPath).toString();
    if (rel.isEmpty()) {
        return;
    }
    runGitMutation([rel](const QString &root, QString *err) { return GitEngine::unstageFile(root, rel, err); }, {}, false);
}

void GitLensWidget::doDiscardSelected()
{
    QTreeWidgetItem *cur = m_statusTree->currentItem();
    if (!cur || m_repoRoot.isEmpty()) {
        return;
    }
    const QString rel = cur->data(0, ItemPath).toString();
    if (rel.isEmpty()) {
        return;
    }
    const bool untracked = cur->data(0, ItemUntracked).toBool();
    if (QMessageBox::question(this, QStringLiteral("Discard Changes"), QStringLiteral("Discard local changes to '%1'? This cannot be undone.").arg(rel))
        != QMessageBox::Yes) {
        return;
    }
    runGitMutation([rel, untracked](const QString &root, QString *err) { return GitEngine::discardFile(root, rel, untracked, err); }, {}, false);
}

void GitLensWidget::doStashPush()
{
    if (m_repoRoot.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString msg = QInputDialog::getText(this, QStringLiteral("Stash Changes"), QStringLiteral("Optional stash message:"), QLineEdit::Normal, {}, &ok);
    if (!ok) {
        return;
    }
    runGitMutation([msg](const QString &root, QString *err) { return GitEngine::stashPush(root, msg, err); },
                   QStringLiteral("Stashed working changes"),
                   true);
}

void GitLensWidget::doRemoteOp(const QString &op)
{
    if (m_repoRoot.isEmpty()) {
        showToast(QStringLiteral("No Git repository detected."), true);
        return;
    }
    showToast(QStringLiteral("Running git %1…").arg(op));
    const QString root = m_repoRoot;
    QPointer<GitLensWidget> self(this);
    (void)QtConcurrent::run(&m_pool, [self, root, op]() {
        QString out, err;
        const bool ok = GitEngine::runRemoteOp(root, op, &out, &err);
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, op, ok, out, err]() {
                if (!self) {
                    return;
                }
                if (ok) {
                    self->showToast(out.isEmpty() ? QStringLiteral("git %1 completed").arg(op) : out.section(QLatin1Char('\n'), 0, 0));
                    self->refreshAll();
                    Q_EMIT self->repoMutated();
                } else {
                    self->showToast(err.isEmpty() ? QStringLiteral("git %1 failed").arg(op) : err, true);
                }
            },
            Qt::QueuedConnection);
    });
}

void GitLensWidget::showCommitContextMenu(const QPoint &pos)
{
    QListWidgetItem *item = m_commitsList->itemAt(pos);
    if (!item) {
        return;
    }
    const int idx = item->data(CommitIndex).toInt();
    if (idx < 0 || idx >= m_commits.size()) {
        return;
    }
    const GitCommit c = m_commits.at(idx);
    QMenu menu(this);
    menu.addAction(QIcon::fromTheme(QStringLiteral("vcs-diff")), QStringLiteral("Open Full Commit Diff in Tab"), this, [this, c]() {
        openCommitDiffInTab(c.hash);
    });
    if (!m_activeRelFile.isEmpty()) {
        menu.addAction(QIcon::fromTheme(QStringLiteral("document-swap")), QStringLiteral("Compare Active File with Working Tree"), this, [this, c]() {
            compareCommitWithWorking(c.hash, m_activeRelFile);
        });
    }
    menu.addAction(QIcon::fromTheme(QStringLiteral("vcs-branch")), QStringLiteral("Create Branch from Commit…"), this, [this, c]() {
        bool ok = false;
        const QString name = QInputDialog::getText(this, QStringLiteral("Create Branch"), QStringLiteral("New branch name:"), QLineEdit::Normal, {}, &ok).trimmed();
        if (!ok || name.isEmpty()) {
            return;
        }
        runGitMutation([name, hash = c.hash](const QString &root, QString *err) { return GitEngine::createBranch(root, name, hash, err); },
                       QStringLiteral("Checked out new branch '%1'").arg(name),
                       true);
    });
    menu.addSeparator();
    menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy")), QStringLiteral("Copy Full SHA"), this, [this, c]() {
        QApplication::clipboard()->setText(c.hash);
        showToast(QStringLiteral("Copied %1").arg(c.shortHash));
    });
    menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy")), QStringLiteral("Copy Commit Message"), this, [c]() {
        QApplication::clipboard()->setText(c.summary);
    });
    menu.exec(m_commitsList->viewport()->mapToGlobal(pos));
}

void GitLensWidget::showHistoryContextMenu(const QPoint &pos)
{
    QListWidgetItem *item = m_historyList->itemAt(pos);
    if (!item || m_activeRelFile.isEmpty()) {
        return;
    }
    const int idx = item->data(CommitIndex).toInt();
    if (idx < 0 || idx >= m_fileHistory.size()) {
        return;
    }
    const GitCommit c = m_fileHistory.at(idx);
    QMenu menu(this);
    menu.addAction(QIcon::fromTheme(QStringLiteral("vcs-diff")), QStringLiteral("Compare with Working Tree"), this, [this, c]() {
        compareCommitWithWorking(c.hash, m_activeRelFile);
    });
    menu.addAction(QIcon::fromTheme(QStringLiteral("document-open")), QStringLiteral("Open File at This Revision"), this, [this, c]() {
        openFileAtRevision(c.hash, m_activeRelFile);
    });
    menu.addAction(QIcon::fromTheme(QStringLiteral("vcs-commit")), QStringLiteral("Inspect Full Commit"), this, [this, c]() {
        inspectCommit(c.hash);
    });
    menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy")), QStringLiteral("Copy SHA"), this, [this, c]() {
        QApplication::clipboard()->setText(c.hash);
        showToast(QStringLiteral("Copied %1").arg(c.shortHash));
    });
    menu.exec(m_historyList->viewport()->mapToGlobal(pos));
}

void GitLensWidget::showStatusContextMenu(const QPoint &pos)
{
    QTreeWidgetItem *item = m_statusTree->itemAt(pos);
    if (!item) {
        return;
    }
    const QString rel = item->data(0, ItemPath).toString();
    if (rel.isEmpty()) {
        return;
    }
    m_statusTree->setCurrentItem(item);
    const bool staged = item->data(0, ItemStaged).toBool();

    QMenu menu(this);
    if (staged) {
        menu.addAction(QIcon::fromTheme(QStringLiteral("list-remove")), QStringLiteral("Unstage File"), this, &GitLensWidget::doUnstageSelected);
    } else {
        menu.addAction(QIcon::fromTheme(QStringLiteral("list-add")), QStringLiteral("Stage File"), this, &GitLensWidget::doStageSelected);
        menu.addAction(QIcon::fromTheme(QStringLiteral("edit-undo")), QStringLiteral("Discard Changes…"), this, &GitLensWidget::doDiscardSelected);
    }
    menu.addSeparator();
    menu.addAction(QIcon::fromTheme(QStringLiteral("vcs-diff")), QStringLiteral("Open Diff in Tab"), this, [this, rel, staged]() {
        openStatusDiffInTab(rel, staged);
    });
    menu.addAction(QIcon::fromTheme(QStringLiteral("document-open")), QStringLiteral("Open File"), this, [this, rel]() {
        Q_EMIT openFileRequested(QDir(m_repoRoot).filePath(rel));
    });
    menu.exec(m_statusTree->viewport()->mapToGlobal(pos));
}

void GitLensWidget::showRefsContextMenu(const QPoint &pos)
{
    QTreeWidgetItem *item = m_refsTree->itemAt(pos);
    if (!item) {
        return;
    }
    const QString kind = item->data(0, ItemKind).toString();
    const QString name = item->data(0, RefName).toString();
    const QString hash = item->data(0, RefHash).toString();
    if (kind.isEmpty() || name.isEmpty()) {
        return;
    }

    QMenu menu(this);
    if (kind == QLatin1String("branch") || kind == QLatin1String("remote")) {
        menu.addAction(QIcon::fromTheme(QStringLiteral("vcs-branch")), QStringLiteral("Checkout '%1'").arg(name), this, [this, name]() {
            runGitMutation([name](const QString &root, QString *err) { return GitEngine::checkoutBranch(root, name, err); },
                           QStringLiteral("Switched to %1").arg(name),
                           true);
        });
        menu.addAction(QIcon::fromTheme(QStringLiteral("list-add")), QStringLiteral("Create New Branch from Here…"), this, [this, name]() {
            bool ok = false;
            const QString newName = QInputDialog::getText(this, QStringLiteral("Create Branch"), QStringLiteral("New branch name:"), QLineEdit::Normal, {}, &ok).trimmed();
            if (!ok || newName.isEmpty()) {
                return;
            }
            runGitMutation([newName, name](const QString &root, QString *err) { return GitEngine::createBranch(root, newName, name, err); },
                           QStringLiteral("Created and switched to %1").arg(newName),
                           true);
        });
    } else if (kind == QLatin1String("stash")) {
        const QString stashLabel = item->text(0);
        menu.addAction(QIcon::fromTheme(QStringLiteral("vcs-diff")), QStringLiteral("Show Stash Diff"), this, [this, name, stashLabel, hash]() {
            const QString root = m_repoRoot;
            QPointer<GitLensWidget> self(this);
            (void)QtConcurrent::run(&m_pool, [self, root, name, stashLabel, hash]() {
                const QString diff = GitEngine::loadStashDiff(root, name);
                if (!self) {
                    return;
                }
                QMetaObject::invokeMethod(
                    self,
                    [self, name, stashLabel, diff, hash]() {
                        if (self) {
                            Q_EMIT self->openDiffTabRequested(QStringLiteral("Stash %1").arg(name), stashLabel, diff, hash);
                        }
                    },
                    Qt::QueuedConnection);
            });
        });
        menu.addAction(QIcon::fromTheme(QStringLiteral("dialog-ok-apply")), QStringLiteral("Apply Stash"), this, [this, name]() {
            runGitMutation([name](const QString &root, QString *err) { return GitEngine::stashAction(root, QStringLiteral("apply"), name, err); },
                           QStringLiteral("Applied %1").arg(name),
                           true);
        });
        menu.addAction(QIcon::fromTheme(QStringLiteral("go-up")), QStringLiteral("Pop Stash"), this, [this, name]() {
            runGitMutation([name](const QString &root, QString *err) { return GitEngine::stashAction(root, QStringLiteral("pop"), name, err); },
                           QStringLiteral("Popped %1").arg(name),
                           true);
        });
        menu.addAction(QIcon::fromTheme(QStringLiteral("edit-delete")), QStringLiteral("Drop Stash…"), this, [this, name]() {
            if (QMessageBox::question(this, QStringLiteral("Drop Stash"), QStringLiteral("Permanently drop %1?").arg(name)) != QMessageBox::Yes) {
                return;
            }
            runGitMutation([name](const QString &root, QString *err) { return GitEngine::stashAction(root, QStringLiteral("drop"), name, err); },
                           QStringLiteral("Dropped %1").arg(name),
                           true);
        });
    }

    if (!hash.isEmpty()) {
        menu.addSeparator();
        menu.addAction(QIcon::fromTheme(QStringLiteral("vcs-commit")), QStringLiteral("Inspect Commit"), this, [this, hash]() {
            inspectCommit(hash);
        });
    }
    menu.exec(m_refsTree->viewport()->mapToGlobal(pos));
}

void GitLensWidget::doStageAll()
{
    if (m_repoRoot.isEmpty()) {
        return;
    }
    runGitMutation([](const QString &root, QString *err) { return GitEngine::stageAll(root, err); },
                   QStringLiteral("Staged all changes"),
                   false);
}

void GitLensWidget::doCommit()
{
    if (m_repoRoot.isEmpty()) {
        return;
    }
    const QString msg = m_commitMsgEdit->text().trimmed();
    if (msg.isEmpty()) {
        showToast(QStringLiteral("Enter a commit message first."), true);
        return;
    }
    if (m_summary.stagedCount <= 0) {
        if (m_summary.unstagedCount + m_summary.untrackedCount > 0) {
            showToast(QStringLiteral("No staged files to commit. Stage changes first (or click Stage All)."), true);
        } else {
            showToast(QStringLiteral("Nothing to commit — working tree is clean."), true);
        }
        return;
    }
    if (m_commitBtn) {
        m_commitBtn->setEnabled(false);
    }
    const QString root = m_repoRoot;
    QPointer<GitLensWidget> self(this);
    (void)QtConcurrent::run(&m_pool, [self, root, msg]() {
        QString err;
        const bool ok = GitEngine::commitStaged(root, msg, &err);
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, ok, err]() {
                if (!self) {
                    return;
                }
                if (self->m_commitBtn) {
                    self->m_commitBtn->setEnabled(true);
                }
                if (ok) {
                    self->m_commitMsgEdit->clear();
                    self->showToast(QStringLiteral("Committed successfully"));
                    self->refreshAll();
                    Q_EMIT self->repoMutated();
                } else {
                    self->showToast(err.isEmpty() ? QStringLiteral("Commit failed.") : err, true);
                }
            },
            Qt::QueuedConnection);
    });
}

void GitLensWidget::updateAiCommitButtonUi()
{
    const bool busy = m_aiContextLoading || (m_aiGenerator && m_aiGenerator->isBusy());
    if (m_aiCommitBtn) {
        if (busy) {
            m_aiCommitBtn->setToolTip(QStringLiteral("Generating commit message… Click to cancel"));
            if (!m_aiAnimTimer.isActive()) {
                m_aiAnimPhase = 0;
                m_aiAnimTimer.start();
            }
            m_aiCommitBtn->setIcon(makeSparklesIcon(m_accentCol, true, m_aiAnimPhase));
        } else {
            m_aiAnimTimer.stop();
            m_aiCommitBtn->setToolTip(QStringLiteral("Generate commit message with AI (Kate Copilot)"));
            m_aiCommitBtn->setIcon(makeSparklesIcon(m_accentCol, false, 0));
        }
    }
    if (m_commitMsgEdit) {
        m_commitMsgEdit->setPlaceholderText(
            busy ? QStringLiteral("Generating commit message with AI…")
                 : QStringLiteral("Commit message (Enter to commit staged)…"));
    }
}

void GitLensWidget::doGenerateCommitMessage()
{
    if (m_repoRoot.isEmpty()) {
        showToast(QStringLiteral("Open a Git repository first."), true);
        return;
    }

    // Clicking while busy cancels the in-flight request cleanly
    if (m_aiContextLoading || (m_aiGenerator && m_aiGenerator->isBusy())) {
        ++m_aiGen;
        m_aiContextLoading = false;
        if (m_aiGenerator) {
            m_aiGenerator->cancel();
        }
        updateAiCommitButtonUi();
        showToast(QStringLiteral("AI commit generation cancelled"));
        return;
    }

    const quint64 gen = ++m_aiGen;
    const QString root = m_repoRoot;
    m_aiContextLoading = true;
    updateAiCommitButtonUi();

    QPointer<GitLensWidget> self(this);
    (void)QtConcurrent::run(&m_pool, [self, root, gen]() {
        const GitCommitContext ctx = GitEngine::loadCommitContext(root, 12000);
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, ctx, gen]() {
                if (!self || gen != self->m_aiGen) {
                    return;
                }
                self->m_aiContextLoading = false;
                if (!ctx.hasChanges) {
                    self->updateAiCommitButtonUi();
                    self->showToast(QStringLiteral("No staged or modified files to summarize."), true);
                    return;
                }
                self->m_aiGenerator->generate(ctx);
                self->updateAiCommitButtonUi();
            },
            Qt::QueuedConnection);
    });
}

void GitLensWidget::showToast(const QString &msg, bool isError)
{
    if (!m_toastLbl) {
        return;
    }
    m_toastLbl->setStyleSheet(isError
                                  ? QStringLiteral("background-color: rgba(239,68,68,0.22); color: #fca5a5; padding: 4px 8px;")
                                  : QStringLiteral("background-color: rgba(34,197,94,0.20); color: #86efac; padding: 4px 8px;"));
    m_toastLbl->setText(msg);
    m_toastLbl->setVisible(true);
    m_toastTimer.start();
}

void GitLensWidget::applyTheme(const KSyntaxHighlighting::Theme &theme)
{
    if (m_applyingStyle) {
        return;
    }
    m_applyingStyle = true;

    // Match Kate's native window chrome (QApplication::palette() — e.g. BreezeDark #232629 / #1b1e20)
    // so GitLens looks 100% native alongside Terminal, File Explorer, and Kate's built-in tool views.
    const QPalette pal = QApplication::palette();
    const QColor winBg = pal.color(QPalette::Window);
    const QColor baseBg = pal.color(QPalette::Base);
    const QColor btnBg = pal.color(QPalette::Button);
    const QColor midCol = pal.color(QPalette::Mid);
    const QColor txtCol = pal.color(QPalette::WindowText);
    const QColor hiCol = pal.color(QPalette::Highlight);

    m_isDark = winBg.lightness() < 128;
    m_bgCol = baseBg.isValid() ? baseBg : winBg;
    m_panelCol = winBg.isValid() ? winBg : m_panelCol;
    m_buttonCol = btnBg.isValid() ? btnBg : m_panelCol;
    m_fgCol = txtCol.isValid() ? txtCol : m_fgCol;
    m_borderCol = midCol.isValid() ? blendColors(m_panelCol, midCol, 0.72) : blendColors(m_bgCol, m_fgCol, 0.16);
    m_accentCol = hiCol.isValid() ? hiCol : m_accentCol;

    if (auto *del = dynamic_cast<CommitGraphDelegate *>(m_commitsList->itemDelegate())) {
        del->setThemeColors(m_fgCol, m_bgCol, m_accentCol, m_isDark);
    }
    if (m_statusDelegate) {
        m_statusDelegate->setThemeColors(m_fgCol, m_bgCol, m_panelCol, m_borderCol, m_accentCol, m_isDark);
    }
    if (m_commitFilesDelegate) {
        m_commitFilesDelegate->setThemeColors(m_fgCol, m_bgCol, m_panelCol, m_borderCol, m_accentCol, m_isDark);
    }
    if (m_historyDelegate) {
        m_historyDelegate->setThemeColors(m_fgCol, m_bgCol, m_accentCol, m_isDark);
    }
    if (m_commitFilesFullDiffBtn) {
        m_commitFilesFullDiffBtn->setIcon(makeCommitEyeIcon(m_fgCol));
    }
    if (theme.isValid()) {
        m_historyDiff->applyTheme(theme);
    } else {
        m_historyDiff->refreshChromeAndFont();
    }

    applyStylesheet();
    updateAiCommitButtonUi();
    m_commitsList->viewport()->update();
    m_statusTree->viewport()->update();
    m_commitFilesTree->viewport()->update();
    m_historyList->viewport()->update();
    m_applyingStyle = false;
}

void GitLensWidget::applyStylesheet()
{
    const QString scrollThumb = m_isDark ? QStringLiteral("rgba(239,240,241,0.22)") : QStringLiteral("rgba(35,38,41,0.22)");
    const QString scrollHover = m_isDark ? QStringLiteral("rgba(239,240,241,0.40)") : QStringLiteral("rgba(35,38,41,0.40)");

    setStyleSheet(QStringLiteral(
                      "#GitLensHeader { background-color: %1; border-bottom: 1px solid %2; color: %3; }"
                      "#GitBranchPill { background-color: %11; color: %3; border: 1px solid %2; border-radius: 5px; padding: 2px 9px; }"
                      "#GitBranchPill:hover { border-color: %4; background-color: rgba(%5,%6,%7,0.18); }"
                      "#GitAheadBehindPill { background-color: rgba(%5,%6,%7,0.20); color: %4; border-radius: 8px; padding: 1px 6px; font-weight: 600; }"
                      "#GitDirtyPill { background-color: rgba(251,191,36,0.18); color: #fbbf24; border-radius: 8px; padding: 1px 6px; font-weight: 600; }"
                      "#GitLensHeader QToolButton { color: %3; border: 1px solid transparent; border-radius: 4px; padding: 2px 6px; }"
                      "#GitSyncBar { background-color: %11; border: 1px solid %2; border-radius: 5px; }"
                      "#GitSyncBar QToolButton { background: transparent; color: %3; border: 0; border-radius: 0px; padding: 2px 6px; font-weight: 500; }"
                      "#GitSyncBar QToolButton#GitSyncMid { border-left: 1px solid %2; border-right: 1px solid %2; }"
                      "#GitSyncBar QToolButton:hover { background-color: rgba(%5,%6,%7,0.18); color: %3; }"
                      "#GitLensHeader QToolButton:hover { background-color: rgba(128,128,128,0.18); }"
                      "#GitLensHeader QToolButton:checked { background-color: rgba(%5,%6,%7,0.24); border-color: %4; }"
                      "QTabWidget::pane { border: 0; background-color: %8; }"
                      "QTabBar { background-color: %1; border-bottom: 1px solid %2; }"
                      "QTabBar::tab { background: transparent; color: %3; padding: 6px 10px; border: 0; border-bottom: 2px solid transparent; }"
                      "QTabBar::tab:hover { background-color: rgba(128,128,128,0.12); }"
                      "QTabBar::tab:selected { color: %3; border-bottom: 2px solid %4; font-weight: 600; }"
                      "QListWidget, QTreeWidget { background-color: %8; color: %3; border: 0; outline: 0; }"
                      "QTreeView#GitFilesTree { show-decoration-selected: 1; }"
                      "QTreeView#GitFilesTree::branch { background: transparent; border-image: none; }"
                      "QTreeView#GitFilesTree::branch:has-siblings:!adjoins-item { border-image: none; image: none; }"
                      "QTreeView#GitFilesTree::branch:has-siblings:adjoins-item { border-image: none; image: none; }"
                      "QTreeView#GitFilesTree::branch:!has-children:!has-siblings:adjoins-item { border-image: none; image: none; }"
                      "QLineEdit { background-color: %8; color: %3; border: 1px solid %2; border-radius: 4px; padding: 4px 7px; }"
                      "QLineEdit:focus { border-color: %4; }"
                      "#GitCommitInputFrame { background-color: %8; border: 1px solid %2; border-radius: 4px; }"
                      "#GitCommitInputFrame[focused=\"true\"] { border-color: %4; }"
                      "QLineEdit#GitCommitMsgEdit { background: transparent; border: 0; border-radius: 0px; padding: 4px 2px 4px 7px; }"
                      "QToolButton#GitAiCommitBtn { background: transparent; border: 0; border-radius: 3px; padding: 2px; }"
                      "QToolButton#GitAiCommitBtn:hover { background-color: rgba(%5,%6,%7,0.22); }"
                      "QPushButton { background-color: %11; color: %3; border: 1px solid %2; border-radius: 4px; padding: 4px 10px; font-weight: 600; }"
                      "QPushButton:hover { border-color: %4; background-color: rgba(%5,%6,%7,0.22); }"
                      "QToolButton { color: %3; border: 1px solid transparent; border-radius: 4px; padding: 2px 5px; }"
                      "QToolButton:hover { background-color: rgba(128,128,128,0.16); }"
                      "QToolButton:checked { background-color: rgba(%5,%6,%7,0.22); border-color: %4; }"
                      "QSplitter::handle { background-color: %2; height: 2px; }"
                      "QScrollBar:vertical { background: transparent; width: 8px; margin: 2px; }"
                      "QScrollBar::handle:vertical { background: %9; border-radius: 4px; min-height: 24px; }"
                      "QScrollBar::handle:vertical:hover { background: %10; }"
                      "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }"
                      "QScrollBar:horizontal { background: transparent; height: 8px; margin: 2px; }"
                      "QScrollBar::handle:horizontal { background: %9; border-radius: 4px; min-width: 24px; }"
                      "QScrollBar::handle:horizontal:hover { background: %10; }"
                      "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0px; }")
                      .arg(m_panelCol.name(),
                           m_borderCol.name(),
                           m_fgCol.name(),
                           m_accentCol.name(),
                           QString::number(m_accentCol.red()),
                           QString::number(m_accentCol.green()),
                           QString::number(m_accentCol.blue()),
                           m_bgCol.name(),
                           scrollThumb,
                           scrollHover,
                           m_buttonCol.name()));
}
