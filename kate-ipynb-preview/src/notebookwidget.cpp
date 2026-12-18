/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "notebookwidget.h"
#include "notebookansi.h"
#include "notebookpopups.h"

#include <KLocalizedString>
#include <KTextEditor/Document>

#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QSplitter>
#include <QStringConverter>
#include <QTextStream>
#include <QToolButton>
#include <QTreeWidget>
#include <QUndoCommand>
#include <QUuid>
#include <QVBoxLayout>

namespace KateNotebook
{

namespace
{

void reloadWrappedNotebook(KTextEditor::Document *doc)
{
    if (!doc || !doc->openingError() || doc->isModified() || doc->isReadWrite() || !doc->url().isLocalFile()) {
        return;
    }

    const QFileInfo info(doc->url().toLocalFile());
    if (!info.isFile() || !info.isWritable()) {
        return;
    }
    QFile file(info.filePath());
    if (!file.open(QIODevice::ReadOnly)) {
        return;
    }
    const QByteArray data = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        return;
    }
    QStringDecoder decoder(QStringDecoder::Utf8);
    const QString originalText = decoder.decode(data);
    const QJsonDocument original = QJsonDocument::fromJson(data);
    if (decoder.hasError() || !original.isObject()) {
        return;
    }

    qsizetype longest = 0;
    qsizetype lineStart = 0;
    for (qsizetype i = 0; i <= originalText.size(); ++i) {
        if (i == originalText.size() || originalText.at(i) == QLatin1Char('\n')) {
            longest = qMax(longest, i - lineStart);
            lineStart = i + 1;
        }
    }
    int longestLoaded = 0;
    for (int line = 0; line < doc->lines(); ++line) {
        longestLoaded = qMax(longestLoaded, doc->lineLength(line));
    }
    if (longest <= longestLoaded) {
        return;
    }

    if (QMetaObject::invokeMethod(doc, "openWithLineLengthLimitOverride", Qt::DirectConnection)
        && !doc->openingError() && doc->isReadWrite()
        && QJsonDocument::fromJson(doc->text().toUtf8()) != original) {
        doc->setReadWrite(false);
    }
}

QJsonObject makeEmptyCellObject(const QString &cellType)
{
    QJsonObject cell{
        {QStringLiteral("id"), QUuid::createUuid().toString(QUuid::Id128).left(8)},
        {QStringLiteral("cell_type"), cellType},
        {QStringLiteral("metadata"), QJsonObject()},
        {QStringLiteral("source"), QJsonArray()},
    };
    if (cellType == QStringLiteral("code")) {
        cell.insert(QStringLiteral("execution_count"), QJsonValue::Null);
        cell.insert(QStringLiteral("outputs"), QJsonArray());
    }
    return cell;
}

bool isCellMagicCode(const QString &source)
{
    const QString trimmed = source.trimmed();
    return trimmed.startsWith(QStringLiteral("%%"));
}

} // namespace

// --- Undo/Redo commands for incremental notebook structure mutations ---

class AddCellCommand final : public QUndoCommand
{
public:
    AddCellCommand(NotebookWidget *nb, int pos, const QJsonObject &cellObj)
        : QUndoCommand(i18n("Add cell"))
        , m_nb(nb)
        , m_pos(pos)
        , m_cellObj(cellObj)
    {
    }

    void redo() override
    {
        m_nb->insertCellCardAt(m_pos, m_cellObj, true);
    }

    void undo() override
    {
        if (m_pos >= 0 && m_pos < m_nb->m_cellCards.size()) {
            m_cellObj = m_nb->m_cellCards.at(m_pos)->toJsonObject();
            m_nb->removeCellCardAt(m_pos);
        }
    }

private:
    NotebookWidget *m_nb;
    int m_pos;
    QJsonObject m_cellObj;
};

class DeleteCellCommand final : public QUndoCommand
{
public:
    DeleteCellCommand(NotebookWidget *nb, int pos, const QJsonObject &cellObj)
        : QUndoCommand(i18n("Delete cell"))
        , m_nb(nb)
        , m_pos(pos)
        , m_cellObj(cellObj)
    {
    }

    void redo() override
    {
        if (m_pos >= 0 && m_pos < m_nb->m_cellCards.size()) {
            m_cellObj = m_nb->m_cellCards.at(m_pos)->toJsonObject();
            m_nb->removeCellCardAt(m_pos);
        }
    }

    void undo() override
    {
        m_nb->insertCellCardAt(m_pos, m_cellObj, true);
    }

private:
    NotebookWidget *m_nb;
    int m_pos;
    QJsonObject m_cellObj;
};

class MoveCellCommand final : public QUndoCommand
{
public:
    MoveCellCommand(NotebookWidget *nb, int from, int to)
        : QUndoCommand(i18n("Move cell"))
        , m_nb(nb)
        , m_from(from)
        , m_to(to)
    {
    }

    void redo() override
    {
        m_nb->moveCellCardFromTo(m_from, m_to);
    }

    void undo() override
    {
        m_nb->moveCellCardFromTo(m_to, m_from);
    }

private:
    NotebookWidget *m_nb;
    int m_from;
    int m_to;
};

class ChangeCellTypeCommand final : public QUndoCommand
{
public:
    ChangeCellTypeCommand(NotebookWidget *nb, int index, const QJsonObject &beforeObj, const QJsonObject &afterObj)
        : QUndoCommand(i18n("Change cell type"))
        , m_nb(nb)
        , m_index(index)
        , m_before(beforeObj)
        , m_after(afterObj)
    {
    }

    void redo() override
    {
        m_nb->replaceCellCardAt(m_index, m_after, true);
    }

    void undo() override
    {
        m_nb->replaceCellCardAt(m_index, m_before, true);
    }

private:
    NotebookWidget *m_nb;
    int m_index;
    QJsonObject m_before;
    QJsonObject m_after;
};

// --- NotebookWidget ---

