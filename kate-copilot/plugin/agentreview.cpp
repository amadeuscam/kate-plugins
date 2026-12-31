#include "agentreview.h"

#include "chatrenderer.h"
#include "inlineeditwidget.h"

#include <KTextEditor/Attribute>
#include <KTextEditor/Document>
#include <KTextEditor/Editor>
#include <KTextEditor/MainWindow>
#include <KTextEditor/MovingRange>
#include <KTextEditor/View>
#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QSaveFile>
#include <QTextBrowser>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>

AgentReviewManager::AgentReviewManager(KTextEditor::MainWindow *mainWindow, QObject *parent)
    : QObject(parent)
    , m_mainWindow(mainWindow)
{
    if (m_mainWindow) {
        connect(m_mainWindow, &KTextEditor::MainWindow::viewChanged, this, &AgentReviewManager::onActiveViewChanged);
    }
    if (KTextEditor::Editor *ed = KTextEditor::Editor::instance()) {
        connect(ed, &KTextEditor::Editor::configChanged, this, [this](KTextEditor::Editor *) {
            restyleAllFloatingBars();
        });
    }
}

AgentReviewManager::~AgentReviewManager()
{
    for (auto it = m_pending.begin(); it != m_pending.end(); ++it) {
        clearHighlights(it.value());
        destroyFloatingBar(it.value());
    }
    m_pending.clear();
    m_order.clear();
}

QString AgentReviewManager::normalizePath(const QString &path)
{
    const QString cleaned = QDir::cleanPath(path.trimmed());
    if (cleaned.isEmpty()) {
        return QString();
    }
    const QString canon = QFileInfo(cleaned).canonicalFilePath();
    return canon.isEmpty() ? cleaned : canon;
}

void AgentReviewManager::computeDiffHunks(const QString &originalText,
                                          const QString &updatedText,
                                          QVector<DiffHunk> &hunksOut,
                                          int &addedOut,
                                          int &removedOut)
{
    hunksOut.clear();
    addedOut = 0;
    removedOut = 0;

    auto splitLines = [](const QString &s) -> QStringList {
        if (s.isEmpty()) {
            return {};
        }
        QString norm = s;
        norm.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        norm.replace(QLatin1Char('\r'), QLatin1Char('\n'));
        QStringList list = norm.split(QLatin1Char('\n'));
        if (!list.isEmpty() && list.last().isEmpty()) {
            list.removeLast();
        }
        return list;
    };

    const QStringList a = splitLines(originalText);
    const QStringList b = splitLines(updatedText);
    const int n = a.size();
    const int m = b.size();

    // Trim common prefix and suffix so LCS stays small and fast even on large files
    int pref = 0;
    while (pref < n && pref < m && a.at(pref) == b.at(pref)) {
        ++pref;
    }
    int suf = 0;
    while (suf < (n - pref) && suf < (m - pref) && a.at(n - 1 - suf) == b.at(m - 1 - suf)) {
        ++suf;
    }

    const int midN = n - pref - suf;
    const int midM = m - pref - suf;
    if (midN == 0 && midM == 0) {
        return;
    }

    // Fallback single hunk if middle section is huge (> 900x900)
    if (static_cast<qint64>(midN) * static_cast<qint64>(midM) > 810000) {
        addedOut = midM;
        removedOut = midN;
        DiffHunk h;
        if (midM > 0) {
            h.newStartLine = pref;
            h.newEndLine = pref + midM - 1;
            h.isPureDelete = false;
        } else {
            h.newStartLine = qBound(0, pref, qMax(0, m - 1));
            h.newEndLine = h.newStartLine;
            h.isPureDelete = true;
        }
        hunksOut.append(h);
        return;
    }

    // Classic DP LCS on middle region
    QVector<int> dp((midN + 1) * (midM + 1), 0);
    auto at = [&](int i, int j) -> int & { return dp[i * (midM + 1) + j]; };
    for (int i = midN - 1; i >= 0; --i) {
        for (int j = midM - 1; j >= 0; --j) {
            if (a.at(pref + i) == b.at(pref + j)) {
                at(i, j) = at(i + 1, j + 1) + 1;
            } else {
                at(i, j) = qMax(at(i + 1, j), at(i, j + 1));
            }
        }
    }

    // Walk edits and group consecutive changed lines into clean hunks
    int i = 0;
    int j = 0;
    while (i < midN || j < midM) {
        if (i < midN && j < midM && a.at(pref + i) == b.at(pref + j)) {
            ++i;
            ++j;
            continue;
        }
        const int hunkNewStart = pref + j;
        int hunkAdded = 0;
        int hunkRemoved = 0;
        while (i < midN || j < midM) {
            if (i < midN && j < midM && a.at(pref + i) == b.at(pref + j)) {
                break;
            }
            if (j < midM && (i == midN || at(i, j + 1) >= at(i + 1, j))) {
                ++j;
                ++hunkAdded;
                ++addedOut;
            } else {
                ++i;
                ++hunkRemoved;
                ++removedOut;
            }
        }

        DiffHunk h;
        if (hunkAdded > 0) {
            h.newStartLine = hunkNewStart;
            h.newEndLine = hunkNewStart + hunkAdded - 1;
            h.isPureDelete = false;
        } else if (hunkRemoved > 0) {
            h.newStartLine = qBound(0, hunkNewStart, qMax(0, m - 1));
            h.newEndLine = h.newStartLine;
            h.isPureDelete = true;
        }

        if (!hunksOut.isEmpty() && !hunksOut.last().isPureDelete && !h.isPureDelete
            && h.newStartLine <= hunksOut.last().newEndLine + 1) {
            hunksOut.last().newEndLine = qMax(hunksOut.last().newEndLine, h.newEndLine);
        } else {
            hunksOut.append(h);
        }
    }
}

