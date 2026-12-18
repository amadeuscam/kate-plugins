/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "cellcardwidget.h"
#include "notebookansi.h"
#include "notebookpopups.h"

#include <KLocalizedString>

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDialog>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QIcon>
#include <QImage>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPixmap>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTimer>
#include <QToolButton>
#include <QUuid>
#include <QVBoxLayout>
#include <QtMath>

namespace KateNotebook
{

namespace
{

constexpr int kDefaultOutputMaxHeight = 440;

class ResponsiveImageLabel final : public QLabel
{
public:
    ResponsiveImageLabel(const QImage &image, const QString &mime, QWidget *parent = nullptr)
        : QLabel(parent)
        , m_image(image)
        , m_mime(mime)
    {
        setCursor(Qt::PointingHandCursor);
        setToolTip(i18n("Click to view full size or save image"));
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setAlignment(Qt::AlignLeft | Qt::AlignTop);
        updateScaledPixmap();
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QLabel::resizeEvent(event);
        updateScaledPixmap();
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && !m_image.isNull()) {
            openLightbox();
            event->accept();
            return;
        }
        QLabel::mousePressEvent(event);
    }

private:
    void updateScaledPixmap()
    {
        if (m_image.isNull()) {
            return;
        }
        const qreal dpr = qMax(1.0, devicePixelRatioF());
        const int availW = width() > 40 ? qMin(width(), 920) : 760;
        const int logicalW = qMin(m_image.width(), availW);
        const int logicalH = qMax(1, qRound(static_cast<qreal>(m_image.height()) * logicalW / qMax(1, m_image.width())));

        QPixmap pm = QPixmap::fromImage(
            m_image.scaled(qRound(logicalW * dpr), qRound(logicalH * dpr),
                           Qt::KeepAspectRatio, Qt::SmoothTransformation));
        pm.setDevicePixelRatio(dpr);
        setPixmap(pm);
        setFixedHeight(logicalH + 4);
    }

    void openLightbox()
    {
        QDialog dlg(window());
        dlg.setWindowTitle(i18n("Image Output (%1 × %2)").arg(m_image.width()).arg(m_image.height()));
        dlg.resize(qMin(1100, m_image.width() + 60), qMin(800, m_image.height() + 90));

        auto *layout = new QVBoxLayout(&dlg);
        auto *scroll = new QScrollArea(&dlg);
        scroll->setWidgetResizable(false);
        scroll->setAlignment(Qt::AlignCenter);

        auto *fullLabel = new QLabel(scroll);
        fullLabel->setPixmap(QPixmap::fromImage(m_image));
        fullLabel->adjustSize();
        scroll->setWidget(fullLabel);
        layout->addWidget(scroll, 1);

        auto *btnBar = new QHBoxLayout();
        btnBar->addStretch(1);
        auto *saveBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("document-save")), i18n("Save Image..."), &dlg);
        auto *closeBtn = new QPushButton(i18n("Close"), &dlg);
        connect(saveBtn, &QPushButton::clicked, &dlg, [this, &dlg]() {
            const QString ext = m_mime.contains(QStringLiteral("jpeg")) ? QStringLiteral("jpg") : QStringLiteral("png");
            const QString path = QFileDialog::getSaveFileName(
                &dlg, i18n("Save Output Image"), QStringLiteral("output.") + ext,
                i18n("Images (*.png *.jpg *.jpeg *.webp)"));
            if (!path.isEmpty()) {
                m_image.save(path);
            }
        });
        connect(closeBtn, &QPushButton::clicked, &dlg, &QDialog::accept);
        btnBar->addWidget(saveBtn);
        btnBar->addWidget(closeBtn);
        layout->addLayout(btnBar);

        dlg.exec();
    }

    QImage m_image;
    QString m_mime;
};

} // namespace

class AutoSizedTextBrowser final : public QTextBrowser
{
public:
    explicit AutoSizedTextBrowser(QWidget *parent = nullptr)
        : QTextBrowser(parent)
    {
        setFrameShape(QFrame::NoFrame);
        setOpenLinks(false);
        setOpenExternalLinks(false);
        setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        viewport()->setAutoFillBackground(false);
        setStyleSheet(QStringLiteral("QTextBrowser { background: transparent; border: none; }"));
        connect(document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged,
                this, &AutoSizedTextBrowser::syncHeight);
        connect(document(), &QTextDocument::contentsChanged, this, [this]() {
            m_cachedIdealWidth = -1.0;
        });
        connect(horizontalScrollBar(), &QScrollBar::rangeChanged, this, [this](int, int maxVal) {
            const bool hasHScroll = (maxVal > 0);
            if (!m_syncingHeight && hasHScroll != m_lastHadHScroll) {
                m_lastHadHScroll = hasHScroll;
                QTimer::singleShot(0, this, &AutoSizedTextBrowser::syncHeight);
            }
        });
    }

    void setAllowHorizontalExpansion(bool allow)
    {
        m_allowHorizontalExpansion = allow;
        m_cachedIdealWidth = -1.0;
    }

    void setMaxAutoHeight(int maxH)
    {
        m_maxAutoHeight = maxH;
        syncHeight();
    }

    void setExpandButton(QToolButton *btn)
    {
        m_expandBtn = btn;
        syncHeight();
    }

    bool isCapped() const { return m_isCapped; }

    void setExpanded(bool expanded)
    {
        if (m_expanded == expanded) {
            return;
        }
        m_expanded = expanded;
        syncHeight();
    }

    bool isExpanded() const { return m_expanded; }

    void syncHeight()
    {
        if (m_syncingHeight) {
            return;
        }
        m_syncingHeight = true;
        const int vw = viewport()->width();
        if (vw > 20) {
            if (m_allowHorizontalExpansion) {
                if (m_cachedIdealWidth < 0.0) {
                    const QSignalBlocker docBlocker(document());
                    const QSignalBlocker sbBlocker(horizontalScrollBar());
                    document()->setTextWidth(qMax(vw, 2400));
                    m_cachedIdealWidth = document()->idealWidth();
                }
                const qreal targetW = qMax(static_cast<qreal>(vw), m_cachedIdealWidth);
                if (!qFuzzyCompare(document()->textWidth(), targetW)) {
                    document()->setTextWidth(targetW);
                }
            } else if (!qFuzzyCompare(document()->textWidth(), static_cast<qreal>(vw))) {
                document()->setTextWidth(vw);
            }
        }
        const bool needHScroll = (horizontalScrollBarPolicy() != Qt::ScrollBarAlwaysOff)
            && (horizontalScrollBar()->maximum() > 0 || horizontalScrollBar()->isVisible()
                || (vw > 20 && document()->idealWidth() > vw));
        m_lastHadHScroll = needHScroll;
        const int hScrollH = needHScroll
            ? (qMax(horizontalScrollBar()->height(), horizontalScrollBar()->sizeHint().height()) + 4)
            : 0;
        const int fullH = qMax(24, qCeil(document()->size().height()) + hScrollH + frameWidth() * 2 + 10);

        const bool exceedsCap = (m_maxAutoHeight > 0 && fullH > m_maxAutoHeight);
        m_isCapped = exceedsCap && !m_expanded;

        if (m_isCapped) {
            setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
            if (height() != m_maxAutoHeight) {
                setFixedHeight(m_maxAutoHeight);
            }
        } else {
            setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            if (height() != fullH) {
                setFixedHeight(fullH);
            }
            if (verticalScrollBar()->value() != 0) {
                verticalScrollBar()->setValue(0);
            }
        }

        if (m_expandBtn) {
            m_expandBtn->setVisible(exceedsCap);
            m_expandBtn->setText(m_expanded ? i18n("Collapse output") : i18n("Show full output"));
        }
        m_syncingHeight = false;
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QTextBrowser::resizeEvent(event);
        syncHeight();
    }