NotebookWidget::NotebookWidget(KTextEditor::Document *doc,
                               KSyntaxHighlighting::Repository &repo,
                               QWidget *parent)
    : QWidget(parent)
    , m_doc(doc)
    , m_repo(repo)
    , m_mdRenderer(repo)
    , m_notebookRenderer(repo)
    , m_kernel(new NotebookKernel(this))
    , m_lsp(new NotebookLspClient(this))
{
    reloadWrappedNotebook(m_doc);
    m_monoFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    m_theme = m_repo.defaultTheme(KSyntaxHighlighting::Repository::DarkTheme);
    m_pal = MarkdownRenderer::buildPalette(m_theme, QApplication::palette());

    setFocusPolicy(Qt::StrongFocus);
    setWindowIcon(QIcon::fromTheme(QStringLiteral("application-x-ipynb+json"),
                                   QIcon::fromTheme(QStringLiteral("text-x-python"))));

    auto *mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    buildToolbar();
    mainLayout->addWidget(m_toolbar);

    buildFindBar();
    mainLayout->addWidget(m_findBar);

    m_errorBanner = new QLabel(this);
    m_errorBanner->setWordWrap(true);
    m_errorBanner->setContentsMargins(14, 8, 14, 8);
    m_errorBanner->hide();
    mainLayout->addWidget(m_errorBanner);

    m_splitter = new QSplitter(Qt::Horizontal, this);
    m_splitter->setHandleWidth(2);

    m_scrollArea = new QScrollArea(m_splitter);
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setFrameShape(QFrame::NoFrame);

    m_cellsHost = new QWidget(m_scrollArea);
    auto *hostLayout = new QVBoxLayout(m_cellsHost);
    hostLayout->setContentsMargins(20, 14, 24, 32);
    hostLayout->setSpacing(6);

    m_cellsLayout = new QVBoxLayout();
    m_cellsLayout->setContentsMargins(0, 0, 0, 0);
    m_cellsLayout->setSpacing(8);
    hostLayout->addLayout(m_cellsLayout);
    hostLayout->addStretch(1);

    m_scrollArea->setWidget(m_cellsHost);
    m_splitter->addWidget(m_scrollArea);

    buildVariablesPanel();
    m_splitter->addWidget(m_varsPanel);
    m_splitter->setStretchFactor(0, 1);
    m_splitter->setStretchFactor(1, 0);
    m_varsPanel->hide();

    mainLayout->addWidget(m_splitter, 1);

    m_docSyncTimer.setSingleShot(true);
    m_docSyncTimer.setInterval(500);
    connect(&m_docSyncTimer, &QTimer::timeout, this, &NotebookWidget::syncDocumentFromCells);

    m_lspSyncTimer.setSingleShot(true);
    m_lspSyncTimer.setInterval(250);
    connect(&m_lspSyncTimer, &QTimer::timeout, this, &NotebookWidget::syncLspDocument);

    m_deleteKeyTimer.setSingleShot(true);
    m_deleteKeyTimer.setInterval(500);
    connect(&m_deleteKeyTimer, &QTimer::timeout, this, [this]() { m_pendingDeleteKey = false; });

    qApp->installEventFilter(this);

    connect(m_kernel, &NotebookKernel::kernelStateChanged, this, &NotebookWidget::onKernelStateChanged);
    connect(m_kernel, &NotebookKernel::cellStartedById, this, &NotebookWidget::onCellStartedById);
    connect(m_kernel, &NotebookKernel::cellOutputUpdatedById, this, &NotebookWidget::onCellOutputUpdatedById);
    connect(m_kernel, &NotebookKernel::cellFinishedById, this, &NotebookWidget::onCellFinishedById);
    // Compatibility path for direct index-based cellFinished emissions (e.g. unit tests)
    connect(m_kernel, &NotebookKernel::cellFinished, this, &NotebookWidget::onCellFinishedByIndex);
    connect(m_kernel, &NotebookKernel::inputRequested, this, &NotebookWidget::onInputRequested);
    connect(m_kernel, &NotebookKernel::variablesReady, this, &NotebookWidget::onVariablesReady);
    connect(m_kernel, &NotebookKernel::formatReadyById, this, [this](const QString &cellId, const QString &formatted) {
        const int idx = findCellIndexById(cellId);
        if (canModifyNotebook() && idx >= 0 && idx < m_cellCards.size()) {
            m_cellCards.at(idx)->applyFormattedSource(formatted);
        }
    });
    connect(m_kernel, &NotebookKernel::completionsReadyById, this, [this](const QString &cellId, const QString &expr, const QStringList &items) {
        const int idx = findCellIndexById(cellId);
        if (idx < 0 || idx >= m_cellCards.size()) {
            return;
        }
        auto pending = m_pendingCompMerge.value(cellId);
        QList<LspCompletionItem> merged = (pending.first == expr) ? pending.second : QList<LspCompletionItem>();
        QSet<QString> seen;
        for (const auto &existing : merged) {
            seen.insert(existing.insertText);
        }
        for (const QString &it : items) {
            if (!seen.contains(it)) {
                seen.insert(it);
                merged.append({it, it, QString(), QString(), 0});
            }
        }
        m_pendingCompMerge[cellId] = {expr, merged};
        m_cellCards.at(idx)->showRichCompletions(expr, merged);
    });
    connect(m_kernel, &NotebookKernel::kernelError, this, [this](const QString &err) {
        m_kernelInfo = err;
        updateStatusLabel();
    });

    connect(m_lsp, &NotebookLspClient::serverStateChanged, this, [this](bool running, const QString &name) {
        m_lspName = running ? name : QString();
        updateStatusLabel();
        if (running) {
            m_lastLspVirtualText.clear();
            syncLspDocument();
        }
    });
    connect(m_lsp, &NotebookLspClient::diagnosticsReceived, this, &NotebookWidget::onLspDiagnostics);
    connect(m_lsp, &NotebookLspClient::richCompletionReceivedById, this, [this](const QString &cellId, const QString &expr, const QList<LspCompletionItem> &items) {
        const int idx = findCellIndexById(cellId);
        if (idx < 0 || idx >= m_cellCards.size()) {
            return;
        }
        auto pending = m_pendingCompMerge.value(cellId);
        QList<LspCompletionItem> merged = items;
        QSet<QString> seen;
        for (const auto &it : merged) {
            seen.insert(it.insertText);
        }
        if (pending.first == expr) {
            for (const auto &it : pending.second) {
                if (!seen.contains(it.insertText)) {
                    seen.insert(it.insertText);
                    merged.append(it);
                }
            }
        }
        m_pendingCompMerge[cellId] = {expr, merged};
        m_cellCards.at(idx)->showRichCompletions(expr, merged);
    });
    connect(m_lsp, &NotebookLspClient::hoverReceivedById, this, [this](const QString &cellId, const QPoint &globalPos, const QString &text) {
        const int idx = findCellIndexById(cellId);
        if (idx >= 0 && idx < m_cellCards.size()) {
            m_cellCards.at(idx)->showHoverTooltip(globalPos, text);
        }
    });
    connect(m_lsp, &NotebookLspClient::signatureHelpReceivedById, this, [this](const QString &cellId, const QPoint &globalPos, const QString &text) {
        const int idx = findCellIndexById(cellId);
        if (idx >= 0 && idx < m_cellCards.size()) {
            m_cellCards.at(idx)->showSignatureTooltip(globalPos, text);
        }
    });

    if (m_doc) {
        QString workDir;
        QString docUri;
        QString pyExe = m_kernel->pythonExecutable();
        if (m_doc->url().isLocalFile()) {
            const QFileInfo fi(m_doc->url().toLocalFile());
            workDir = fi.absolutePath();
            pyExe = NotebookKernel::detectPython(workDir);
            m_kernel->setWorkingDirectory(workDir);
            m_kernel->setPythonExecutable(pyExe);
            docUri = QUrl::fromLocalFile(workDir + QStringLiteral("/._kate_") + fi.completeBaseName() + QStringLiteral(".py")).toString();
        } else {
            workDir = QDir::tempPath();
            docUri = QUrl::fromLocalFile(workDir + QStringLiteral("/._kate_notebook_%1.py").arg(reinterpret_cast<quintptr>(this))).toString();
        }
        m_lsp->configure(workDir, docUri, pyExe);
        connect(m_doc, &KTextEditor::Document::textChanged, this, [this]() {
            if (!m_updatingDoc) {
                reloadFromDocument(false);
            }
        });
        connect(m_doc, &KTextEditor::Document::aboutToSave, this, [this]() {
            syncDocumentFromCells();
        });
        connect(m_doc, &KTextEditor::Document::documentNameChanged, this, &NotebookWidget::updateStatusLabel);
        connect(m_doc, &KTextEditor::Document::modifiedChanged, this, &NotebookWidget::updateStatusLabel);
        connect(m_doc, &KTextEditor::Document::readWriteChanged, this, [this]() {
            for (CellCardWidget *card : m_cellCards) {
                card->setReadOnly(!m_doc->isReadWrite());
            }
            if (!m_doc->isReadWrite() && m_validJson) {
                m_errorBanner->setText(i18n("This notebook is read-only. Switch to { } JSON to see Kate's warning, or check the file permissions."));
                m_errorBanner->show();
            }
        });
    }

    updateThemeStyles();
    reloadFromDocument(true);
    m_kernel->warmUp();
}

NotebookWidget::~NotebookWidget()
{
    if (qApp) {
        qApp->removeEventFilter(this);
    }
    syncDocumentFromCells();
    if (m_lsp) {
        m_lsp->shutdown();
    }
    if (m_kernel) {
        m_kernel->shutdown();
    }
}