KTextEditor::View *AgentReviewManager::findViewForPath(const QString &normPath) const
{
    if (!m_mainWindow || normPath.isEmpty()) {
        return nullptr;
    }
    if (KTextEditor::View *av = m_mainWindow->activeView()) {
        if (av->document() && normalizePath(av->document()->url().toLocalFile()) == normPath) {
            return av;
        }
    }
    for (KTextEditor::View *v : m_mainWindow->views()) {
        if (v && v->document() && normalizePath(v->document()->url().toLocalFile()) == normPath) {
            return v;
        }
    }
    return nullptr;
}

KTextEditor::Document *AgentReviewManager::findDocumentForPath(const QString &normPath) const
{
    if (KTextEditor::View *v = findViewForPath(normPath)) {
        return v->document();
    }
    return nullptr;
}

void AgentReviewManager::recordAgentEdit(const AgentFileEdit &edit, bool focusEditor)
{
    const QString normPath = normalizePath(edit.path);
    if (normPath.isEmpty()) {
        return;
    }

    auto it = m_pending.find(normPath);
    if (it == m_pending.end()) {
        PendingEntry entry;
        entry.path = normPath;
        entry.relPath = edit.relPath.isEmpty() ? QFileInfo(normPath).fileName() : edit.relPath;
        entry.existedBefore = edit.existedBefore;
        entry.originalText = edit.originalText;
        entry.updatedText = edit.updatedText;
        computeDiffHunks(entry.originalText, entry.updatedText, entry.hunks, entry.addedLines, entry.removedLines);
        if (entry.addedLines == 0 && entry.removedLines == 0 && entry.originalText == entry.updatedText) {
            return;
        }
        m_pending.insert(normPath, entry);
        m_order.append(normPath);
    } else {
        // Merge subsequent agent edits to the same file while preserving the FIRST pre-agent snapshot!
        PendingEntry &entry = it.value();
        clearHighlights(entry);
        entry.updatedText = edit.updatedText;
        if (!edit.relPath.isEmpty()) {
            entry.relPath = edit.relPath;
        }
        computeDiffHunks(entry.originalText, entry.updatedText, entry.hunks, entry.addedLines, entry.removedLines);
        entry.currentHunk = qBound(0, entry.currentHunk, qMax(0, entry.hunks.size() - 1));
    }

    PendingEntry &entry = m_pending[normPath];

    // Reload open document or open the edited file in Kate so the user sees the change live in-editor!
    KTextEditor::View *view = findViewForPath(normPath);
    if (view && view->document()) {
        KTextEditor::Document *doc = view->document();
        if (!doc->isModified()) {
            doc->documentReload();
        } else {
            KTextEditor::Document::EditingTransaction tx(doc);
            doc->setText(entry.updatedText);
        }
        if (focusEditor && m_mainWindow) {
            m_mainWindow->activateView(doc);
        }
    } else if (focusEditor && m_mainWindow) {
        view = m_mainWindow->openUrl(QUrl::fromLocalFile(normPath));
    }

    if (view && view->document()) {
        entry.doc = view->document();
        applyHighlightsToDocument(entry);
        attachOrUpdateFloatingBar(entry, view);
        if (focusEditor && !entry.hunks.isEmpty()) {
            view->setCursorPosition(KTextEditor::Cursor(entry.hunks.first().newStartLine, 0));
        }
    }

    Q_EMIT pendingEditsChanged();
}