    void wheelEvent(QWheelEvent *event) override
    {
        if (m_isCapped && verticalScrollBar()->maximum() > 0) {
            const int v = verticalScrollBar()->value();
            const int dy = event->angleDelta().y();
            if ((dy > 0 && v > verticalScrollBar()->minimum())
                || (dy < 0 && v < verticalScrollBar()->maximum())) {
                QTextBrowser::wheelEvent(event);
                return;
            }
        }
        event->ignore();
    }

private:
    bool m_allowHorizontalExpansion = false;
    bool m_syncingHeight = false;
    bool m_lastHadHScroll = false;
    bool m_isCapped = false;
    bool m_expanded = false;
    int m_maxAutoHeight = 0;
    qreal m_cachedIdealWidth = -1.0;
    QToolButton *m_expandBtn = nullptr;
};

CellCardWidget::CellCardWidget(int index,
                               const QJsonObject &cellObj,
                               const QString &notebookLang,
                               KSyntaxHighlighting::Repository &repo,
                               MarkdownRenderer &mdRenderer,
                               const RenderPalette &pal,
                               const KSyntaxHighlighting::Theme &theme,
                               const QFont &uiFont,
                               const QFont &monoFont,
                               int zoomOffset,
                               QWidget *parent)
    : QFrame(parent)
    , m_index(index)
    , m_cellObj(cellObj)
    , m_repo(repo)
    , m_mdRenderer(mdRenderer)
    , m_pal(pal)
    , m_theme(theme)
    , m_uiFont(uiFont)
    , m_monoFont(monoFont)
    , m_zoomOffset(zoomOffset)
{
    m_cellId = cellObj.value(QStringLiteral("id")).toString();
    if (m_cellId.isEmpty()) {
        m_cellId = QUuid::createUuid().toString(QUuid::Id128).left(8);
        m_cellObj.insert(QStringLiteral("id"), m_cellId);
    }

    m_cellType = cellObj.value(QStringLiteral("cell_type")).toString(QStringLiteral("code"));
    m_source = joinJsonText(cellObj.value(QStringLiteral("source")));
    if (m_source.isEmpty() && cellObj.contains(QStringLiteral("input"))) {
        m_source = joinJsonText(cellObj.value(QStringLiteral("input")));
    }

    const QJsonValue execVal = cellObj.value(QStringLiteral("execution_count"));
    m_executionCount = execVal.isDouble() ? execVal.toInt() : -1;
    m_outputs = cellObj.value(QStringLiteral("outputs")).toArray();

    if (m_executionCount >= 0) {
        bool hasErr = false;
        for (const QJsonValue &ov : m_outputs) {
            if (ov.toObject().value(QStringLiteral("output_type")).toString() == QStringLiteral("error")) {
                hasErr = true;
                break;
            }
        }
        m_runState = hasErr ? RunState::Error : RunState::Success;
    }

    const QString metaLang = cellObj.value(QStringLiteral("metadata")).toObject().value(QStringLiteral("language")).toString();
    m_cellLang = metaLang.isEmpty() ? notebookLang : metaLang;
    if (m_cellLang.isEmpty()) {
        m_cellLang = QStringLiteral("python");
    }

    setObjectName(QStringLiteral("CellCard"));
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);

    auto *outer = new QHBoxLayout(this);
    outer->setContentsMargins(0, 4, 8, 4);
    outer->setSpacing(8);

    m_accentBar = new QFrame(this);
    m_accentBar->setFixedWidth(3);
    outer->addWidget(m_accentBar);

    // Left VS Code gutter
    auto *gutter = new QWidget(this);
    gutter->setFixedWidth(64);
    auto *gutterLayout = new QVBoxLayout(gutter);
    gutterLayout->setContentsMargins(0, 6, 0, 4);
    gutterLayout->setSpacing(4);
    gutterLayout->setAlignment(Qt::AlignTop | Qt::AlignHCenter);

    if (m_cellType == QStringLiteral("code")) {
        m_runBtn = new QPushButton(QStringLiteral("▶"), gutter);
        m_runBtn->setFixedSize(28, 28);
        m_runBtn->setCursor(Qt::PointingHandCursor);
        m_runBtn->setFocusPolicy(Qt::NoFocus);
        m_runBtn->setToolTip(i18n("Run cell (Ctrl+Enter)"));
        connect(m_runBtn, &QPushButton::clicked, this, [this]() {
            Q_EMIT activated(m_index);
            Q_EMIT runRequested(m_index, false);
        });
        gutterLayout->addWidget(m_runBtn, 0, Qt::AlignHCenter);

        m_promptLabel = new QLabel(gutter);
        m_promptLabel->setAlignment(Qt::AlignCenter);
        gutterLayout->addWidget(m_promptLabel, 0, Qt::AlignHCenter);

        m_execBadge = new QLabel(gutter);
        m_execBadge->setAlignment(Qt::AlignCenter);
        gutterLayout->addWidget(m_execBadge, 0, Qt::AlignHCenter);
    } else if (m_cellType == QStringLiteral("markdown")) {
        m_editMdBtn = new QToolButton(gutter);
        m_editMdBtn->setIcon(QIcon::fromTheme(QStringLiteral("document-edit")));
        m_editMdBtn->setAutoRaise(true);
        m_editMdBtn->setFixedSize(26, 26);
        m_editMdBtn->setToolTip(i18n("Edit Markdown (double-click)"));
        connect(m_editMdBtn, &QToolButton::clicked, this, [this]() {
            Q_EMIT activated(m_index);
            if (m_markdownEditing) {
                exitMarkdownEditMode();
            } else {
                enterMarkdownEditMode();
            }
        });
        gutterLayout->addWidget(m_editMdBtn, 0, Qt::AlignHCenter);
    }
    gutterLayout->addStretch(1);
    outer->addWidget(gutter);

    // Right main cell body
    auto *body = new QWidget(this);
    body->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    auto *bodyLayout = new QVBoxLayout(body);
    bodyLayout->setContentsMargins(0, 2, 0, 2);
    bodyLayout->setSpacing(4);

    // Compact top action strip (VS Code style)
    m_actionsBar = new QWidget(body);
    auto *actLayout = new QHBoxLayout(m_actionsBar);
    actLayout->setContentsMargins(2, 0, 2, 0);
    actLayout->setSpacing(2);

    m_typeBtn = new QToolButton(m_actionsBar);
    m_typeBtn->setText(m_cellType == QStringLiteral("code") ? m_cellLang : m_cellType);
    m_typeBtn->setAutoRaise(true);
    m_typeBtn->setFocusPolicy(Qt::NoFocus);
    m_typeBtn->setCursor(Qt::PointingHandCursor);
    m_typeBtn->setToolTip(i18n("Change cell type (Code / Markdown / Raw)"));
    m_typeBtn->setPopupMode(QToolButton::InstantPopup);
    auto *typeMenu = new QMenu(m_typeBtn);
    for (const QString &t : {QStringLiteral("code"), QStringLiteral("markdown"), QStringLiteral("raw")}) {
        QAction *act = typeMenu->addAction(t == QStringLiteral("code") ? i18n("Code")
                                         : t == QStringLiteral("markdown") ? i18n("Markdown")
                                                                           : i18n("Raw"));
        act->setCheckable(true);
        act->setChecked(m_cellType == t);
        connect(act, &QAction::triggered, this, [this, t]() {
            if (m_cellType != t) {
                Q_EMIT changeTypeRequested(m_index, t);
            }
        });
    }
    m_typeBtn->setMenu(typeMenu);
    actLayout->addWidget(m_typeBtn);
    actLayout->addStretch(1);

    auto makeMiniBtn = [this](const QString &iconName, const QString &fallbackText, const QString &tip) {
        auto *b = new QToolButton(m_actionsBar);
        const QIcon ic = QIcon::fromTheme(iconName);
        if (!ic.isNull()) {
            b->setIcon(ic);
        } else {
            b->setText(fallbackText);
        }
        b->setIconSize(QSize(13, 13));
        b->setFixedSize(22, 20);
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setToolTip(tip);
        return b;
    };

    QToolButton *runMenuBtn = nullptr;
    QToolButton *formatBtn = nullptr;
    if (m_cellType == QStringLiteral("code")) {
        runMenuBtn = makeMiniBtn(QStringLiteral("media-skip-forward"), QStringLiteral("»"), i18n("Run above / Run below"));
        runMenuBtn->setPopupMode(QToolButton::InstantPopup);
        auto *runMenu = new QMenu(runMenuBtn);
        connect(runMenu->addAction(i18n("Run All Above")), &QAction::triggered, this, [this]() {
            Q_EMIT runAboveRequested(m_index);
        });
        connect(runMenu->addAction(i18n("Run Cell and Below")), &QAction::triggered, this, [this]() {
            Q_EMIT runBelowRequested(m_index);
        });
        runMenu->addSeparator();
        connect(runMenu->addAction(i18n("Clear Cell Output")), &QAction::triggered, this, [this]() {
            Q_EMIT clearOutputRequested(m_index);
        });
        runMenuBtn->setMenu(runMenu);

        formatBtn = makeMiniBtn(QStringLiteral("format-text-code"), QStringLiteral("Fmt"), i18n("Format Python cell (Ctrl+Shift+F)"));
        if (formatBtn->icon().isNull()) {
            formatBtn->setText(QStringLiteral("Fmt"));
        }
        formatBtn->setFixedWidth(28);
        connect(formatBtn, &QToolButton::clicked, this, [this]() { Q_EMIT formatRequested(m_index); });
    }

    auto *upBtn = makeMiniBtn(QStringLiteral("go-up"), QStringLiteral("↑"), i18n("Move cell up"));
    auto *downBtn = makeMiniBtn(QStringLiteral("go-down"), QStringLiteral("↓"), i18n("Move cell down"));
    auto *addCodeBtn = makeMiniBtn(QStringLiteral("list-add"), QStringLiteral("+"), i18n("Add code cell below"));
    auto *addMdBtn = new QToolButton(m_actionsBar);
    addMdBtn->setText(QStringLiteral("+MD"));
    addMdBtn->setAutoRaise(true);
    addMdBtn->setFocusPolicy(Qt::NoFocus);
    addMdBtn->setFixedHeight(20);
    addMdBtn->setToolTip(i18n("Add Markdown cell below"));
    auto *delBtn = makeMiniBtn(QStringLiteral("edit-delete"), QStringLiteral("×"), i18n("Delete cell"));

    connect(upBtn, &QToolButton::clicked, this, [this]() { Q_EMIT moveRequested(m_index, -1); });
    connect(downBtn, &QToolButton::clicked, this, [this]() { Q_EMIT moveRequested(m_index, 1); });
    connect(addCodeBtn, &QToolButton::clicked, this, [this]() { Q_EMIT addBelowRequested(m_index, QStringLiteral("code")); });
    connect(addMdBtn, &QToolButton::clicked, this, [this]() { Q_EMIT addBelowRequested(m_index, QStringLiteral("markdown")); });
    connect(delBtn, &QToolButton::clicked, this, [this]() { Q_EMIT deleteRequested(m_index); });

    if (runMenuBtn) {
        actLayout->addWidget(runMenuBtn);
    }
    if (formatBtn) {
        actLayout->addWidget(formatBtn);
    }
    actLayout->addWidget(upBtn);
    actLayout->addWidget(downBtn);
    actLayout->addWidget(addCodeBtn);
    actLayout->addWidget(addMdBtn);
    actLayout->addWidget(delBtn);

    bodyLayout->addWidget(m_actionsBar);

    if (m_cellType == QStringLiteral("code") || m_cellType == QStringLiteral("raw")) {
        m_editor = new CellCodeEditor(body);
        m_highlighter = new KSyntaxHighlighting::SyntaxHighlighter(m_editor->document());
        if (m_theme.isValid()) {
            m_highlighter->setTheme(m_theme);
        }
        const auto definition = m_cellType == QStringLiteral("code")
            ? MarkdownRenderer::resolveDefinition(m_repo, m_cellLang)
            : KSyntaxHighlighting::Definition();
        m_highlighter->setDefinition(definition);
        if (m_cellType == QStringLiteral("code")) {
            auto markers = definition.multiLineCommentMarker();
            if (definition.name().compare(QStringLiteral("Python"), Qt::CaseInsensitive) == 0) {
                markers = {QStringLiteral("\"\"\""), QStringLiteral("\"\"\"")};
            }
            m_editor->setCommentMarkers(definition.singleLineCommentMarker(), markers.first, markers.second);
        }
        m_editor->setPlainText(m_source);

        connect(m_editor, &CellCodeEditor::focusEntered, this, [this]() { Q_EMIT activated(m_index); });
        connect(m_editor, &CellCodeEditor::escapePressed, this, [this]() { Q_EMIT escapePressed(m_index); });
        connect(m_editor, &CellCodeEditor::runRequested, this, [this](bool advance) {
            Q_EMIT runRequested(m_index, advance);
        });
        connect(m_editor, &CellCodeEditor::completionRequested, this, [this](const QString &expr, int line, int col) {
            Q_EMIT completionRequested(m_index, expr, line, col);
        });
        connect(m_editor, &CellCodeEditor::hoverRequested, this, [this](int line, int col, const QPoint &globalPos) {
            Q_EMIT hoverRequested(m_index, line, col, globalPos);
        });
        connect(m_editor, &CellCodeEditor::signatureHelpRequested, this, [this](int line, int col, const QPoint &globalPos) {
            Q_EMIT signatureHelpRequested(m_index, line, col, globalPos);
        });
        connect(m_editor, &CellCodeEditor::formatRequested, this, [this]() {
            Q_EMIT formatRequested(m_index);
        });
        m_editor->setAutocompleteEnabled(m_cellType == QStringLiteral("code"));
        m_editor->setSmartPythonEnabled(m_cellType == QStringLiteral("code"));
        connect(m_editor, &QPlainTextEdit::textChanged, this, [this]() {
            m_source = m_editor->toPlainText();
            if (m_cellType == QStringLiteral("code")
                && (m_runState == RunState::Success || m_runState == RunState::Error)) {
                m_runState = RunState::Stale;
                updateActiveStyle();
            }
            Q_EMIT sourceEdited(m_index, m_source);
        });
        bodyLayout->addWidget(m_editor);

        if (m_cellType == QStringLiteral("code")) {
            m_outputContainer = new QWidget(body);
            m_outputLayout = new QVBoxLayout(m_outputContainer);
            m_outputLayout->setContentsMargins(0, 4, 0, 0);
            m_outputLayout->setSpacing(4);
            bodyLayout->addWidget(m_outputContainer);
        }
    } else {
        m_mdPreview = new AutoSizedTextBrowser(body);
        m_mdPreview->installEventFilter(this);
        connect(m_mdPreview, &QTextBrowser::anchorClicked, this, [](const QUrl &url) {
            if (url.isValid() && !url.scheme().isEmpty()) {
                QDesktopServices::openUrl(url);
            }
        });
        bodyLayout->addWidget(m_mdPreview);

        m_editor = new CellCodeEditor(body);
        m_highlighter = new KSyntaxHighlighting::SyntaxHighlighter(m_editor->document());
        if (m_theme.isValid()) {
            m_highlighter->setTheme(m_theme);
        }
        m_highlighter->setDefinition(MarkdownRenderer::resolveDefinition(m_repo, QStringLiteral("Markdown")));
        m_editor->setPlainText(m_source);
        m_editor->hide();

        connect(m_editor, &CellCodeEditor::focusEntered, this, [this]() { Q_EMIT activated(m_index); });
        connect(m_editor, &CellCodeEditor::escapePressed, this, [this]() {
            exitMarkdownEditMode();
            Q_EMIT escapePressed(m_index);
        });
        connect(m_editor, &CellCodeEditor::runRequested, this, [this](bool advance) {
            exitMarkdownEditMode();
            if (advance) {
                Q_EMIT runRequested(m_index, true);
            }
        });
        connect(m_editor, &QPlainTextEdit::textChanged, this, [this]() {
            m_source = m_editor->toPlainText();
            Q_EMIT sourceEdited(m_index, m_source);
        });
        bodyLayout->addWidget(m_editor);
    }

    outer->addWidget(body, 1);

    applyTheme(m_pal, m_theme, m_uiFont, m_monoFont, m_zoomOffset);
    if (m_cellType == QStringLiteral("markdown")) {
        renderMarkdownPreview();
    } else if (m_cellType == QStringLiteral("code")) {
        rebuildOutputs();
    }
}