void NotebookWidget::buildToolbar()
{
    m_toolbar = new QWidget(this);
    m_toolbar->setFixedHeight(38);
    auto *tb = new QHBoxLayout(m_toolbar);
    tb->setContentsMargins(12, 4, 12, 4);
    tb->setSpacing(6);

    auto makeBtn = [this](const QString &iconName, const QString &text, const QString &tip) {
        auto *b = new QPushButton(QIcon::fromTheme(iconName), text, m_toolbar);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        b->setToolTip(tip);
        return b;
    };

    auto *addCodeBtn = makeBtn(QStringLiteral("list-add"), i18n("+ Code"), i18n("Add Python code cell"));
    auto *addMdBtn = makeBtn(QStringLiteral("list-add"), i18n("+ Markdown"), i18n("Add Markdown cell"));
    m_runAllBtn = makeBtn(QStringLiteral("media-playback-start"), i18n("Run All"), i18n("Run all code cells"));

    auto *runMenuBtn = new QToolButton(m_toolbar);
    runMenuBtn->setText(QStringLiteral("▾"));
    runMenuBtn->setCursor(Qt::PointingHandCursor);
    runMenuBtn->setFocusPolicy(Qt::NoFocus);
    runMenuBtn->setToolTip(i18n("More run actions"));
    runMenuBtn->setPopupMode(QToolButton::InstantPopup);
    auto *runMenu = new QMenu(runMenuBtn);
    connect(runMenu->addAction(i18n("Run All Cells")), &QAction::triggered, this, &NotebookWidget::onRunAll);
    connect(runMenu->addAction(i18n("Run All Above Active")), &QAction::triggered, this, [this]() {
        onRunAbove(m_activeCellIndex);
    });
    connect(runMenu->addAction(i18n("Run Active and Below")), &QAction::triggered, this, [this]() {
        onRunBelow(m_activeCellIndex);
    });
    runMenu->addSeparator();
    connect(runMenu->addAction(i18n("Restart Kernel && Run All")), &QAction::triggered, this, &NotebookWidget::onRestartAndRunAll);
    runMenuBtn->setMenu(runMenu);

    m_interruptBtn = makeBtn(QStringLiteral("media-playback-stop"), i18n("Stop"), i18n("Interrupt running execution"));
    m_interruptBtn->setEnabled(false);
    auto *restartBtn = makeBtn(QStringLiteral("system-reboot"), i18n("Restart"), i18n("Restart kernel"));
    auto *formatAllBtn = makeBtn(QStringLiteral("format-text-code"), i18n("Format"), i18n("Format all Python code cells (Ctrl+Shift+F in cell)"));
    auto *clearBtn = makeBtn(QStringLiteral("edit-clear"), i18n("Clear Outputs"), i18n("Clear all cell outputs"));
    m_lineNumBtn = makeBtn(QStringLiteral("format-list-ordered"), i18n("Lines"), i18n("Toggle line numbers in code cells"));
    m_lineNumBtn->setCheckable(true);
    m_varsBtn = makeBtn(QStringLiteral("view-list-details"), i18n("Vars"), i18n("Toggle variable explorer"));
    m_varsBtn->setCheckable(true);
    auto *findBtn = makeBtn(QStringLiteral("edit-find"), QString(), i18n("Find in notebook (Ctrl+F)"));
    m_pythonBtn = makeBtn(QStringLiteral("applications-development"), i18n("Python"), i18n("Select Python environment / kernel"));

    auto *zoomOutBtn = makeBtn(QStringLiteral("zoom-out"), QString(), i18n("Zoom out"));
    auto *zoomInBtn = makeBtn(QStringLiteral("zoom-in"), QString(), i18n("Zoom in"));
    auto *exportBtn = makeBtn(QStringLiteral("document-export"), i18n("HTML"), i18n("Export Notebook to HTML"));
    auto *jsonBtn = makeBtn(QStringLiteral("code-context"), i18n("{ } JSON"), i18n("View raw .ipynb JSON in Kate"));

    m_statusLabel = new QLabel(m_toolbar);

    connect(addCodeBtn, &QPushButton::clicked, this, [this]() { onAddCell(m_activeCellIndex, QStringLiteral("code")); });
    connect(addMdBtn, &QPushButton::clicked, this, [this]() { onAddCell(m_activeCellIndex, QStringLiteral("markdown")); });
    connect(m_runAllBtn, &QPushButton::clicked, this, &NotebookWidget::onRunAll);
    connect(m_interruptBtn, &QPushButton::clicked, this, [this]() {
        m_kernel->interrupt();
        for (auto *c : m_cellCards) {
            c->setQueued(false);
        }
    });
    connect(restartBtn, &QPushButton::clicked, this, [this]() {
        m_kernel->restart();
        for (auto *c : m_cellCards) {
            c->setQueued(false);
            c->setRunning(false);
        }
        if (m_varsTree) {
            m_varsTree->clear();
        }
    });
    connect(formatAllBtn, &QPushButton::clicked, this, &NotebookWidget::onFormatAll);
    connect(clearBtn, &QPushButton::clicked, this, &NotebookWidget::onClearOutputs);
    connect(m_lineNumBtn, &QPushButton::toggled, this, &NotebookWidget::setLineNumbersVisible);
    connect(m_varsBtn, &QPushButton::clicked, this, &NotebookWidget::toggleVariablesPanel);
    connect(findBtn, &QPushButton::clicked, this, &NotebookWidget::openFindBar);
    connect(m_pythonBtn, &QPushButton::clicked, this, &NotebookWidget::onSelectPython);
    connect(zoomOutBtn, &QPushButton::clicked, this, [this]() {
        m_zoomOffset = qMax(-5, m_zoomOffset - 1);
        updateThemeStyles();
    });
    connect(zoomInBtn, &QPushButton::clicked, this, [this]() {
        m_zoomOffset = qMin(10, m_zoomOffset + 1);
        updateThemeStyles();
    });
    connect(exportBtn, &QPushButton::clicked, this, &NotebookWidget::onExportHtml);
    connect(jsonBtn, &QPushButton::clicked, this, [this]() {
        bool unchangedReadOnly = false;
        if (m_doc && !m_doc->isReadWrite() && !m_doc->isModified()) {
            const QJsonArray cells = m_rootObj.value(QStringLiteral("cells")).toArray();
            unchangedReadOnly = cells.size() == m_cellCards.size()
                && QJsonDocument::fromJson(m_doc->text().toUtf8()).object() == m_rootObj;
            for (int i = 0; unchangedReadOnly && i < cells.size(); ++i) {
                unchangedReadOnly = joinJsonText(cells.at(i).toObject().value(QStringLiteral("source"))) == m_cellCards.at(i)->source();
            }
        }
        if (!m_validJson || unchangedReadOnly || syncDocumentFromCells()) {
            Q_EMIT viewJsonRequested();
        }
    });

    tb->addWidget(addCodeBtn);
    tb->addWidget(addMdBtn);
    tb->addWidget(m_runAllBtn);
    tb->addWidget(runMenuBtn);
    tb->addWidget(m_interruptBtn);
    tb->addWidget(restartBtn);
    tb->addWidget(formatAllBtn);
    tb->addWidget(clearBtn);
    tb->addWidget(m_lineNumBtn);
    tb->addWidget(m_varsBtn);
    tb->addWidget(findBtn);
    tb->addWidget(m_pythonBtn);
    tb->addStretch(1);
    tb->addWidget(m_statusLabel);
    tb->addWidget(zoomOutBtn);
    tb->addWidget(zoomInBtn);
    tb->addWidget(exportBtn);
    tb->addWidget(jsonBtn);
}

void NotebookWidget::buildFindBar()
{
    m_findBar = new QWidget(this);
    m_findBar->setFixedHeight(34);
    auto *fl = new QHBoxLayout(m_findBar);
    fl->setContentsMargins(14, 3, 14, 3);
    fl->setSpacing(6);

    m_findInput = new QLineEdit(m_findBar);
    m_findInput->setPlaceholderText(i18n("Find in notebook..."));
    m_findInput->setMaximumWidth(320);

    m_findCountLabel = new QLabel(m_findBar);
    m_findCaseBox = new QCheckBox(i18n("Match case"), m_findBar);

    auto *prevBtn = new QToolButton(m_findBar);
    prevBtn->setText(QStringLiteral("↑"));
    prevBtn->setToolTip(i18n("Previous match (Shift+Enter)"));
    prevBtn->setAutoRaise(true);

    auto *nextBtn = new QToolButton(m_findBar);
    nextBtn->setText(QStringLiteral("↓"));
    nextBtn->setToolTip(i18n("Next match (Enter)"));
    nextBtn->setAutoRaise(true);

    auto *closeBtn = new QToolButton(m_findBar);
    closeBtn->setText(QStringLiteral("×"));
    closeBtn->setToolTip(i18n("Close find bar (Esc)"));
    closeBtn->setAutoRaise(true);

    connect(m_findInput, &QLineEdit::textChanged, this, [this]() { updateSearchMatches(true); });
    connect(m_findInput, &QLineEdit::returnPressed, this, [this]() {
        const bool shift = (QApplication::keyboardModifiers() & Qt::ShiftModifier);
        jumpToSearchMatch(shift ? -1 : 1);
    });
    connect(m_findCaseBox, &QCheckBox::toggled, this, [this]() { updateSearchMatches(true); });
    connect(prevBtn, &QToolButton::clicked, this, [this]() { jumpToSearchMatch(-1); });
    connect(nextBtn, &QToolButton::clicked, this, [this]() { jumpToSearchMatch(1); });
    connect(closeBtn, &QToolButton::clicked, this, &NotebookWidget::closeFindBar);

    fl->addWidget(new QLabel(i18n("Find:"), m_findBar));
    fl->addWidget(m_findInput);
    fl->addWidget(prevBtn);
    fl->addWidget(nextBtn);
    fl->addWidget(m_findCaseBox);
    fl->addWidget(m_findCountLabel);
    fl->addStretch(1);
    fl->addWidget(closeBtn);

    m_findBar->hide();
}

void NotebookWidget::buildVariablesPanel()
{
    m_varsPanel = new QWidget(m_splitter);
    m_varsPanel->setMinimumWidth(260);
    m_varsPanel->setMaximumWidth(460);
    auto *vl = new QVBoxLayout(m_varsPanel);
    vl->setContentsMargins(6, 6, 6, 6);
    vl->setSpacing(4);

    auto *hdr = new QHBoxLayout();
    auto *title = new QLabel(i18n("Variables"), m_varsPanel);
    title->setStyleSheet(QStringLiteral("font-weight: bold; font-size: 12px;"));
    auto *refreshBtn = new QToolButton(m_varsPanel);
    refreshBtn->setIcon(QIcon::fromTheme(QStringLiteral("view-refresh")));
    refreshBtn->setToolTip(i18n("Refresh variables"));
    refreshBtn->setAutoRaise(true);
    connect(refreshBtn, &QToolButton::clicked, m_kernel, &NotebookKernel::requestVariables);
    auto *closeBtn = new QToolButton(m_varsPanel);
    closeBtn->setText(QStringLiteral("×"));
    closeBtn->setToolTip(i18n("Hide variable explorer"));
    closeBtn->setAutoRaise(true);
    connect(closeBtn, &QToolButton::clicked, this, &NotebookWidget::toggleVariablesPanel);

    hdr->addWidget(title);
    hdr->addStretch(1);
    hdr->addWidget(refreshBtn);
    hdr->addWidget(closeBtn);
    vl->addLayout(hdr);

    m_varsTree = new QTreeWidget(m_varsPanel);
    m_varsTree->setColumnCount(4);
    m_varsTree->setHeaderLabels({i18n("Name"), i18n("Type"), i18n("Size"), i18n("Value")});
    m_varsTree->setRootIsDecorated(false);
    m_varsTree->setAlternatingRowColors(false);
    m_varsTree->header()->setStretchLastSection(true);
    m_varsTree->header()->resizeSection(0, 80);
    m_varsTree->header()->resizeSection(1, 65);
    m_varsTree->header()->resizeSection(2, 65);
    vl->addWidget(m_varsTree, 1);
}

void NotebookWidget::setLineNumbersVisible(bool visible)
{
    m_showLineNumbers = visible;
    if (m_lineNumBtn && m_lineNumBtn->isChecked() != visible) {
        m_lineNumBtn->setChecked(visible);
    }
    for (CellCardWidget *card : m_cellCards) {
        card->setLineNumbersVisible(visible);
    }
}