void AgentReviewManager::applyHighlightsToDocument(PendingEntry &entry)
{
    clearHighlights(entry);
    KTextEditor::Document *doc = entry.doc.data();
    if (!doc || entry.hunks.isEmpty()) {
        return;
    }

    const auto ep = KateCopilotUI::EditorPalette::fromEditor(QApplication::palette());
    const int totalLines = doc->lines();
    if (totalLines <= 0) {
        return;
    }

    // Soft translucent emerald green for added/modified lines, crimson accent for pure deletions
    KTextEditor::Attribute::Ptr addAttr(new KTextEditor::Attribute());
    addAttr->setBackground(ep.isDark ? QColor(34, 197, 94, 44) : QColor(34, 197, 94, 52));
    addAttr->setBackgroundFillWhitespace(true);

    KTextEditor::Attribute::Ptr delAttr(new KTextEditor::Attribute());
    delAttr->setBackground(ep.isDark ? QColor(244, 63, 94, 46) : QColor(244, 63, 94, 48));
    delAttr->setUnderlineStyle(QTextCharFormat::SingleUnderline);
    delAttr->setUnderlineColor(ep.errorFg);
    delAttr->setBackgroundFillWhitespace(true);

    // Connect invalidation signals once per document so theme refreshes never stack duplicate slots
    if (!m_connectedDocs.contains(doc)) {
        m_connectedDocs.insert(doc);
        connect(doc, &KTextEditor::Document::aboutToInvalidateMovingInterfaceContent, this, [this](KTextEditor::Document *d) {
            for (auto it = m_pending.begin(); it != m_pending.end(); ++it) {
                if (it.value().doc == d) {
                    clearHighlights(it.value());
                }
            }
        });
        connect(doc, &QObject::destroyed, this, [this, doc]() {
            m_connectedDocs.remove(doc);
            for (auto it = m_pending.begin(); it != m_pending.end(); ++it) {
                if (it.value().doc == doc) {
                    clearHighlights(it.value());
                    it.value().doc = nullptr;
                }
            }
        });
    }

    for (const DiffHunk &h : std::as_const(entry.hunks)) {
        const int sLine = qBound(0, h.newStartLine, totalLines - 1);
        const int eLine = qBound(sLine, h.newEndLine, totalLines - 1);

        KTextEditor::Range r;
        if (eLine + 1 < totalLines) {
            r = KTextEditor::Range(sLine, 0, eLine + 1, 0);
        } else {
            r = KTextEditor::Range(sLine, 0, eLine, doc->lineLength(eLine));
        }

        if (KTextEditor::MovingRange *mr = doc->newMovingRange(r, KTextEditor::MovingRange::DoNotExpand)) {
            mr->setAttribute(h.isPureDelete ? delAttr : addAttr);
            mr->setAttributeOnlyForViews(false);
            mr->setZDepth(-900.0);
            entry.ranges.append(mr);
        }
    }
}