void CellCardWidget::setIndex(int idx)
{
    m_index = idx;
}

QJsonObject CellCardWidget::toJsonObject() const
{
    QJsonObject obj = m_cellObj;
    obj.insert(QStringLiteral("id"), m_cellId);
    obj.insert(QStringLiteral("cell_type"), m_cellType);
    obj.insert(QStringLiteral("source"), splitToJsonLines(m_source));
    if (m_cellType == QStringLiteral("code")) {
        obj.insert(QStringLiteral("execution_count"), m_executionCount >= 0 ? QJsonValue(m_executionCount) : QJsonValue::Null);
        obj.insert(QStringLiteral("outputs"), m_outputs);
    } else {
        obj.remove(QStringLiteral("execution_count"));
        obj.remove(QStringLiteral("outputs"));
    }
    return obj;
}

void CellCardWidget::showCompletions(const QString &expr, const QStringList &items)
{
    if (m_editor) {
        m_editor->showCompletions(expr, items);
    }
}

void CellCardWidget::showRichCompletions(const QString &expr, const QList<LspCompletionItem> &items)
{
    if (m_editor) {
        m_editor->showRichCompletions(expr, items);
    }
}

void CellCardWidget::setDiagnostics(const QList<LspDiagnostic> &diagnostics)
{
    if (m_editor) {
        m_editor->setDiagnostics(diagnostics);
    }
}