void NotebookWidget::openFindBar()
{
    if (!m_findBar || !m_findInput) {
        return;
    }
    m_findBar->show();
    m_findInput->setFocus();
    m_findInput->selectAll();
    updateSearchMatches(false);
}

void NotebookWidget::closeFindBar()
{
    if (!m_findBar) {
        return;
    }
    m_findBar->hide();
    clearSearchHighlights();
    if (m_activeCellIndex >= 0 && m_activeCellIndex < m_cellCards.size()) {
        m_cellCards.at(m_activeCellIndex)->focusEditor();
    }
}

void NotebookWidget::toggleVariablesPanel()
{
    if (!m_varsPanel) {
        return;
    }
    const bool showNow = !m_varsPanel->isVisible();
    m_varsPanel->setVisible(showNow);
    if (m_varsBtn && m_varsBtn->isChecked() != showNow) {
        m_varsBtn->setChecked(showNow);
    }
    if (showNow) {
        m_kernel->requestVariables();
    }
}

void NotebookWidget::applyAppearance(const KSyntaxHighlighting::Theme &theme, const QFont &monoFont)
{
    m_theme = theme.isValid() ? theme : m_repo.defaultTheme(KSyntaxHighlighting::Repository::DarkTheme);
    if (!monoFont.family().isEmpty()) {
        m_monoFont = monoFont;
    }
    m_pal = MarkdownRenderer::buildPalette(m_theme, QApplication::palette());
    updateThemeStyles();
}

void NotebookWidget::updateThemeStyles()
{
    const QColor barBg = m_pal.isDark ? m_pal.background.darker(118) : m_pal.tableHeaderBackground;
    m_toolbar->setStyleSheet(
        QStringLiteral(
            "QWidget { background-color: %1; color: %2; border-bottom: 1px solid %3; }"
            "QPushButton, QToolButton { background-color: transparent; border: 1px solid transparent; border-radius: 5px; padding: 3px 7px; font-size: 11px; color: %2; }"
            "QToolButton::menu-indicator { image: none; }"
            "QPushButton:hover, QToolButton:hover { background-color: %4; border-color: %3; }"
            "QPushButton:checked { background-color: %4; border-color: %6; }"
            "QLabel { border: none; color: %5; font-size: 11px; }")
            .arg(barBg.name(QColor::HexRgb),
                 m_pal.foreground.name(QColor::HexRgb),
                 m_pal.borderColor.name(QColor::HexRgb),
                 m_pal.codeBackground.name(QColor::HexRgb),
                 m_pal.quoteText.name(QColor::HexRgb),
                 m_pal.promptInColor.name(QColor::HexRgb)));

    for (QMenu *m : m_toolbar->findChildren<QMenu *>()) {
        m->setStyleSheet(styledMenuSheet(m_pal));
    }

    if (m_findBar) {
        m_findBar->setStyleSheet(
            QStringLiteral(
                "QWidget { background-color: %1; color: %2; border-bottom: 1px solid %3; }"
                "QLineEdit { background-color: %4; color: %2; border: 1px solid %3; border-radius: 4px; padding: 2px 6px; }"
                "QToolButton { color: %2; border-radius: 4px; padding: 2px 6px; }"
                "QToolButton:hover { background-color: %4; }"
                "QLabel, QCheckBox { border: none; color: %5; font-size: 11px; }")
                .arg(barBg.name(QColor::HexRgb),
                     m_pal.foreground.name(QColor::HexRgb),
                     m_pal.borderColor.name(QColor::HexRgb),
                     m_pal.codeBackground.name(QColor::HexRgb),
                     m_pal.quoteText.name(QColor::HexRgb)));
    }

    if (m_varsPanel && m_varsTree) {
        m_varsPanel->setStyleSheet(
            QStringLiteral(
                "QWidget { background-color: %1; color: %2; }"
                "QTreeWidget { background-color: %3; color: %2; border: 1px solid %4; border-radius: 4px; font-size: 11px; }"
                "QHeaderView::section { background-color: %1; color: %5; border: none; border-bottom: 1px solid %4; padding: 3px 6px; font-size: 11px; }")
                .arg(barBg.name(QColor::HexRgb),
                     m_pal.foreground.name(QColor::HexRgb),
                     m_pal.background.name(QColor::HexRgb),
                     m_pal.borderColor.name(QColor::HexRgb),
                     m_pal.quoteText.name(QColor::HexRgb))
            + slimScrollbarSheet(m_pal));
    }

    QPalette p = palette();
    p.setColor(QPalette::Window, m_pal.background);
    p.setColor(QPalette::Base, m_pal.background);
    p.setColor(QPalette::Text, m_pal.foreground);
    setPalette(p);
    setAutoFillBackground(true);

    m_scrollArea->setStyleSheet(
        QStringLiteral("QScrollArea { background-color: %1; border: none; }").arg(m_pal.background.name(QColor::HexRgb))
        + slimScrollbarSheet(m_pal));
    m_cellsHost->setObjectName(QStringLiteral("CellsHost"));
    m_cellsHost->setStyleSheet(QStringLiteral("QWidget#CellsHost { background-color: %1; }").arg(m_pal.background.name(QColor::HexRgb)));

    if (m_errorBanner) {
        m_errorBanner->setStyleSheet(
            QStringLiteral("background-color: %1; color: %2; font-weight: bold;")
                .arg(m_pal.errorBackground.name(QColor::HexRgb), m_pal.errorForeground.name(QColor::HexRgb)));
    }

    for (CellCardWidget *card : m_cellCards) {
        card->applyTheme(m_pal, m_theme, QApplication::font(), m_monoFont, m_zoomOffset);
    }
    updateStatusLabel();
}

void NotebookWidget::updateStatusLabel()
{
    if (!m_doc) {
        return;
    }
    const QString docName = m_doc->documentName().isEmpty() ? QStringLiteral("Notebook.ipynb") : m_doc->documentName();
    setWindowTitle(m_doc->isModified() ? QString(docName + QStringLiteral(" *")) : docName);
    if (m_pythonBtn) {
        const QString pyName = QFileInfo(m_kernel->pythonExecutable()).fileName();
        m_pythonBtn->setText(pyName.isEmpty() ? QStringLiteral("Python") : pyName);
        m_pythonBtn->setToolTip(m_kernel->pythonExecutable());
    }

    if (m_statusLabel) {
        QString txt = QStringLiteral("%1 cells · %2").arg(m_cellCards.size()).arg(m_kernelInfo);
        if (!m_lspName.isEmpty()) {
            txt.append(QStringLiteral(" · LSP: %1").arg(m_lspName));
        }
        if (m_commandMode) {
            txt.append(QStringLiteral(" · CMD"));
        }
        m_statusLabel->setText(txt);
    }
}

void NotebookWidget::reloadFromDocument(bool force)
{
    if (!m_doc) {
        return;
    }
    const QString text = m_doc->text();
    if (!force && text == m_lastSyncedText) {
        return;
    }
    m_lastSyncedText = text;

    if (text.trimmed().isEmpty()) {
        m_validJson = true;
        if (!m_doc->isReadWrite()) {
            m_errorBanner->setText(i18n("This notebook is read-only. Switch to { } JSON to see Kate's warning, or check the file permissions."));
            m_errorBanner->show();
        } else {
            m_errorBanner->hide();
        }
        m_rootObj = QJsonObject{
            {QStringLiteral("nbformat"), 4},
            {QStringLiteral("nbformat_minor"), 5},
            {QStringLiteral("metadata"), QJsonObject{
                {QStringLiteral("kernelspec"), QJsonObject{
                    {QStringLiteral("display_name"), QStringLiteral("Python 3")},
                    {QStringLiteral("language"), QStringLiteral("python")},
                    {QStringLiteral("name"), QStringLiteral("python3")},
                }},
            }},
            {QStringLiteral("cells"), QJsonArray{makeEmptyCellObject(QStringLiteral("code"))}},
        };
        m_notebookLang = QStringLiteral("python");
        m_undoStack.clear();
        rebuildCells();
        syncDocumentFromCells();
        return;
    }

    QJsonParseError err;
    const QJsonDocument jdoc = QJsonDocument::fromJson(text.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !jdoc.isObject()) {
        m_validJson = false;
        m_parseError = err.errorString();
        m_errorBanner->setText(
            i18n("Invalid .ipynb JSON (offset %1): %2 — switch to { } JSON to fix or keep editing.",
                 err.offset, err.errorString()));
        m_errorBanner->show();
        return;
    }

    m_validJson = true;
    m_errorBanner->hide();
    m_rootObj = jdoc.object();
    const QJsonObject meta = m_rootObj.value(QStringLiteral("metadata")).toObject();
    m_notebookLang = meta.value(QStringLiteral("kernelspec")).toObject().value(QStringLiteral("language")).toString();
    if (m_notebookLang.isEmpty()) {
        m_notebookLang = meta.value(QStringLiteral("language_info")).toObject().value(QStringLiteral("name")).toString();
    }
    if (m_notebookLang.isEmpty()) {
        m_notebookLang = QStringLiteral("python");
    }

    m_undoStack.clear();
    rebuildCells();
}