void AgentReviewManager::clearHighlights(PendingEntry &entry)
{
    for (KTextEditor::MovingRange *mr : std::as_const(entry.ranges)) {
        delete mr;
    }
    entry.ranges.clear();
}

void AgentReviewManager::attachOrUpdateFloatingBar(PendingEntry &entry, KTextEditor::View *view)
{
    if (!view) {
        return;
    }
    if (entry.floatingBar && entry.barView != view) {
        destroyFloatingBar(entry);
    }

    const auto ep = KateCopilotUI::EditorPalette::fromEditor(QApplication::palette());

    if (!entry.floatingBar) {
        auto *bar = new QFrame(view);
        bar->setObjectName(QStringLiteral("copilotAgentReviewBar"));
        bar->setAutoFillBackground(true);

        auto *shadow = new QGraphicsDropShadowEffect(bar);
        shadow->setBlurRadius(18);
        shadow->setOffset(0, 4);
        shadow->setColor(QColor(0, 0, 0, ep.isDark ? 140 : 65));
        bar->setGraphicsEffect(shadow);

        auto *lay = new QHBoxLayout(bar);
        lay->setContentsMargins(10, 5, 8, 5);
        lay->setSpacing(6);

        auto *infoLbl = new QLabel(bar);
        infoLbl->setObjectName(QStringLiteral("agentBarInfo"));
        lay->addWidget(infoLbl);

        auto *prevBtn = new QToolButton(bar);
        prevBtn->setObjectName(QStringLiteral("agentBarNav"));
        prevBtn->setIcon(QIcon::fromTheme(QStringLiteral("go-up")));
        prevBtn->setIconSize(QSize(13, 13));
        prevBtn->setToolTip(QStringLiteral("Previous change"));
        lay->addWidget(prevBtn);

        auto *hunkLbl = new QLabel(bar);
        hunkLbl->setObjectName(QStringLiteral("agentBarHunk"));
        lay->addWidget(hunkLbl);

        auto *nextBtn = new QToolButton(bar);
        nextBtn->setObjectName(QStringLiteral("agentBarNav"));
        nextBtn->setIcon(QIcon::fromTheme(QStringLiteral("go-down")));
        nextBtn->setIconSize(QSize(13, 13));
        nextBtn->setToolTip(QStringLiteral("Next change"));
        lay->addWidget(nextBtn);

        auto *diffBtn = new QPushButton(QStringLiteral("Diff"), bar);
        diffBtn->setObjectName(QStringLiteral("agentBarDiff"));
        diffBtn->setToolTip(QStringLiteral("Inspect full unified diff"));
        lay->addWidget(diffBtn);

        auto *keepBtn = new QPushButton(QStringLiteral("✓ Keep"), bar);
        keepBtn->setObjectName(QStringLiteral("agentBarKeep"));
        keepBtn->setToolTip(QStringLiteral("Accept and keep Agent changes in this file"));
        lay->addWidget(keepBtn);

        auto *undoBtn = new QPushButton(QStringLiteral("↩ Undo"), bar);
        undoBtn->setObjectName(QStringLiteral("agentBarUndo"));
        undoBtn->setToolTip(QStringLiteral("Revert Agent changes and restore original file"));
        lay->addWidget(undoBtn);

        const QString pathKey = entry.path;
        connect(prevBtn, &QToolButton::clicked, this, [this, pathKey]() { navigateHunk(pathKey, -1); });
        connect(nextBtn, &QToolButton::clicked, this, [this, pathKey]() { navigateHunk(pathKey, +1); });
        connect(diffBtn, &QPushButton::clicked, this, [this, pathKey, view]() { showDiffDialog(pathKey, view); });
        connect(keepBtn, &QPushButton::clicked, this, [this, pathKey]() { keepFile(pathKey); });
        connect(undoBtn, &QPushButton::clicked, this, [this, pathKey]() { undoFile(pathKey); });

        view->installEventFilter(this);
        entry.barView = view;
        entry.floatingBar = bar;
        entry.barInfoLabel = infoLbl;
        entry.barHunkLabel = hunkLbl;
    }

    // Update labels & theme stylesheet
    if (entry.barInfoLabel) {
        const QString fname = QFileInfo(entry.path).fileName().toHtmlEscaped();
        entry.barInfoLabel->setText(
            QStringLiteral("<span style=\"color:%1; font-weight:700;\">✦ Agent</span>"
                           "&nbsp;&nbsp;<b style=\"color:%2;\">%3</b>"
                           "&nbsp;&nbsp;<span style=\"color:%4; font-weight:600;\">+%5</span>"
                           "&nbsp;<span style=\"color:%6; font-weight:600;\">-%7</span>")
                .arg(ep.accentText.name(), ep.editorFg.name(), fname, ep.successFg.name())
                .arg(entry.addedLines)
                .arg(ep.errorFg.name())
                .arg(entry.removedLines));
    }
    if (entry.barHunkLabel) {
        const int totalH = entry.hunks.size();
        if (totalH > 0) {
            entry.barHunkLabel->setText(QStringLiteral("%1/%2").arg(entry.currentHunk + 1).arg(totalH));
        } else {
            entry.barHunkLabel->setText(QStringLiteral("0/0"));
        }
    }

    const QColor barBg = KateCopilotUI::blendColors(ep.cardBg, ep.panelBg, 0.35);
    const QColor keepBg = ep.successFg;
    const QColor keepHover = ep.isDark ? keepBg.lighter(112) : keepBg.darker(110);
    const QColor keepFg = (keepBg.lightness() > 135) ? QColor(QStringLiteral("#0b0f17")) : QColor(Qt::white);

    entry.floatingBar->setStyleSheet(
        QStringLiteral(
            "QFrame#copilotAgentReviewBar { background-color: %1; border: 1px solid %2; border-radius: 9px; }"
            "QLabel#agentBarInfo { font-size: 11px; }"
            "QLabel#agentBarHunk { color: %3; font-size: 11px; min-width: 24px; qproperty-alignment: AlignCenter; }"
            "QToolButton#agentBarNav { background: transparent; border: 1px solid transparent; border-radius: 5px; padding: 3px; }"
            "QToolButton#agentBarNav:hover { background-color: %4; border-color: %5; }"
            "QPushButton#agentBarDiff { background-color: %6; color: %7; border: 1px solid %5; border-radius: 6px; padding: 4px 10px; font-size: 11px; font-weight: 600; }"
            "QPushButton#agentBarDiff:hover { background-color: %4; border-color: %2; color: %8; }"
            "QPushButton#agentBarKeep { background-color: %9; color: %10; border: none; border-radius: 6px; padding: 4px 11px; font-size: 11px; font-weight: 700; }"
            "QPushButton#agentBarKeep:hover { background-color: %11; }"
            "QPushButton#agentBarUndo { background-color: %12; color: %13; border: 1px solid %14; border-radius: 6px; padding: 4px 10px; font-size: 11px; font-weight: 600; }"
            "QPushButton#agentBarUndo:hover { background-color: %13; color: #ffffff; }")
            .arg(barBg.name(),
                 ep.accentBorder.name(),
                 ep.mutedFg.name(),
                 ep.accentSoftBg.name(),
                 ep.strongBorder.name(),
                 ep.inputBg.name(),
                 ep.editorFg.name(),
                 ep.accentText.name(),
                 keepBg.name(),
                 keepFg.name(),
                 keepHover.name(),
                 ep.errorBg.name(),
                 ep.errorFg.name(),
                 ep.errorBorder.name()));

    entry.floatingBar->adjustSize();
    positionFloatingBar(entry);
    entry.floatingBar->show();
    entry.floatingBar->raise();
}