void CellCardWidget::setSearchHighlights(const QList<QPair<int, int>> &ranges, int activeIndex)
{
    if (m_editor) {
        m_editor->setSearchHighlights(ranges, activeIndex);
    }
}

void CellCardWidget::showHoverTooltip(const QPoint &globalPos, const QString &text)
{
    if (m_editor) {
        m_editor->showHoverTooltip(globalPos, text);
    }
}

void CellCardWidget::showSignatureTooltip(const QPoint &globalPos, const QString &text)
{
    if (m_editor) {
        m_editor->showSignatureTooltip(globalPos, text);
    }
}

void CellCardWidget::applyFormattedSource(const QString &formatted)
{
    if (m_editor) {
        m_editor->applyFormattedTextUndoable(formatted);
    }
}

int CellCardWidget::lineCount() const
{
    return m_editor ? qMax(1, m_editor->document()->blockCount()) : 1;
}

QString CellCardWidget::source() const
{
    return m_source;
}

void CellCardWidget::setReadOnly(bool readOnly)
{
    if (m_editor) {
        m_editor->setReadOnly(readOnly);
    }
}

void CellCardWidget::setLineNumbersVisible(bool visible)
{
    if (m_editor && m_cellType == QStringLiteral("code")) {
        m_editor->setLineNumbersVisible(visible);
    }
}