CellCardWidget *NotebookWidget::createCellCard(int index, const QJsonObject &cellObj)
{
    auto *card = new CellCardWidget(
        index,
        cellObj,
        m_notebookLang,
        m_repo,
        m_mdRenderer,
        m_pal,
        m_theme,
        QApplication::font(),
        m_monoFont,
        m_zoomOffset,
        m_cellsHost);

    card->setReadOnly(m_doc && !m_doc->isReadWrite());
    card->setLineNumbersVisible(m_showLineNumbers);

    connect(card, &CellCardWidget::activated, this, [this](int idx) {
        m_commandMode = false;
        setActiveCell(idx);
        updateStatusLabel();
    });
    connect(card, &CellCardWidget::escapePressed, this, [this](int idx) {
        setActiveCell(idx);
        m_commandMode = true;
        setFocus();
        updateStatusLabel();
    });
    connect(card, &CellCardWidget::sourceEdited, this, [this](int, const QString &) {
        if (m_doc && m_doc->isReadWrite()) {
            m_doc->setModified(true);
        }
        m_docSyncTimer.start();
        m_lspSyncTimer.start();
        if (m_findBar && m_findBar->isVisible()) {
            updateSearchMatches(false);
        }
    });
    connect(card, &CellCardWidget::runRequested, this, &NotebookWidget::onRunCell);
    connect(card, &CellCardWidget::runAboveRequested, this, &NotebookWidget::onRunAbove);
    connect(card, &CellCardWidget::runBelowRequested, this, &NotebookWidget::onRunBelow);
    connect(card, &CellCardWidget::clearOutputRequested, this, &NotebookWidget::onClearCellOutput);
    connect(card, &CellCardWidget::changeTypeRequested, this, &NotebookWidget::onChangeCellType);
    connect(card, &CellCardWidget::moveRequested, this, &NotebookWidget::onMoveCell);
    connect(card, &CellCardWidget::deleteRequested, this, &NotebookWidget::onDeleteCell);
    connect(card, &CellCardWidget::addBelowRequested, this, &NotebookWidget::onAddCell);
    connect(card, &CellCardWidget::completionRequested, this, [this](int idx, const QString &expr, int line, int col) {
        if (idx < 0 || idx >= m_cellCards.size()) {
            return;
        }
        const QString cellId = m_cellCards.at(idx)->cellId();
        m_pendingCompMerge.remove(cellId);
        if (m_lsp && m_lsp->isReady()) {
            syncLspDocument();
            if (m_cellVirtualStartLines.contains(idx)) {
                m_lsp->requestCompletionById(m_cellVirtualStartLines.value(idx) + line, col, cellId, expr);
            }
        }
        QString allCode;
        for (const CellCardWidget *c : m_cellCards) {
            if (c->cellType() == QStringLiteral("code")) {
                allCode.append(c->source());
                allCode.append(QLatin1Char('\n'));
            }
        }
        m_kernel->requestCompletionsById(cellId, expr, allCode);
    });
    connect(card, &CellCardWidget::hoverRequested, this, [this](int idx, int line, int col, const QPoint &globalPos) {
        if (idx < 0 || idx >= m_cellCards.size()) {
            return;
        }
        if (m_lsp && m_lsp->isReady()) {
            syncLspDocument();
            if (m_cellVirtualStartLines.contains(idx)) {
                m_lsp->requestHoverById(m_cellVirtualStartLines.value(idx) + line, col, m_cellCards.at(idx)->cellId(), globalPos);
            }
        }
    });
    connect(card, &CellCardWidget::signatureHelpRequested, this, [this](int idx, int line, int col, const QPoint &globalPos) {
        if (idx < 0 || idx >= m_cellCards.size()) {
            return;
        }
        if (m_lsp && m_lsp->isReady()) {
            syncLspDocument();
            if (m_cellVirtualStartLines.contains(idx)) {
                m_lsp->requestSignatureHelpById(m_cellVirtualStartLines.value(idx) + line, col, m_cellCards.at(idx)->cellId(), globalPos);
            }
        }
    });
    connect(card, &CellCardWidget::formatRequested, this, &NotebookWidget::onFormatCell);

    return card;
}

void NotebookWidget::rebuildCells()
{
    for (CellCardWidget *c : m_cellCards) {
        m_cellsLayout->removeWidget(c);
        c->hide();
        c->setParent(nullptr);
        c->deleteLater();
    }
    m_cellCards.clear();

    QJsonArray cells = m_rootObj.value(QStringLiteral("cells")).toArray();
    if (cells.isEmpty() && m_rootObj.contains(QStringLiteral("worksheets"))) {
        const QJsonArray ws = m_rootObj.value(QStringLiteral("worksheets")).toArray();
        if (!ws.isEmpty()) {
            cells = ws.first().toObject().value(QStringLiteral("cells")).toArray();
        }
    }

    for (int i = 0; i < cells.size(); ++i) {
        CellCardWidget *card = createCellCard(i, cells.at(i).toObject());
        m_cellsLayout->addWidget(card);
        m_cellCards.append(card);
    }

    if (!m_cellCards.isEmpty()) {
        m_activeCellIndex = qBound(0, m_activeCellIndex, m_cellCards.size() - 1);
        m_cellCards.at(m_activeCellIndex)->setActive(true);
    }
    m_lastLspVirtualText.clear();
    syncLspDocument();
    updateStatusLabel();
}

void NotebookWidget::reindexCells()
{
    for (int i = 0; i < m_cellCards.size(); ++i) {
        m_cellCards.at(i)->setIndex(i);
    }
}

int NotebookWidget::findCellIndexById(const QString &cellId) const
{
    if (cellId.isEmpty()) {
        return -1;
    }
    for (int i = 0; i < m_cellCards.size(); ++i) {
        if (m_cellCards.at(i)->cellId() == cellId) {
            return i;
        }
    }
    return -1;
}

void NotebookWidget::scrollToCell(int index)
{
    if (!m_scrollArea || index < 0 || index >= m_cellCards.size()) {
        return;
    }
    m_scrollArea->ensureWidgetVisible(m_cellCards.at(index), 20, 40);
}

void NotebookWidget::insertCellCardAt(int pos, const QJsonObject &cellObj, bool focusNewCell)
{
    const int insertPos = qBound(0, pos, static_cast<int>(m_cellCards.size()));
    QJsonArray cells = m_rootObj.value(QStringLiteral("cells")).toArray();
    cells.insert(insertPos, cellObj);
    const QJsonObject previousRoot = m_rootObj;
    m_rootObj.insert(QStringLiteral("cells"), cells);
    if (!writeDocumentFromRoot()) {
        m_rootObj = previousRoot;
        return;
    }

    CellCardWidget *card = createCellCard(insertPos, cellObj);
    m_cellsLayout->insertWidget(insertPos, card);
    m_cellCards.insert(insertPos, card);
    reindexCells();
    setActiveCell(insertPos);
    scrollToCell(insertPos);
    if (focusNewCell) {
        m_commandMode = false;
        card->focusEditor();
    }
    syncLspDocument();
    updateStatusLabel();
}

void NotebookWidget::removeCellCardAt(int index)
{
    if (index < 0 || index >= m_cellCards.size()) {
        return;
    }
    QJsonArray cells = m_rootObj.value(QStringLiteral("cells")).toArray();
    if (index < cells.size()) {
        cells.removeAt(index);
    }
    const QJsonObject previousRoot = m_rootObj;
    m_rootObj.insert(QStringLiteral("cells"), cells);
    if (!writeDocumentFromRoot()) {
        m_rootObj = previousRoot;
        return;
    }

    CellCardWidget *card = m_cellCards.takeAt(index);
    m_cellsLayout->removeWidget(card);
    card->hide();
    card->setParent(nullptr);
    card->deleteLater();
    reindexCells();
    if (!m_cellCards.isEmpty()) {
        setActiveCell(qBound(0, index > 0 ? index - 1 : 0, static_cast<int>(m_cellCards.size()) - 1));
    } else {
        m_activeCellIndex = 0;
    }
    syncLspDocument();
    updateStatusLabel();
}

void NotebookWidget::moveCellCardFromTo(int from, int to)
{
    if (from < 0 || from >= m_cellCards.size() || to < 0 || to >= m_cellCards.size() || from == to) {
        return;
    }
    QJsonArray cells = m_rootObj.value(QStringLiteral("cells")).toArray();
    if (from < cells.size()) {
        const QJsonValue item = cells.at(from);
        cells.removeAt(from);
        cells.insert(to, item);
    }
    const QJsonObject previousRoot = m_rootObj;
    m_rootObj.insert(QStringLiteral("cells"), cells);
    if (!writeDocumentFromRoot()) {
        m_rootObj = previousRoot;
        return;
    }

    CellCardWidget *card = m_cellCards.takeAt(from);
    m_cellsLayout->removeWidget(card);
    m_cellsLayout->insertWidget(to, card);
    m_cellCards.insert(to, card);
    reindexCells();
    setActiveCell(to);
    scrollToCell(to);
    syncLspDocument();
    updateStatusLabel();
}