void AgentReviewManager::destroyFloatingBar(PendingEntry &entry)
{
    if (entry.barView) {
        entry.barView->removeEventFilter(this);
        entry.barView = nullptr;
    }
    if (entry.floatingBar) {
        entry.floatingBar->hide();
        entry.floatingBar->deleteLater();
        entry.floatingBar = nullptr;
    }
    entry.barInfoLabel = nullptr;
    entry.barHunkLabel = nullptr;
}

void AgentReviewManager::positionFloatingBar(PendingEntry &entry)
{
    if (!entry.floatingBar || !entry.barView) {
        return;
    }
    entry.floatingBar->adjustSize();
    const QSize barSz = entry.floatingBar->sizeHint();
    const int vw = entry.barView->width();
    const int vh = entry.barView->height();
    const int x = qMax(12, (vw - barSz.width()) / 2);
    const int y = qMax(10, vh - barSz.height() - 22);
    entry.floatingBar->setGeometry(x, y, qMin(barSz.width(), qMax(180, vw - 24)), barSz.height());
}

void AgentReviewManager::restyleAllFloatingBars()
{
    for (auto it = m_pending.begin(); it != m_pending.end(); ++it) {
        if (it.value().doc) {
            applyHighlightsToDocument(it.value());
        }
        if (it.value().barView) {
            attachOrUpdateFloatingBar(it.value(), it.value().barView);
        }
    }
}