void CellCardWidget::setOutputs(int executionCount, const QJsonArray &outputs, bool hadError, qint64 elapsedMs)
{
    m_executionCount = executionCount;
    m_outputs = outputs;
    m_running = false;
    m_elapsedMs = elapsedMs;
    if (!hadError) {
        for (const QJsonValue &ov : outputs) {
            if (ov.toObject().value(QStringLiteral("output_type")).toString() == QStringLiteral("error")) {
                hadError = true;
                break;
            }
        }
    }
    m_runState = hadError ? RunState::Error : RunState::Success;
    m_outputsCollapsed = false;
    updateActiveStyle();
    rebuildOutputs();
}

void CellCardWidget::setStreamingOutputs(const QJsonArray &outputs)
{
    m_outputs = outputs;
    m_outputsCollapsed = false;
    rebuildOutputs();
}

void CellCardWidget::clearOutputs()
{
    m_executionCount = -1;
    m_outputs = QJsonArray();
    m_elapsedMs = -1;
    m_outputsCollapsed = false;
    if (!m_running) {
        m_runState = RunState::Idle;
    }
    updateActiveStyle();
    rebuildOutputs();
}

void CellCardWidget::setQueued(bool queued)
{
    if (queued && !m_running) {
        m_runState = RunState::Queued;
        updateActiveStyle();
    } else if (!queued && m_runState == RunState::Queued) {
        m_runState = (m_executionCount >= 0) ? RunState::Success : RunState::Idle;
        updateActiveStyle();
    }
}

void CellCardWidget::setRunning(bool running)
{
    m_running = running;
    if (running) {
        m_runState = RunState::Running;
    } else if (m_runState == RunState::Running || m_runState == RunState::Queued) {
        m_runState = (m_executionCount >= 0) ? RunState::Success : RunState::Idle;
    }
    updateActiveStyle();
}

void CellCardWidget::setActive(bool active)
{
    if (m_active == active) {
        return;
    }
    m_active = active;
    if (!active && m_markdownEditing) {
        exitMarkdownEditMode();
    }
    updateActiveStyle();
}

void CellCardWidget::focusEditor()
{
    if (m_cellType == QStringLiteral("markdown") && !m_markdownEditing) {
        enterMarkdownEditMode();
    }
    if (m_editor) {
        m_editor->setFocus();
    }
}

void CellCardWidget::enterMarkdownEditMode()
{
    if (m_cellType != QStringLiteral("markdown") || !m_editor || !m_mdPreview) {
        return;
    }
    m_markdownEditing = true;
    m_mdPreview->hide();
    m_editor->show();
    m_editor->updateAutoHeight();
    m_editor->setFocus();
    if (m_editMdBtn) {
        m_editMdBtn->setIcon(QIcon::fromTheme(QStringLiteral("dialog-ok-apply"), QIcon::fromTheme(QStringLiteral("view-preview"))));
        m_editMdBtn->setToolTip(i18n("Render Markdown (Ctrl+Enter)"));
    }
}

void CellCardWidget::exitMarkdownEditMode()
{
    if (m_cellType != QStringLiteral("markdown") || !m_editor || !m_mdPreview) {
        return;
    }
    m_markdownEditing = false;
    m_editor->hide();
    renderMarkdownPreview();
    m_mdPreview->show();
    if (m_editMdBtn) {
        m_editMdBtn->setIcon(QIcon::fromTheme(QStringLiteral("document-edit")));
        m_editMdBtn->setToolTip(i18n("Edit Markdown (double-click)"));
    }
}

void CellCardWidget::mousePressEvent(QMouseEvent *event)
{
    Q_EMIT activated(m_index);
    QFrame::mousePressEvent(event);
}

bool CellCardWidget::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_mdPreview) {
        if (event->type() == QEvent::MouseButtonDblClick) {
            Q_EMIT activated(m_index);
            enterMarkdownEditMode();
            return true;
        }
        if (event->type() == QEvent::MouseButtonPress) {
            Q_EMIT activated(m_index);
        }
    }
    return QFrame::eventFilter(watched, event);
}

void CellCardWidget::applyTheme(const RenderPalette &pal,
                                const KSyntaxHighlighting::Theme &theme,
                                const QFont &uiFont,
                                const QFont &monoFont,
                                int zoomOffset)
{
    m_pal = pal;
    m_theme = theme;
    m_uiFont = uiFont;
    m_monoFont = monoFont;
    m_zoomOffset = zoomOffset;

    QFont scaledMono = monoFont;
    if (scaledMono.pointSizeF() > 0) {
        scaledMono.setPointSizeF(qMax(7.0, scaledMono.pointSizeF() + zoomOffset));
    }
    scaledMono.setFixedPitch(true);

    if (m_highlighter) {
        if (m_theme.isValid()) {
            m_highlighter->setTheme(m_theme);
        }
        if (m_cellType == QStringLiteral("code")) {
            m_highlighter->setDefinition(MarkdownRenderer::resolveDefinition(m_repo, m_cellLang));
        } else if (m_cellType == QStringLiteral("markdown")) {
            m_highlighter->setDefinition(MarkdownRenderer::resolveDefinition(m_repo, QStringLiteral("Markdown")));
        }
        m_highlighter->rehighlight();
    }

    if (m_editor) {
        m_editor->setFont(scaledMono);
        m_editor->setTabStopDistance(m_editor->fontMetrics().horizontalAdvance(QLatin1Char(' ')) * 4);
        const QColor edBg = m_pal.isDark ? m_pal.background.darker(122) : m_pal.codeBackground;
        QColor softBorder = m_pal.borderColor;
        softBorder.setAlpha(m_pal.isDark ? 150 : 185);
        m_editor->setStyleSheet(
            QStringLiteral(
                "QPlainTextEdit {"
                "  background-color: %1;"
                "  color: %2;"
                "  border: 1px solid %3;"
                "  border-radius: 8px;"
                "  padding: 7px 10px;"
                "}"
                "QPlainTextEdit:focus {"
                "  border: 1.5px solid %4;"
                "}")
                .arg(edBg.name(QColor::HexRgb),
                     m_pal.foreground.name(QColor::HexRgb),
                     softBorder.name(QColor::HexArgb),
                     m_pal.promptInColor.name(QColor::HexRgb))
            + slimScrollbarSheet(m_pal));
        m_editor->setPopupAppearance(m_pal, m_theme, m_uiFont, scaledMono, &m_repo);
        m_editor->updateAutoHeight();
    }

    const QString menuCss = styledMenuSheet(m_pal);
    if (m_typeBtn) {
        if (QMenu *tm = m_typeBtn->menu()) {
            tm->setStyleSheet(menuCss);
        }
        m_typeBtn->setStyleSheet(
            QStringLiteral("QToolButton { color: %1; font-size: 11px; font-weight: 500; padding: 2px 7px; border-radius: 5px; }"
                           "QToolButton::menu-indicator { image: none; }"
                           "QToolButton:hover { background-color: %2; color: %3; }")
                .arg(m_pal.quoteText.name(QColor::HexRgb),
                     m_pal.tableHeaderBackground.name(QColor::HexRgb),
                     m_pal.foreground.name(QColor::HexRgb)));
    }
    if (m_actionsBar) {
        for (QMenu *m : m_actionsBar->findChildren<QMenu *>()) {
            m->setStyleSheet(menuCss);
        }
        m_actionsBar->setStyleSheet(
            QStringLiteral("QToolButton { color: %1; font-size: 10px; border-radius: 5px; padding: 1px 4px; }"
                           "QToolButton::menu-indicator { image: none; }"
                           "QToolButton:hover { background-color: %2; color: %3; }")
                .arg(m_pal.quoteText.name(QColor::HexRgb),
                     m_pal.tableHeaderBackground.name(QColor::HexRgb),
                     m_pal.foreground.name(QColor::HexRgb)));
    }

    updateActiveStyle();
    if (m_cellType == QStringLiteral("markdown") && !m_markdownEditing) {
        renderMarkdownPreview();
    } else if (m_cellType == QStringLiteral("code")) {
        rebuildOutputs();
    }
}