void NotebookWidget::replaceCellCardAt(int index, const QJsonObject &cellObj, bool focusCard)
{
    if (index < 0 || index >= m_cellCards.size()) {
        return;
    }
    QJsonArray cells = m_rootObj.value(QStringLiteral("cells")).toArray();
    if (index < cells.size()) {
        cells[index] = cellObj;
    }
    const QJsonObject previousRoot = m_rootObj;
    m_rootObj.insert(QStringLiteral("cells"), cells);
    if (!writeDocumentFromRoot()) {
        m_rootObj = previousRoot;
        return;
    }

    CellCardWidget *oldCard = m_cellCards.at(index);
    m_cellsLayout->removeWidget(oldCard);
    oldCard->hide();
    oldCard->setParent(nullptr);
    oldCard->deleteLater();

    CellCardWidget *newCard = createCellCard(index, cellObj);
    m_cellsLayout->insertWidget(index, newCard);
    m_cellCards[index] = newCard;
    reindexCells();
    setActiveCell(index);
    if (focusCard) {
        newCard->focusEditor();
    }
    syncLspDocument();
    updateStatusLabel();
}

void NotebookWidget::syncLspDocument()
{
    if (!m_lsp || !m_lsp->isAvailable()) {
        return;
    }
    m_cellVirtualStartLines.clear();
    QString virtualText;
    int currentLine = 0;

    for (int i = 0; i < m_cellCards.size(); ++i) {
        const CellCardWidget *c = m_cellCards.at(i);
        if (c->cellType() != QStringLiteral("code")) {
            continue;
        }
        const QString src = c->source();
        QStringList sanitizedLines = src.split(QLatin1Char('\n'));
        if (isCellMagicCode(src)) {
            // Comment out entire non-Python cell magic body (e.g. %%bash, %%html, %%sql)
            for (QString &ln : sanitizedLines) {
                ln = QStringLiteral("# ") + ln;
            }
        } else {
            // Comment out IPython line magics / shell escapes so LSP doesn't report syntax errors
            for (QString &ln : sanitizedLines) {
                const QString t = ln.trimmed();
                if (t.startsWith(QLatin1Char('%')) || t.startsWith(QLatin1Char('!'))) {
                    ln = QStringLiteral("# ") + ln;
                }
            }
        }
        m_cellVirtualStartLines.insert(i, currentLine);
        virtualText.append(sanitizedLines.join(QLatin1Char('\n')));
        virtualText.append(QStringLiteral("\n\n"));
        currentLine += sanitizedLines.size() + 1;
    }

    if (virtualText != m_lastLspVirtualText) {
        m_lastLspVirtualText = virtualText;
        m_lsp->updateDocument(virtualText);
    }
}

void NotebookWidget::onLspDiagnostics(const QList<LspDiagnostic> &diagnostics)
{
    QHash<int, QList<LspDiagnostic>> perCell;
    for (const LspDiagnostic &d : diagnostics) {
        for (auto it = m_cellVirtualStartLines.cbegin(); it != m_cellVirtualStartLines.cend(); ++it) {
            const int cellIdx = it.key();
            const int startLine = it.value();
            if (cellIdx < 0 || cellIdx >= m_cellCards.size()) {
                continue;
            }
            const int linesInCell = m_cellCards.at(cellIdx)->lineCount();
            if (d.line >= startLine && d.line < startLine + linesInCell) {
                LspDiagnostic local = d;
                local.line = d.line - startLine;
                perCell[cellIdx].append(local);
                break;
            }
        }
    }

    for (int i = 0; i < m_cellCards.size(); ++i) {
        if (m_cellCards.at(i)->cellType() == QStringLiteral("code")) {
            m_cellCards.at(i)->setDiagnostics(perCell.value(i));
        }
    }
}

bool NotebookWidget::canModifyNotebook()
{
    if (!m_doc || !m_validJson) {
        return false;
    }
    if (!m_doc->isReadWrite()) {
        m_errorBanner->setText(i18n("The notebook is read-only. Changes cannot be saved."));
        m_errorBanner->show();
        return false;
    }
    return true;
}

bool NotebookWidget::syncDocumentFromCells()
{
    m_docSyncTimer.stop();
    if (!m_doc || !m_validJson) {
        return false;
    }

    QJsonArray cells = m_rootObj.value(QStringLiteral("cells")).toArray();
    if (cells.size() != m_cellCards.size()) {
        m_errorBanner->setText(i18n("Cannot synchronize notebook cells. Changes have not been saved."));
        m_errorBanner->show();
        return false;
    }
    for (int i = 0; i < m_cellCards.size(); ++i) {
        QJsonObject c = cells.at(i).toObject();
        c.insert(QStringLiteral("source"), splitToJsonLines(m_cellCards.at(i)->source()));
        cells[i] = c;
    }
    m_rootObj.insert(QStringLiteral("cells"), cells);
    return writeDocumentFromRoot();
}

bool NotebookWidget::writeDocumentFromRoot()
{
    const QString serialized = QString::fromUtf8(QJsonDocument(m_rootObj).toJson(QJsonDocument::Indented));
    if (serialized == m_doc->text()) {
        m_lastSyncedText = serialized;
        m_errorBanner->hide();
        return true;
    }

    m_updatingDoc = true;
    const bool updated = m_doc->setText(serialized);
    m_updatingDoc = false;
    if (!updated) {
        m_errorBanner->setText(i18n("Cannot update the notebook document. Check whether it is read-only. Changes have not been saved."));
        m_errorBanner->show();
        return false;
    }
    m_lastSyncedText = serialized;
    m_errorBanner->hide();
    return true;
}