bool AgentReviewManager::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::Resize || event->type() == QEvent::Show) {
        for (auto it = m_pending.begin(); it != m_pending.end(); ++it) {
            if (it.value().barView == watched && it.value().floatingBar) {
                positionFloatingBar(it.value());
            }
        }
    }
    return QObject::eventFilter(watched, event);
}

void AgentReviewManager::onActiveViewChanged(KTextEditor::View *view)
{
    if (!view || !view->document()) {
        return;
    }
    const QString normPath = normalizePath(view->document()->url().toLocalFile());
    auto it = m_pending.find(normPath);
    if (it == m_pending.end()) {
        return;
    }
    PendingEntry &entry = it.value();
    if (entry.doc != view->document() || entry.ranges.isEmpty()) {
        entry.doc = view->document();
        applyHighlightsToDocument(entry);
    }
    attachOrUpdateFloatingBar(entry, view);
}

void AgentReviewManager::keepFile(const QString &path)
{
    const QString normPath = normalizePath(path);
    auto it = m_pending.find(normPath);
    if (it == m_pending.end()) {
        return;
    }
    clearHighlights(it.value());
    destroyFloatingBar(it.value());
    m_pending.erase(it);
    m_order.removeAll(normPath);
    Q_EMIT pendingEditsChanged();
}

void AgentReviewManager::undoFile(const QString &path)
{
    const QString normPath = normalizePath(path);
    auto it = m_pending.find(normPath);
    if (it == m_pending.end()) {
        return;
    }
    const bool existedBefore = it.value().existedBefore;
    const QString originalText = it.value().originalText;
    KTextEditor::Document *doc = it.value().doc ? it.value().doc.data() : findDocumentForPath(normPath);

    clearHighlights(it.value());
    destroyFloatingBar(it.value());
    m_pending.erase(it);
    m_order.removeAll(normPath);

    if (existedBefore) {
        QSaveFile sf(normPath);
        if (sf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            sf.write(originalText.toUtf8());
            sf.commit();
        }
        if (doc) {
            if (!doc->isModified()) {
                doc->documentReload();
            } else {
                KTextEditor::Document::EditingTransaction tx(doc);
                doc->setText(originalText);
                doc->documentSave();
            }
        }
    } else {
        if (doc && m_mainWindow) {
            if (KTextEditor::View *v = findViewForPath(normPath)) {
                m_mainWindow->closeView(v);
            }
        }
        QFile::remove(normPath);
    }

    Q_EMIT pendingEditsChanged();
}