void CellCardWidget::updateActiveStyle()
{
    const QColor cardBg = m_active
        ? (m_pal.isDark ? m_pal.background.lighter(109) : m_pal.background.darker(102))
        : Qt::transparent;
    const QColor hoverBg = m_pal.isDark ? m_pal.background.lighter(105) : m_pal.background.darker(101);
    const QColor accent = m_running
        ? m_pal.promptOutColor
        : (m_active ? m_pal.promptInColor : Qt::transparent);

    setStyleSheet(
        QStringLiteral(
            "QFrame#CellCard { background-color: %1; border-radius: 8px; }"
            "QFrame#CellCard:hover { background-color: %2; }")
            .arg(cardBg == Qt::transparent ? QStringLiteral("transparent") : cardBg.name(QColor::HexRgb),
                 m_active ? cardBg.name(QColor::HexRgb) : hoverBg.name(QColor::HexRgb)));

    if (m_accentBar) {
        m_accentBar->setStyleSheet(
            QStringLiteral("background-color: %1; border-radius: 2px;")
                .arg(accent == Qt::transparent ? QStringLiteral("transparent") : accent.name(QColor::HexRgb)));
    }

    const QColor okGreen = m_pal.successColor.isValid()
        ? m_pal.successColor
        : QColor(m_pal.isDark ? QStringLiteral("#A9DC76") : QStringLiteral("#2B8A3E"));
    const QColor staleAmber = m_pal.warningColor.isValid()
        ? m_pal.warningColor
        : QColor(m_pal.isDark ? QStringLiteral("#FFD866") : QStringLiteral("#B86E00"));
    const QColor infoCol = m_pal.infoColor.isValid() ? m_pal.infoColor : m_pal.promptInColor;

    if (m_runBtn) {
        QString btnIcon = QStringLiteral("▶");
        QColor btnColor = m_pal.promptInColor;
        QColor btnBorder = m_pal.borderColor;
        QString btnTip = i18n("Run cell (Ctrl+Enter)");

        switch (m_runState) {
        case RunState::Queued:
            btnIcon = QStringLiteral("◷");
            btnColor = infoCol;
            btnBorder = infoCol;
            btnTip = i18n("Queued for execution...");
            break;
        case RunState::Running:
            btnIcon = QStringLiteral("●");
            btnColor = m_pal.promptOutColor;
            btnBorder = m_pal.promptOutColor;
            btnTip = i18n("Running...");
            break;
        case RunState::Success:
            btnColor = okGreen;
            btnBorder = okGreen;
            btnTip = i18n("Executed successfully — click to re-run (Ctrl+Enter)");
            break;
        case RunState::Error:
            btnColor = m_pal.errorForeground;
            btnBorder = m_pal.errorForeground;
            btnTip = i18n("Failed with error — click to re-run (Ctrl+Enter)");
            break;
        case RunState::Stale:
            btnColor = staleAmber;
            btnBorder = staleAmber;
            btnTip = i18n("Modified since last run — click to re-run (Ctrl+Enter)");
            break;
        case RunState::Idle:
            break;
        }

        m_runBtn->setText(btnIcon);
        m_runBtn->setToolTip(btnTip);
        m_runBtn->setStyleSheet(
            QStringLiteral(
                "QPushButton {"
                "  background-color: %1;"
                "  color: %2;"
                "  border: 1.5px solid %3;"
                "  border-radius: 14px;"
                "  font-size: 11px;"
                "  font-weight: bold;"
                "}"
                "QPushButton:hover {"
                "  background-color: %4;"
                "  border-color: %2;"
                "}")
                .arg(m_pal.codeBackground.name(QColor::HexRgb),
                     btnColor.name(QColor::HexRgb),
                     btnBorder.name(QColor::HexRgb),
                     m_pal.tableHeaderBackground.name(QColor::HexRgb)));
    }

    if (m_promptLabel) {
        QString txt;
        if (m_running) {
            txt = QStringLiteral("[*]");
        } else if (m_runState == RunState::Queued) {
            txt = QStringLiteral("[•]");
        } else if (m_executionCount >= 0) {
            txt = QStringLiteral("[%1]").arg(m_executionCount);
        } else {
            txt = QStringLiteral("[ ]");
        }
        m_promptLabel->setText(txt);
        m_promptLabel->setStyleSheet(
            QStringLiteral("color: %1; font-family: monospace; font-size: 11px;")
                .arg((m_running ? m_pal.promptOutColor : m_pal.quoteText).name(QColor::HexRgb)));
    }

    if (m_execBadge) {
        auto formatDuration = [](qint64 ms) -> QString {
            if (ms < 0) {
                return {};
            }
            if (ms < 1000) {
                return QStringLiteral(" %1ms").arg(ms);
            }
            return QStringLiteral(" %1s").arg(QString::number(ms / 1000.0, 'f', 1));
        };

        switch (m_runState) {
        case RunState::Idle:
            m_execBadge->clear();
            m_execBadge->hide();
            break;
        case RunState::Queued:
            m_execBadge->setText(QStringLiteral("wait"));
            m_execBadge->setStyleSheet(QStringLiteral("color: %1; font-size: 10px;").arg(infoCol.name(QColor::HexRgb)));
            m_execBadge->show();
            break;
        case RunState::Running:
            m_execBadge->setText(QStringLiteral("···"));
            m_execBadge->setStyleSheet(QStringLiteral("color: %1; font-size: 10px; font-weight: bold;").arg(m_pal.promptOutColor.name(QColor::HexRgb)));
            m_execBadge->show();
            break;
        case RunState::Success:
            m_execBadge->setText(QStringLiteral("✓") + formatDuration(m_elapsedMs));
            m_execBadge->setStyleSheet(QStringLiteral("color: %1; font-size: 10px; font-weight: bold;").arg(okGreen.name(QColor::HexRgb)));
            m_execBadge->show();
            break;
        case RunState::Error:
            m_execBadge->setText(QStringLiteral("✗") + formatDuration(m_elapsedMs));
            m_execBadge->setStyleSheet(QStringLiteral("color: %1; font-size: 10px; font-weight: bold;").arg(m_pal.errorForeground.name(QColor::HexRgb)));
            m_execBadge->show();
            break;
        case RunState::Stale:
            m_execBadge->setText(QStringLiteral("• mod"));
            m_execBadge->setStyleSheet(QStringLiteral("color: %1; font-size: 10px;").arg(staleAmber.name(QColor::HexRgb)));
            m_execBadge->show();
            break;
        }
    }
}