bool NotebookWidget::eventFilter(QObject *watched, QEvent *event)
{
    if ((event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) && isVisible()) {
        auto *ke = static_cast<QKeyEvent *>(event);
        auto *w = qobject_cast<QWidget *>(watched);
        bool belongsToNotebook = w && (w == this || isAncestorOf(w));
        if (w && !belongsToNotebook) {
            for (const CellCardWidget *card : m_cellCards) {
                if (const auto *editor = card->editor(); editor && editor->ownsCompletionPopup(w)) {
                    belongsToNotebook = true;
                    break;
                }
            }
        }
        if (belongsToNotebook) {
            if (ke->matches(QKeySequence::Save)) {
                if (event->type() == QEvent::ShortcutOverride) {
                    ke->accept();
                    return true;
                }
                if (!ke->isAutoRepeat()) {
                    saveNotebook();
                }
                return true;
            }
            if (ke->matches(QKeySequence::Find)) {
                if (event->type() == QEvent::ShortcutOverride) {
                    ke->accept();
                    return true;
                }
                if (!ke->isAutoRepeat()) {
                    openFindBar();
                }
                return true;
            }
            if (m_findBar && m_findBar->isVisible() && ke->key() == Qt::Key_Escape
                && w && (w == m_findBar || m_findBar->isAncestorOf(w))) {
                if (event->type() == QEvent::KeyPress) {
                    closeFindBar();
                } else {
                    ke->accept();
                }
                return true;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void NotebookWidget::keyPressEvent(QKeyEvent *event)
{
    if (m_cellCards.isEmpty()) {
        QWidget::keyPressEvent(event);
        return;
    }

    const auto mods = event->modifiers() & ~Qt::KeypadModifier;
    const int key = event->key();

    // Command-mode Undo/Redo for structural cell actions
    if (event->matches(QKeySequence::Undo) && m_undoStack.canUndo()) {
        m_undoStack.undo();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Redo) && m_undoStack.canRedo()) {
        m_undoStack.redo();
        event->accept();
        return;
    }

    if (mods == Qt::NoModifier) {
        if (key == Qt::Key_Up || key == Qt::Key_K) {
            m_pendingDeleteKey = false;
            if (m_activeCellIndex > 0) {
                setActiveCell(m_activeCellIndex - 1);
                scrollToCell(m_activeCellIndex);
            }
            event->accept();
            return;
        }
        if (key == Qt::Key_Down || key == Qt::Key_J) {
            m_pendingDeleteKey = false;
            if (m_activeCellIndex + 1 < m_cellCards.size()) {
                setActiveCell(m_activeCellIndex + 1);
                scrollToCell(m_activeCellIndex);
            }
            event->accept();
            return;
        }
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            m_pendingDeleteKey = false;
            m_commandMode = false;
            m_cellCards.at(m_activeCellIndex)->focusEditor();
            updateStatusLabel();
            event->accept();
            return;
        }
        if (key == Qt::Key_A) {
            m_pendingDeleteKey = false;
            onAddCellAbove(m_activeCellIndex, QStringLiteral("code"));
            event->accept();
            return;
        }
        if (key == Qt::Key_B) {
            m_pendingDeleteKey = false;
            onAddCell(m_activeCellIndex, QStringLiteral("code"));
            event->accept();
            return;
        }
        if (key == Qt::Key_M) {
            m_pendingDeleteKey = false;
            onChangeCellType(m_activeCellIndex, QStringLiteral("markdown"));
            event->accept();
            return;
        }
        if (key == Qt::Key_Y) {
            m_pendingDeleteKey = false;
            onChangeCellType(m_activeCellIndex, QStringLiteral("code"));
            event->accept();
            return;
        }
        if (key == Qt::Key_D) {
            if (m_pendingDeleteKey) {
                m_pendingDeleteKey = false;
                m_deleteKeyTimer.stop();
                onDeleteCell(m_activeCellIndex);
            } else {
                m_pendingDeleteKey = true;
                m_deleteKeyTimer.start();
            }
            event->accept();
            return;
        }
    }

    if ((key == Qt::Key_Return || key == Qt::Key_Enter)
        && (mods & (Qt::ControlModifier | Qt::ShiftModifier))) {
        onRunCell(m_activeCellIndex, (mods & Qt::ShiftModifier) != 0);
        event->accept();
        return;
    }

    QWidget::keyPressEvent(event);
}

void NotebookWidget::saveNotebook()
{
    if (!syncDocumentFromCells()) {
        return;
    }

    if (m_doc->documentSave()) {
        m_errorBanner->hide();
        return;
    }
    m_errorBanner->setText(i18n("The notebook could not be saved. Changes remain unsaved."));
    m_errorBanner->show();
    updateStatusLabel();
}

void NotebookWidget::onFormatCell(int index)
{
    if (!canModifyNotebook() || index < 0 || index >= m_cellCards.size()) {
        return;
    }
    if (m_cellCards.at(index)->cellType() == QStringLiteral("code")) {
        m_kernel->requestFormatById(m_cellCards.at(index)->cellId(), m_cellCards.at(index)->source());
    }
}

void NotebookWidget::onFormatAll()
{
    if (!canModifyNotebook()) {
        return;
    }
    for (int i = 0; i < m_cellCards.size(); ++i) {
        if (m_cellCards.at(i)->cellType() == QStringLiteral("code")) {
            m_kernel->requestFormatById(m_cellCards.at(i)->cellId(), m_cellCards.at(i)->source());
        }
    }
}

void NotebookWidget::setActiveCell(int index)
{
    if (index < 0 || index >= m_cellCards.size()) {
        return;
    }
    m_activeCellIndex = index;
    for (int i = 0; i < m_cellCards.size(); ++i) {
        m_cellCards.at(i)->setActive(i == index);
    }
}

void NotebookWidget::onRunAll()
{
    if (!canModifyNotebook() || !syncDocumentFromCells()) {
        return;
    }
    for (CellCardWidget *card : m_cellCards) {
        if (card->cellType() == QStringLiteral("code")) {
            card->setQueued(true);
            m_kernel->enqueueCellById(card->cellId(), card->source());
        }
    }
}

void NotebookWidget::onRunAbove(int index)
{
    if (!canModifyNotebook() || !syncDocumentFromCells()) {
        return;
    }
    const int limit = qBound(0, index, static_cast<int>(m_cellCards.size()));
    for (int i = 0; i < limit; ++i) {
        CellCardWidget *card = m_cellCards.at(i);
        if (card->cellType() == QStringLiteral("code")) {
            card->setQueued(true);
            m_kernel->enqueueCellById(card->cellId(), card->source());
        }
    }
}

void NotebookWidget::onRunBelow(int index)
{
    if (!canModifyNotebook() || !syncDocumentFromCells()) {
        return;
    }
    const int start = qBound(0, index, static_cast<int>(m_cellCards.size()));
    for (int i = start; i < m_cellCards.size(); ++i) {
        CellCardWidget *card = m_cellCards.at(i);
        if (card->cellType() == QStringLiteral("code")) {
            card->setQueued(true);
            m_kernel->enqueueCellById(card->cellId(), card->source());
        }
    }
}

void NotebookWidget::onRestartAndRunAll()
{
    if (!canModifyNotebook() || !syncDocumentFromCells()) {
        return;
    }
    m_kernel->restart();
    for (CellCardWidget *c : m_cellCards) {
        c->setQueued(false);
        c->setRunning(false);
    }
    onRunAll();
}

void NotebookWidget::onRunCell(int index, bool advanceNext)
{
    if (!canModifyNotebook() || index < 0 || index >= m_cellCards.size()) {
        return;
    }
    if (!syncDocumentFromCells()) {
        return;
    }
    CellCardWidget *card = m_cellCards.at(index);
    if (card->cellType() == QStringLiteral("code")) {
        card->setQueued(true);
        m_kernel->enqueueCellById(card->cellId(), card->source());
    }
    if (advanceNext) {
        if (index + 1 < m_cellCards.size()) {
            setActiveCell(index + 1);
            scrollToCell(index + 1);
            m_cellCards.at(index + 1)->focusEditor();
        } else {
            onAddCell(index, QStringLiteral("code"));
        }
    }
}

void NotebookWidget::onClearCellOutput(int index)
{
    if (!canModifyNotebook() || index < 0 || index >= m_cellCards.size()) {
        return;
    }
    if (!syncDocumentFromCells()) {
        return;
    }
    QJsonArray cells = m_rootObj.value(QStringLiteral("cells")).toArray();
    if (index < cells.size()) {
        QJsonObject c = cells.at(index).toObject();
        if (c.value(QStringLiteral("cell_type")).toString() == QStringLiteral("code")) {
            c.insert(QStringLiteral("execution_count"), QJsonValue::Null);
            c.insert(QStringLiteral("outputs"), QJsonArray());
            cells[index] = c;
            m_rootObj.insert(QStringLiteral("cells"), cells);
            if (writeDocumentFromRoot()) {
                m_cellCards.at(index)->clearOutputs();
            }
        }
    }
}

void NotebookWidget::onChangeCellType(int index, const QString &newType)
{
    if (!canModifyNotebook() || index < 0 || index >= m_cellCards.size()) {
        return;
    }
    if (m_cellCards.at(index)->cellType() == newType) {
        return;
    }
    if (!syncDocumentFromCells()) {
        return;
    }
    const QJsonObject beforeObj = m_cellCards.at(index)->toJsonObject();
    QJsonObject afterObj = beforeObj;
    afterObj.insert(QStringLiteral("cell_type"), newType);
    if (newType == QStringLiteral("code")) {
        if (!afterObj.contains(QStringLiteral("execution_count"))) {
            afterObj.insert(QStringLiteral("execution_count"), QJsonValue::Null);
        }
        if (!afterObj.contains(QStringLiteral("outputs"))) {
            afterObj.insert(QStringLiteral("outputs"), QJsonArray());
        }
    } else {
        afterObj.remove(QStringLiteral("execution_count"));
        afterObj.remove(QStringLiteral("outputs"));
    }
    m_undoStack.push(new ChangeCellTypeCommand(this, index, beforeObj, afterObj));
}

void NotebookWidget::onAddCell(int afterIndex, const QString &cellType)
{
    if (!canModifyNotebook() || !syncDocumentFromCells()) {
        return;
    }
    const int insertPos = (afterIndex < 0 || afterIndex >= m_cellCards.size())
        ? static_cast<int>(m_cellCards.size())
        : (afterIndex + 1);
    m_undoStack.push(new AddCellCommand(this, insertPos, makeEmptyCellObject(cellType)));
}

void NotebookWidget::onAddCellAbove(int beforeIndex, const QString &cellType)
{
    if (!canModifyNotebook() || !syncDocumentFromCells()) {
        return;
    }
    const int insertPos = qBound(0, beforeIndex, static_cast<int>(m_cellCards.size()));
    m_undoStack.push(new AddCellCommand(this, insertPos, makeEmptyCellObject(cellType)));
}

void NotebookWidget::onMoveCell(int index, int delta)
{
    const int target = index + delta;
    if (!canModifyNotebook() || index < 0 || index >= m_cellCards.size() || target < 0 || target >= m_cellCards.size()) {
        return;
    }
    if (!syncDocumentFromCells()) {
        return;
    }
    m_undoStack.push(new MoveCellCommand(this, index, target));
}

void NotebookWidget::onDeleteCell(int index)
{
    if (!canModifyNotebook() || index < 0 || index >= m_cellCards.size()) {
        return;
    }
    if (!syncDocumentFromCells()) {
        return;
    }
    m_undoStack.push(new DeleteCellCommand(this, index, m_cellCards.at(index)->toJsonObject()));
}

void NotebookWidget::onClearOutputs()
{
    if (!canModifyNotebook() || !syncDocumentFromCells()) {
        return;
    }
    QJsonArray cells = m_rootObj.value(QStringLiteral("cells")).toArray();
    for (int i = 0; i < cells.size(); ++i) {
        QJsonObject c = cells.at(i).toObject();
        if (c.value(QStringLiteral("cell_type")).toString() == QStringLiteral("code")) {
            c.insert(QStringLiteral("execution_count"), QJsonValue::Null);
            c.insert(QStringLiteral("outputs"), QJsonArray());
            cells[i] = c;
        }
    }
    const QJsonObject previousRoot = m_rootObj;
    m_rootObj.insert(QStringLiteral("cells"), cells);
    if (!writeDocumentFromRoot()) {
        m_rootObj = previousRoot;
        return;
    }
    // Clear outputs incrementally without destroying cell editors / undo stacks!
    for (CellCardWidget *card : m_cellCards) {
        if (card->cellType() == QStringLiteral("code")) {
            card->clearOutputs();
        }
    }
}

void NotebookWidget::applySelectedPython(const QString &pythonPath)
{
    if (pythonPath.isEmpty()) {
        return;
    }
    m_customPythonChosen = true;
    m_kernel->setPythonExecutable(pythonPath);
    if (m_lsp && m_doc) {
        const QString workDir = m_kernel->workingDirectory();
        const QString docUri = m_doc->url().isLocalFile()
            ? QUrl::fromLocalFile(workDir + QStringLiteral("/._kate_") + QFileInfo(m_doc->url().toLocalFile()).completeBaseName() + QStringLiteral(".py")).toString()
            : QUrl::fromLocalFile(QDir::tempPath() + QStringLiteral("/._kate_notebook_%1.py").arg(reinterpret_cast<quintptr>(this))).toString();
        m_lsp->configure(workDir, docUri, pythonPath);
    }
    updateStatusLabel();
}

void NotebookWidget::onSelectPython()
{
    const QList<PythonEnvironment> envs = NotebookKernel::discoverEnvironments(m_kernel->workingDirectory());
    const QString currentPy = QDir::cleanPath(QFileInfo(m_kernel->pythonExecutable()).absoluteFilePath());

    QMenu menu(this);
    menu.setStyleSheet(styledMenuSheet(m_pal));
    if (!envs.isEmpty()) {
        for (const PythonEnvironment &env : envs) {
            QAction *act = menu.addAction(QStringLiteral("%1  —  %2").arg(env.label, env.pythonPath));
            act->setCheckable(true);
            act->setChecked(QDir::cleanPath(env.pythonPath) == currentPy);
            connect(act, &QAction::triggered, this, [this, path = env.pythonPath]() {
                applySelectedPython(path);
            });
        }
        menu.addSeparator();
    }

    QAction *browseAct = menu.addAction(QIcon::fromTheme(QStringLiteral("document-open")), i18n("Browse for Python Executable..."));
    connect(browseAct, &QAction::triggered, this, [this]() {
        const QString startDir = m_kernel->workingDirectory().isEmpty()
            ? QDir::homePath()
            : m_kernel->workingDirectory();
        const QString chosen = QFileDialog::getOpenFileName(this, i18n("Select Python Executable"), startDir);
        applySelectedPython(chosen);
    });

    if (m_pythonBtn) {
        menu.exec(m_pythonBtn->mapToGlobal(QPoint(0, m_pythonBtn->height())));
    } else {
        menu.exec(QCursor::pos());
    }
}

void NotebookWidget::onExportHtml()
{
    if (!syncDocumentFromCells()) {
        return;
    }

    QString suggested = QStringLiteral("notebook.html");
    if (m_doc->url().isLocalFile()) {
        const QFileInfo fi(m_doc->url().toLocalFile());
        suggested = fi.absolutePath() + QStringLiteral("/") + fi.completeBaseName() + QStringLiteral(".html");
    }
    const QString outPath = QFileDialog::getSaveFileName(this, i18n("Export Notebook as HTML"), suggested, i18n("HTML Files (*.html *.htm)"));
    if (outPath.isEmpty()) {
        return;
    }

    NotebookRenderOptions opts;
    opts.theme = m_theme;
    opts.fallbackPalette = QApplication::palette();
    opts.uiFont = QApplication::font();
    opts.monoFont = m_monoFont;
    opts.zoomOffset = m_zoomOffset;
    opts.interactiveLinks = false;

    QFile file(outPath);
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        QTextStream out(&file);
        out << m_notebookRenderer.exportHtml(m_doc->text().toUtf8(), opts);
    }
}

void NotebookWidget::onKernelStateChanged(bool, bool busy, const QString &info)
{
    m_kernelInfo = info;
    if (m_interruptBtn) {
        m_interruptBtn->setEnabled(busy);
    }
    updateStatusLabel();
}

void NotebookWidget::onCellStartedById(const QString &cellId)
{
    m_cellTimers[cellId].start();
    const int idx = findCellIndexById(cellId);
    if (idx >= 0 && idx < m_cellCards.size()) {
        m_cellCards.at(idx)->setRunning(true);
    }
}

void NotebookWidget::onCellOutputUpdatedById(const QString &cellId, const QJsonArray &outputs)
{
    const int idx = findCellIndexById(cellId);
    if (idx >= 0 && idx < m_cellCards.size()) {
        m_cellCards.at(idx)->setStreamingOutputs(outputs);
    }
}

void NotebookWidget::onCellFinishedById(const QString &cellId, int executionCount, const QJsonArray &outputs, bool hadError)
{
    qint64 elapsedMs = -1;
    if (m_cellTimers.contains(cellId)) {
        elapsedMs = m_cellTimers.take(cellId).elapsed();
    }
    if (hadError) {
        for (CellCardWidget *c : m_cellCards) {
            c->setQueued(false);
        }
    }
    const int idx = findCellIndexById(cellId);
    if (idx >= 0 && idx < m_cellCards.size()) {
        m_cellCards.at(idx)->setOutputs(executionCount, outputs, hadError, elapsedMs);
    }

    QJsonArray cells = m_rootObj.value(QStringLiteral("cells")).toArray();
    if (idx >= 0 && idx < cells.size()) {
        QJsonObject c = cells.at(idx).toObject();
        if (c.value(QStringLiteral("cell_type")).toString() == QStringLiteral("code")) {
            c.insert(QStringLiteral("execution_count"), executionCount > 0 ? QJsonValue(executionCount) : QJsonValue::Null);
            c.insert(QStringLiteral("outputs"), outputs);
            cells[idx] = c;
            m_rootObj.insert(QStringLiteral("cells"), cells);
            syncDocumentFromCells();
        }
    }

    if (m_varsPanel && m_varsPanel->isVisible()) {
        m_kernel->requestVariables();
    }
}

void NotebookWidget::onCellFinishedByIndex(int index, int executionCount, const QJsonArray &outputs, bool hadError)
{
    if (index < 0 || index >= m_cellCards.size()) {
        return;
    }
    onCellFinishedById(m_cellCards.at(index)->cellId(), executionCount, outputs, hadError);
}

void NotebookWidget::onInputRequested(const QString &, const QString &prompt, bool password)
{
    bool ok = false;
    const QString text = QInputDialog::getText(
        this,
        i18n("Notebook Input"),
        prompt.isEmpty() ? i18n("Enter input:") : prompt,
        password ? QLineEdit::Password : QLineEdit::Normal,
        QString(),
        &ok);
    m_kernel->sendInputReply(ok ? text : QString());
}

void NotebookWidget::onVariablesReady(const QList<KernelVariable> &variables)
{
    if (!m_varsTree) {
        return;
    }
    m_varsTree->clear();
    for (const KernelVariable &v : variables) {
        auto *item = new QTreeWidgetItem(m_varsTree, {v.name, v.typeName, v.sizeOrShape, v.preview});
        item->setToolTip(3, v.preview);
    }
}

void NotebookWidget::clearSearchHighlights()
{
    m_searchMatches.clear();
    m_currentMatchIdx = -1;
    for (CellCardWidget *c : m_cellCards) {
        c->setSearchHighlights({}, -1);
    }
    if (m_findCountLabel) {
        m_findCountLabel->clear();
    }
}

void NotebookWidget::updateSearchMatches(bool jumpToNearest)
{
    clearSearchHighlights();
    if (!m_findInput) {
        return;
    }
    const QString needle = m_findInput->text();
    if (needle.isEmpty()) {
        return;
    }

    const Qt::CaseSensitivity cs = (m_findCaseBox && m_findCaseBox->isChecked())
        ? Qt::CaseSensitive
        : Qt::CaseInsensitive;

    for (int i = 0; i < m_cellCards.size(); ++i) {
        const QString src = m_cellCards.at(i)->source();
        int from = 0;
        while ((from = src.indexOf(needle, from, cs)) >= 0) {
            m_searchMatches.append({i, from, from + static_cast<int>(needle.size())});
            from += qMax(1, static_cast<int>(needle.size()));
        }
    }

    if (m_searchMatches.isEmpty()) {
        if (m_findCountLabel) {
            m_findCountLabel->setText(i18n("0 matches"));
        }
        return;
    }

    if (jumpToNearest) {
        m_currentMatchIdx = 0;
        for (int i = 0; i < m_searchMatches.size(); ++i) {
            if (m_searchMatches.at(i).cellIndex >= m_activeCellIndex) {
                m_currentMatchIdx = i;
                break;
            }
        }
    } else if (m_currentMatchIdx < 0 || m_currentMatchIdx >= m_searchMatches.size()) {
        m_currentMatchIdx = 0;
    }

    jumpToSearchMatch(0);
}

void NotebookWidget::jumpToSearchMatch(int delta)
{
    if (m_searchMatches.isEmpty()) {
        return;
    }
    m_currentMatchIdx = (m_currentMatchIdx + delta + m_searchMatches.size()) % m_searchMatches.size();

    QHash<int, QList<QPair<int, int>>> perCell;
    QHash<int, int> activeLocalIdx;
    for (int i = 0; i < m_searchMatches.size(); ++i) {
        const auto &m = m_searchMatches.at(i);
        const int local = perCell[m.cellIndex].size();
        perCell[m.cellIndex].append({m.start, m.end});
        if (i == m_currentMatchIdx) {
            activeLocalIdx[m.cellIndex] = local;
        }
    }

    for (int i = 0; i < m_cellCards.size(); ++i) {
        m_cellCards.at(i)->setSearchHighlights(perCell.value(i), activeLocalIdx.value(i, -1));
    }

    const auto &cur = m_searchMatches.at(m_currentMatchIdx);
    setActiveCell(cur.cellIndex);
    scrollToCell(cur.cellIndex);

    if (m_findCountLabel) {
        m_findCountLabel->setText(i18n("%1 / %2").arg(m_currentMatchIdx + 1).arg(m_searchMatches.size()));
    }
}

} // namespace KateNotebook