void AgentReviewManager::keepAll()
{
    const QStringList paths = m_order;
    for (const QString &p : paths) {
        keepFile(p);
    }
}

void AgentReviewManager::undoAll()
{
    const QStringList paths = m_order;
    for (const QString &p : paths) {
        undoFile(p);
    }
}

void AgentReviewManager::focusFile(const QString &path)
{
    const QString normPath = normalizePath(path);
    auto it = m_pending.find(normPath);
    if (it == m_pending.end() || !m_mainWindow) {
        return;
    }
    PendingEntry &entry = it.value();
    KTextEditor::View *view = findViewForPath(normPath);
    if (view && view->document()) {
        m_mainWindow->activateView(view->document());
    } else {
        view = m_mainWindow->openUrl(QUrl::fromLocalFile(normPath));
    }
    if (view && view->document()) {
        entry.doc = view->document();
        if (entry.ranges.isEmpty()) {
            applyHighlightsToDocument(entry);
        }
        attachOrUpdateFloatingBar(entry, view);
        if (!entry.hunks.isEmpty()) {
            const int hi = qBound(0, entry.currentHunk, entry.hunks.size() - 1);
            view->setCursorPosition(KTextEditor::Cursor(entry.hunks.at(hi).newStartLine, 0));
        }
        view->setFocus();
    }
}

void AgentReviewManager::navigateHunk(const QString &path, int delta)
{
    const QString normPath = normalizePath(path);
    auto it = m_pending.find(normPath);
    if (it == m_pending.end() || it.value().hunks.isEmpty()) {
        return;
    }
    PendingEntry &entry = it.value();
    const int count = entry.hunks.size();
    entry.currentHunk = (entry.currentHunk + delta + count) % count;
    KTextEditor::View *view = entry.barView ? entry.barView.data() : findViewForPath(normPath);
    if (view) {
        view->setCursorPosition(KTextEditor::Cursor(entry.hunks.at(entry.currentHunk).newStartLine, 0));
        attachOrUpdateFloatingBar(entry, view);
    }
}