void CellCardWidget::renderMarkdownPreview()
{
    if (!m_mdPreview) {
        return;
    }
    RenderOptions opts;
    opts.theme = m_theme;
    opts.fallbackPalette = QApplication::palette();
    opts.uiFont = m_uiFont;
    opts.monoFont = m_monoFont;
    opts.zoomOffset = m_zoomOffset;

    const QJsonObject attachments = m_cellObj.value(QStringLiteral("attachments")).toObject();
    for (auto it = attachments.begin(); it != attachments.end(); ++it) {
        const QJsonObject mimeObj = it.value().toObject();
        for (auto mit = mimeObj.begin(); mit != mimeObj.end(); ++mit) {
            if (!mit.key().startsWith(QStringLiteral("image/"))) {
                continue;
            }
            const QImage img = decodeMimeImage(mit.key(), mit.value());
            if (!img.isNull()) {
                m_mdPreview->document()->addResource(
                    QTextDocument::ImageResource,
                    QUrl(QStringLiteral("attachment:") + it.key()),
                    img);
                break;
            }
        }
    }

    const QString mdText = m_source.trimmed().isEmpty()
        ? QStringLiteral("*Empty Markdown cell (double-click to edit)*")
        : m_source;
    m_mdRenderer.renderInto(m_mdPreview->document(), mdText, opts);
    m_mdPreview->document()->setDocumentMargin(6.0);
    m_mdPreview->syncHeight();
}

QString CellCardWidget::collectPlainOutputText() const
{
    QStringList parts;
    for (const QJsonValue &ov : m_outputs) {
        const QJsonObject o = ov.toObject();
        const QString t = o.value(QStringLiteral("output_type")).toString();
        if (t == QStringLiteral("stream")) {
            parts << joinJsonText(o.value(QStringLiteral("text")));
        } else if (t == QStringLiteral("error")) {
            parts << QStringLiteral("%1: %2\n%3")
                         .arg(o.value(QStringLiteral("ename")).toString(),
                              o.value(QStringLiteral("evalue")).toString(),
                              joinJsonText(o.value(QStringLiteral("traceback")), QStringLiteral("\n")));
        } else if (t == QStringLiteral("execute_result") || t == QStringLiteral("display_data")) {
            const QJsonObject d = o.value(QStringLiteral("data")).toObject();
            if (d.contains(QStringLiteral("text/plain"))) {
                parts << joinJsonText(d.value(QStringLiteral("text/plain")));
            }
        }
    }
    return parts.join(QLatin1Char('\n'));
}

void CellCardWidget::rebuildOutputs()
{
    if (!m_outputContainer || !m_outputLayout) {
        return;
    }

    while (QLayoutItem *item = m_outputLayout->takeAt(0)) {
        if (QWidget *w = item->widget()) {
            w->deleteLater();
        }
        delete item;
    }

    if (m_outputs.isEmpty()) {
        m_outputContainer->hide();
        return;
    }
    m_outputContainer->show();

    // Compact output controls strip (Collapse / Copy / Clear)
    auto *outHeader = new QWidget(m_outputContainer);
    auto *ohLayout = new QHBoxLayout(outHeader);
    ohLayout->setContentsMargins(4, 0, 2, 0);
    ohLayout->setSpacing(4);

    auto makeOutBtn = [this, outHeader](const QString &text, const QString &tip) {
        auto *b = new QToolButton(outHeader);
        b->setText(text);
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setCursor(Qt::PointingHandCursor);
        b->setToolTip(tip);
        b->setStyleSheet(
            QStringLiteral("QToolButton { color: %1; font-size: 10px; padding: 1px 5px; border-radius: 3px; }"
                           "QToolButton:hover { background-color: %2; color: %3; }")
                .arg(m_pal.quoteText.name(QColor::HexRgb),
                     m_pal.tableHeaderBackground.name(QColor::HexRgb),
                     m_pal.foreground.name(QColor::HexRgb)));
        return b;
    };

    auto *toggleBtn = makeOutBtn(
        m_outputsCollapsed ? i18n("▸ Output (%1 hidden)").arg(m_outputs.size()) : i18n("▾ Output"),
        i18n("Collapse or expand cell output"));
    connect(toggleBtn, &QToolButton::clicked, this, [this]() {
        m_outputsCollapsed = !m_outputsCollapsed;
        rebuildOutputs();
    });
    ohLayout->addWidget(toggleBtn);
    ohLayout->addStretch(1);

    auto *copyBtn = makeOutBtn(i18n("Copy"), i18n("Copy output text to clipboard"));
    connect(copyBtn, &QToolButton::clicked, this, [this]() {
        if (auto *cb = QApplication::clipboard()) {
            cb->setText(collectPlainOutputText());
        }
    });
    auto *clearOutBtn = makeOutBtn(i18n("Clear"), i18n("Clear this cell's output"));
    connect(clearOutBtn, &QToolButton::clicked, this, [this]() {
        Q_EMIT clearOutputRequested(m_index);
    });
    ohLayout->addWidget(copyBtn);
    ohLayout->addWidget(clearOutBtn);
    m_outputLayout->addWidget(outHeader);

    if (m_outputsCollapsed) {
        return;
    }

    QFont outMono = m_monoFont;
    if (outMono.pointSizeF() > 0) {
        outMono.setPointSizeF(qMax(7.0, outMono.pointSizeF() + m_zoomOffset - 1.0));
    }
    outMono.setFixedPitch(true);

    auto makeOutputBox = [this](const QColor &accentColor, const QColor &bgColor) {
        auto *box = new QFrame(m_outputContainer);
        box->setObjectName(QStringLiteral("OutputBox"));
        box->setFrameShape(QFrame::NoFrame);
        box->setStyleSheet(
            QStringLiteral(
                "QFrame#OutputBox {"
                "  background-color: %1;"
                "  border: none;"
                "  border-left: 3px solid %2;"
                "  border-top-right-radius: 6px;"
                "  border-bottom-right-radius: 6px;"
                "}")
                .arg(bgColor == Qt::transparent ? QStringLiteral("transparent") : bgColor.name(QColor::HexRgb),
                     accentColor.name(QColor::HexRgb)));
        auto *l = new QVBoxLayout(box);
        l->setContentsMargins(10, 6, 8, 6);
        l->setSpacing(4);
        return box;
    };

    auto attachScrollCap = [this](QFrame *box, AutoSizedTextBrowser *tb) {
        tb->setStyleSheet(QStringLiteral("QTextBrowser { background: transparent; border: none; }") + slimScrollbarSheet(m_pal));
        auto *expandBtn = new QToolButton(box);
        expandBtn->setAutoRaise(true);
        expandBtn->setFocusPolicy(Qt::NoFocus);
        expandBtn->setCursor(Qt::PointingHandCursor);
        expandBtn->setStyleSheet(
            QStringLiteral("QToolButton { color: %1; font-size: 10px; padding: 2px 6px; border-radius: 3px; }"
                           "QToolButton:hover { background-color: %2; }")
                .arg(m_pal.linkColor.name(QColor::HexRgb),
                     m_pal.tableHeaderBackground.name(QColor::HexRgb)));
        expandBtn->hide();
        QObject::connect(expandBtn, &QToolButton::clicked, tb, [tb]() {
            tb->setExpanded(!tb->isExpanded());
        });
        tb->setMaxAutoHeight(kDefaultOutputMaxHeight);
        tb->setExpandButton(expandBtn);
        box->layout()->addWidget(expandBtn);
    };

    auto makeOutputTextBrowser = [&outMono, &attachScrollCap](QFrame *box, const QString &html) {
        auto *tb = new AutoSizedTextBrowser(box);
        tb->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        tb->document()->setDefaultFont(outMono);
        tb->document()->setDocumentMargin(2.0);
        tb->setHtml(html);
        box->layout()->addWidget(tb);
        attachScrollCap(box, tb);
        QObject::connect(tb, &QTextBrowser::anchorClicked, tb, [](const QUrl &url) {
            if (url.isValid() && !url.scheme().isEmpty()) {
                QDesktopServices::openUrl(url);
            }
        });
        return tb;
    };

    for (const QJsonValue &ov : m_outputs) {
        const QJsonObject outObj = ov.toObject();
        const QString outType = outObj.value(QStringLiteral("output_type")).toString();

        if (outType == QStringLiteral("stream")) {
            const bool isErr = (outObj.value(QStringLiteral("name")).toString() == QStringLiteral("stderr"));
            const QString raw = joinJsonText(outObj.value(QStringLiteral("text")));
            auto *box = makeOutputBox(isErr ? m_pal.errorForeground : m_pal.borderColor,
                                      isErr ? m_pal.stderrBackground : Qt::transparent);
            makeOutputTextBrowser(box, ansiToHtml(raw, isErr ? m_pal.stderrForeground : m_pal.foreground, m_pal));
            m_outputLayout->addWidget(box);
        } else if (outType == QStringLiteral("error")) {
            const QString ename = outObj.value(QStringLiteral("ename")).toString();
            const QString evalue = outObj.value(QStringLiteral("evalue")).toString();
            const QString tb = joinJsonText(outObj.value(QStringLiteral("traceback")), QStringLiteral("\n"));
            QString full = QStringLiteral("%1: %2").arg(ename, evalue);
            if (!tb.isEmpty()) {
                full.append(QLatin1Char('\n') + tb);
            }
            auto *box = makeOutputBox(m_pal.errorForeground, m_pal.errorBackground);
            makeOutputTextBrowser(box, ansiToHtml(full, m_pal.errorForeground, m_pal));
            m_outputLayout->addWidget(box);
        } else if (outType == QStringLiteral("execute_result") || outType == QStringLiteral("display_data")) {
            const QJsonObject data = outObj.value(QStringLiteral("data")).toObject();
            auto *box = makeOutputBox(m_pal.promptOutColor, Qt::transparent);

            bool rendered = false;
            static const QStringList imgMimes = {
                QStringLiteral("image/png"),
                QStringLiteral("image/jpeg"),
                QStringLiteral("image/webp"),
                QStringLiteral("image/gif"),
                QStringLiteral("image/svg+xml"),
            };
            for (const QString &mime : imgMimes) {
                if (!data.contains(mime)) {
                    continue;
                }
                const QImage img = decodeMimeImage(mime, data.value(mime));
                if (!img.isNull()) {
                    box->layout()->addWidget(new ResponsiveImageLabel(img, mime, box));
                    rendered = true;
                    break;
                }
            }

            if (!rendered && data.contains(QStringLiteral("text/html"))) {
                const QString html = joinJsonText(data.value(QStringLiteral("text/html")));
                if (!html.trimmed().isEmpty()) {
                    auto *tb = new AutoSizedTextBrowser(box);
                    tb->document()->setDefaultFont(m_uiFont);
                    tb->setHtml(sanitizeOutputHtml(html, m_pal));
                    MarkdownRenderer::styleTablesRecursive(tb->document(), m_pal);
                    tb->setAllowHorizontalExpansion(true);
                    box->layout()->addWidget(tb);
                    attachScrollCap(box, tb);
                    rendered = true;
                }
            }

            if (!rendered && data.contains(QStringLiteral("text/markdown"))) {
                const QString md = joinJsonText(data.value(QStringLiteral("text/markdown")));
                auto *tb = new AutoSizedTextBrowser(box);
                RenderOptions ro;
                ro.theme = m_theme;
                ro.fallbackPalette = QApplication::palette();
                ro.uiFont = m_uiFont;
                ro.monoFont = m_monoFont;
                ro.zoomOffset = m_zoomOffset;
                m_mdRenderer.renderInto(tb->document(), md, ro);
                box->layout()->addWidget(tb);
                attachScrollCap(box, tb);
                rendered = true;
            }

            if (!rendered && data.contains(QStringLiteral("text/latex"))) {
                const QString tex = joinJsonText(data.value(QStringLiteral("text/latex")));
                if (!tex.trimmed().isEmpty()) {
                    makeOutputTextBrowser(
                        box,
                        QStringLiteral("<div style=\"color:%1;font-style:italic;\">%2</div>")
                            .arg(m_pal.headingAccent.name(QColor::HexRgb), tex.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br/>"))));
                    rendered = true;
                }
            }

            if (!rendered && data.contains(QStringLiteral("text/plain"))) {
                const QString plain = joinJsonText(data.value(QStringLiteral("text/plain")));
                makeOutputTextBrowser(box, ansiToHtml(plain, m_pal.foreground, m_pal));
                rendered = true;
            }

            if (rendered) {
                m_outputLayout->addWidget(box);
            } else {
                box->deleteLater();
            }
        }
    }
}

} // namespace KateNotebook