void AgentReviewManager::showDiffDialog(const QString &path, QWidget *dialogParent)
{
    const QString normPath = normalizePath(path);
    auto it = m_pending.find(normPath);
    if (it == m_pending.end()) {
        return;
    }
    const PendingEntry entry = it.value();

    QDialog dlg(dialogParent ? dialogParent : (m_mainWindow ? m_mainWindow->window() : nullptr));
    dlg.setWindowTitle(QStringLiteral("Review Agent Changes — %1").arg(entry.relPath));
    dlg.resize(820, 560);

    const auto ep = KateCopilotUI::EditorPalette::fromEditor(QApplication::palette());
    dlg.setStyleSheet(QStringLiteral("QDialog { background-color: %1; color: %2; }")
                          .arg(ep.panelBg.name(), ep.editorFg.name()));

    auto *vbox = new QVBoxLayout(&dlg);
    int added = 0;
    int removed = 0;
    QString langHint;
    if (entry.doc && !entry.doc->highlightingMode().isEmpty() && entry.doc->highlightingMode() != QStringLiteral("None")) {
        langHint = entry.doc->highlightingMode();
    } else {
        langHint = QFileInfo(entry.path).suffix();
    }
    const QString diffHtml = InlineEditWidget::renderUnifiedDiffHtml(
        entry.originalText, entry.updatedText, true, ep.isDark, added, removed, langHint, /*contextLines=*/5);

    auto *hdr = new QLabel(
        QStringLiteral("<b>%1</b> &nbsp; (<span style=\"color:%2;\">+%3</span> / <span style=\"color:%4;\">-%5</span> lines)%6")
            .arg(entry.relPath.toHtmlEscaped(), ep.successFg.name())
            .arg(added)
            .arg(ep.errorFg.name())
            .arg(removed)
            .arg(entry.existedBefore ? QString() : QStringLiteral(" &nbsp;<i>(new file)</i>")),
        &dlg);
    vbox->addWidget(hdr);

    auto *browser = new QTextBrowser(&dlg);
    browser->setReadOnly(true);
    browser->setLineWrapMode(QTextEdit::NoWrap);
    browser->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    browser->setStyleSheet(QStringLiteral(
                               "QTextBrowser { background-color: %1; color: %2; border: 1px solid %3; border-radius: 6px; }"
                               "QScrollBar:vertical { background: transparent; width: 9px; margin: 2px; }"
                               "QScrollBar::handle:vertical { background: %4; border-radius: 4px; min-height: 24px; }"
                               "QScrollBar::handle:vertical:hover { background: %5; }"
                               "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }"
                               "QScrollBar:horizontal { background: transparent; height: 9px; margin: 2px; }"
                               "QScrollBar::handle:horizontal { background: %4; border-radius: 4px; min-width: 24px; }"
                               "QScrollBar::handle:horizontal:hover { background: %5; }"
                               "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0px; }")
                               .arg(ep.editorBg.name(), ep.editorFg.name(), ep.border.name(), ep.scrollbarHandle.name(), ep.scrollbarHover.name()));
    browser->setHtml(diffHtml);
    vbox->addWidget(browser, 1);

    auto *buttons = new QDialogButtonBox(&dlg);
    auto *keepBtn = buttons->addButton(QStringLiteral("✓ Keep Changes"), QDialogButtonBox::AcceptRole);
    const QColor keepFg = (ep.successFg.lightness() > 135) ? QColor(QStringLiteral("#0b0f17")) : QColor(Qt::white);
    keepBtn->setStyleSheet(QStringLiteral(
                               "QPushButton { background-color: %1; color: %2; border: none; border-radius: 6px; padding: 6px 14px; font-weight: 700; }"
                               "QPushButton:hover { background-color: %3; }")
                               .arg(ep.successFg.name(), keepFg.name(), ep.isDark ? ep.successFg.lighter(112).name() : ep.successFg.darker(110).name()));

    auto *undoBtn = buttons->addButton(QStringLiteral("↩ Undo & Revert"), QDialogButtonBox::DestructiveRole);
    undoBtn->setStyleSheet(QStringLiteral(
                               "QPushButton { background-color: %1; color: %2; border: 1px solid %3; border-radius: 6px; padding: 6px 14px; font-weight: 600; }"
                               "QPushButton:hover { background-color: %2; color: #ffffff; }")
                               .arg(ep.errorBg.name(), ep.errorFg.name(), ep.errorBorder.name()));

    buttons->addButton(QStringLiteral("Close"), QDialogButtonBox::RejectRole);

    int choice = 0; // 1 = keep, 2 = undo
    connect(keepBtn, &QPushButton::clicked, &dlg, [&]() {
        choice = 1;
        dlg.accept();
    });
    connect(undoBtn, &QPushButton::clicked, &dlg, [&]() {
        choice = 2;
        dlg.accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    vbox->addWidget(buttons);

    dlg.exec();
    if (choice == 1) {
        keepFile(normPath);
    } else if (choice == 2) {
        undoFile(normPath);
    }
}

bool AgentReviewManager::hasPendingPath(const QString &path) const
{
    return m_pending.contains(normalizePath(path));
}

QVector<AgentReviewManager::PendingSummary> AgentReviewManager::pendingSummaries() const
{
    QVector<PendingSummary> out;
    out.reserve(m_order.size());
    for (const QString &p : m_order) {
        auto it = m_pending.constFind(p);
        if (it != m_pending.constEnd()) {
            const PendingEntry &e = it.value();
            out.append({e.path, e.relPath, e.existedBefore, e.addedLines, e.removedLines, static_cast<int>(e.hunks.size())});
        }
    }
    return out;
}
