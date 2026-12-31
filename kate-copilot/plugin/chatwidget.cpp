#include "chatwidget.h"

#include "agentreview.h"
#include "chatrenderer.h"
#include "copilotclient.h"
#include "copilotplugin.h"
#include "inlineeditwidget.h"

#include <KTextEditor/Document>
#include <KTextEditor/Editor>
#include <KTextEditor/MainWindow>
#include <KTextEditor/View>
#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStyledItemDelegate>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextTable>
#include <QToolButton>
#include <QUrlQuery>
#include <QVBoxLayout>

namespace
{

enum SessionRoles {
    RoleSessionId = Qt::UserRole + 1,
    RoleSessionTitle,
    RoleSessionSummary,
    RoleSessionFiles,
    RoleSessionSubtitle,
    RoleSessionWorkspace,
    RoleSessionAdded,
    RoleSessionRemoved,
    RoleSessionActive,
};

class SessionItemDelegate : public QStyledItemDelegate
{
public:
    explicit SessionItemDelegate(QObject *parent = nullptr)
        : QStyledItemDelegate(parent)
    {
    }

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        Q_UNUSED(option);
        const bool hasSummary = !index.data(RoleSessionSummary).toString().isEmpty();
        const bool hasFiles = !index.data(RoleSessionFiles).toStringList().isEmpty();
        int h = 48;
        if (hasSummary) {
            h += 30;
        }
        if (hasFiles) {
            h += 21;
        }
        return QSize(190, h);
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);

        const auto ep = KateCopilotUI::EditorPalette::fromEditor(option.palette);
        const QRect r = option.rect.adjusted(4, 3, -4, -3);
        const bool isActive = index.data(RoleSessionActive).toBool();
        const bool isHovered = option.state.testFlag(QStyle::State_MouseOver);

        if (isActive) {
            painter->setPen(QPen(ep.accentBorder, 1.0));
            painter->setBrush(ep.accentSoftBg);
            painter->drawRoundedRect(r, 7, 7);

            const QRect bar(r.left() + 1, r.top() + 8, 3, r.height() - 16);
            painter->setPen(Qt::NoPen);
            painter->setBrush(ep.accent);
            painter->drawRoundedRect(bar, 1.5, 1.5);
        } else if (isHovered) {
            painter->setPen(QPen(ep.border, 1.0));
            painter->setBrush(ep.cardBg);
            painter->drawRoundedRect(r, 7, 7);
        } else {
            // Subtle separator hairline between cards
            painter->setPen(QPen(ep.border, 0.6));
            painter->drawLine(r.left() + 8, r.bottom() + 2, r.right() - 8, r.bottom() + 2);
        }

        const QString title = index.data(RoleSessionTitle).toString();
        const QString summary = index.data(RoleSessionSummary).toString();
        const QStringList files = index.data(RoleSessionFiles).toStringList();
        const QString subtitle = index.data(RoleSessionSubtitle).toString();
        const QString wsTag = index.data(RoleSessionWorkspace).toString();
        const int totalAdded = index.data(RoleSessionAdded).toInt();
        const int totalRemoved = index.data(RoleSessionRemoved).toInt();

        const int padLeft = r.left() + 11;
        const int padRight = r.right() - 8;
        const int availW = qMax(24, padRight - padLeft);
        int y = r.top() + 6;

        // 1. Title line
        QFont titleFont = option.font;
        titleFont.setPixelSize(12);
        titleFont.setWeight(isActive ? QFont::DemiBold : QFont::Medium);
        painter->setFont(titleFont);
        painter->setPen(isActive ? ep.accentText : ep.editorFg);
        const QFontMetrics titleFm(titleFont);
        painter->drawText(QRect(padLeft, y, availW, 17), Qt::AlignLeft | Qt::AlignVCenter,
                          titleFm.elidedText(title, Qt::ElideRight, availW));
        y += 19;

        // 2. Concise 2-line summary excerpt (full 50-word excerpt in tooltip)
        if (!summary.isEmpty()) {
            QFont sumFont = option.font;
            sumFont.setPixelSize(10);
            painter->setFont(sumFont);
            const QFontMetrics sumFm(sumFont);
            const QColor sumColor = KateCopilotUI::blendColors(ep.editorFg, ep.mutedFg, 0.55);
            painter->setPen(sumColor);

            // Split cleanly into at most 2 visual lines with ellipsis on line 2
            QString line1;
            QString rest;
            const QStringList words = summary.split(QLatin1Char(' '), Qt::SkipEmptyParts);
            int wi = 0;
            while (wi < words.size()) {
                const QString cand = line1.isEmpty() ? words.at(wi) : (line1 + QLatin1Char(' ') + words.at(wi));
                if (!line1.isEmpty() && sumFm.horizontalAdvance(cand) > availW) {
                    break;
                }
                line1 = cand;
                ++wi;
            }
            if (wi < words.size()) {
                rest = words.mid(wi).join(QLatin1Char(' '));
            }

            painter->drawText(QRect(padLeft, y, availW, 14), Qt::AlignLeft | Qt::AlignVCenter,
                              sumFm.elidedText(line1, Qt::ElideRight, availW));
            if (!rest.isEmpty()) {
                painter->drawText(QRect(padLeft, y + 13, availW, 14), Qt::AlignLeft | Qt::AlignVCenter,
                                  sumFm.elidedText(rest, Qt::ElideRight, availW));
            }
            y += 29;
        }

        // 3. Consulted files chips row
        if (!files.isEmpty()) {
            QFont chipFont = option.font;
            chipFont.setPixelSize(9);
            painter->setFont(chipFont);
            const QFontMetrics chipFm(chipFont);

            int cx = padLeft;
            int shownFiles = 0;
            for (int fi = 0; fi < files.size(); ++fi) {
                const QString fname = chipFm.elidedText(files.at(fi), Qt::ElideMiddle, 92);
                const int chipW = chipFm.horizontalAdvance(fname) + 12;
                const int remaining = files.size() - fi;
                const int moreReserve = (remaining > 1) ? 26 : 0;
                if (shownFiles > 0 && cx + chipW + moreReserve > padRight) {
                    const QString moreTxt = QStringLiteral("+%1").arg(remaining);
                    const int moreW = chipFm.horizontalAdvance(moreTxt) + 10;
                    const QRect mr(cx, y + 1, moreW, 15);
                    painter->setPen(Qt::NoPen);
                    painter->setBrush(ep.border);
                    painter->drawRoundedRect(mr, 4, 4);
                    painter->setPen(ep.mutedFg);
                    painter->drawText(mr, Qt::AlignCenter, moreTxt);
                    break;
                }
                const int drawW = qMin(chipW, padRight - cx);
                if (drawW < 18) {
                    break;
                }
                const QRect cr(cx, y + 1, drawW, 15);
                painter->setPen(Qt::NoPen);
                painter->setBrush(ep.inlineCodeBg);
                painter->drawRoundedRect(cr, 4, 4);
                painter->setPen(ep.inlineCodeFg);
                painter->drawText(cr.adjusted(5, 0, -5, 0), Qt::AlignCenter, fname);
                cx += drawW + 4;
                ++shownFiles;
            }
            y += 20;
        }

        // 4. Bottom metadata row: relative time + msg count on left, optional +N -M diff badge & repo pill on right
        QFont subFont = option.font;
        subFont.setPixelSize(10);
        painter->setFont(subFont);
        const QFontMetrics subFm(subFont);

        int subRight = padRight;
        if (!wsTag.isEmpty()) {
            const QString elidedWs = subFm.elidedText(wsTag, Qt::ElideRight, 76);
            const int pillW = subFm.horizontalAdvance(elidedWs) + 10;
            if (subRight - pillW - 8 > padLeft + 44) {
                const QRect pillRect(subRight - pillW, r.bottom() - 19, pillW, 15);
                painter->setPen(Qt::NoPen);
                painter->setBrush(ep.inlineCodeBg);
                painter->drawRoundedRect(pillRect, 4, 4);
                painter->setPen(ep.inlineCodeFg);
                painter->drawText(pillRect, Qt::AlignCenter, elidedWs);
                subRight = pillRect.left() - 5;
            }
        }

        if (totalAdded > 0 || totalRemoved > 0) {
            QFont statFont = option.font;
            statFont.setPixelSize(10);
            statFont.setWeight(QFont::Bold);
            const QFontMetrics statFm(statFont);
            const QString addStr = QStringLiteral("+%1").arg(totalAdded);
            const QString remStr = QStringLiteral("-%1").arg(totalRemoved);
            const int addW = statFm.horizontalAdvance(addStr);
            const int remW = statFm.horizontalAdvance(remStr);
            const int gap = 4;
            const int pillW = addW + gap + remW + 10;
            if (subRight - pillW - 6 > padLeft + 38) {
                const QRect statRect(subRight - pillW, r.bottom() - 19, pillW, 15);
                painter->setPen(QPen(ep.border, 0.8));
                painter->setBrush(ep.inputBg);
                painter->drawRoundedRect(statRect, 4, 4);
                painter->setFont(statFont);
                painter->setPen(ep.successFg);
                painter->drawText(QRect(statRect.left() + 5, statRect.top(), addW, statRect.height()),
                                  Qt::AlignLeft | Qt::AlignVCenter, addStr);
                painter->setPen(ep.errorFg);
                painter->drawText(QRect(statRect.left() + 5 + addW + gap, statRect.top(), remW, statRect.height()),
                                  Qt::AlignLeft | Qt::AlignVCenter, remStr);
                painter->setFont(subFont);
                subRight = statRect.left() - 6;
            }
        }

        painter->setPen(ep.mutedFg);
        const QRect subRect(padLeft, r.bottom() - 20, qMax(20, subRight - padLeft), 16);
        painter->drawText(subRect, Qt::AlignLeft | Qt::AlignVCenter,
                          subFm.elidedText(subtitle, Qt::ElideRight, subRect.width()));

        painter->restore();
    }
};

QPair<int, int> effectiveOneBasedLines(const KTextEditor::Range &range)
{
    const int startLine = range.start().line() + 1;
    int endLine = range.end().line() + 1;
    if (range.end().column() == 0 && range.end().line() > range.start().line()) {
        endLine = range.end().line();
    }
    return {startLine, qMax(startLine, endLine)};
}

class ChipFlowLayout final : public QLayout
{
public:
    explicit ChipFlowLayout(QWidget *parent = nullptr, int hSpacing = 4, int vSpacing = 4)
        : QLayout(parent)
        , m_hSpace(hSpacing)
        , m_vSpace(vSpacing)
    {
        setContentsMargins(0, 0, 0, 0);
    }

    ~ChipFlowLayout() override
    {
        while (QLayoutItem *item = takeAt(0)) {
            delete item;
        }
    }

    void addItem(QLayoutItem *item) override { m_items.append(item); }
    int count() const override { return m_items.size(); }
    QLayoutItem *itemAt(int index) const override { return m_items.value(index); }
    QLayoutItem *takeAt(int index) override
    {
        if (index >= 0 && index < m_items.size()) {
            return m_items.takeAt(index);
        }
        return nullptr;
    }

    Qt::Orientations expandingDirections() const override { return {}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override { return doLayout(QRect(0, 0, width, 0), true); }

    QSize sizeHint() const override { return minimumSize(); }
    QSize minimumSize() const override
    {
        QSize size;
        for (const QLayoutItem *item : m_items) {
            size = size.expandedTo(item->minimumSize());
        }
        const QMargins m = contentsMargins();
        size += QSize(m.left() + m.right(), m.top() + m.bottom());
        return size;
    }

    void setGeometry(const QRect &rect) override
    {
        QLayout::setGeometry(rect);
        doLayout(rect, false);
    }

private:
    int doLayout(const QRect &rect, bool testOnly) const
    {
        const QMargins m = contentsMargins();
        const QRect effective = rect.adjusted(m.left(), m.top(), -m.right(), -m.bottom());
        int x = effective.x();
        int y = effective.y();
        int lineHeight = 0;

        for (QLayoutItem *item : m_items) {
            const QSize sz = item->sizeHint();
            int nextX = x + sz.width() + m_hSpace;
            if (nextX - m_hSpace > effective.right() + 1 && lineHeight > 0) {
                x = effective.x();
                y += lineHeight + m_vSpace;
                nextX = x + sz.width() + m_hSpace;
                lineHeight = 0;
            }
            if (!testOnly) {
                item->setGeometry(QRect(QPoint(x, y), sz));
            }
            x = nextX;
            lineHeight = qMax(lineHeight, sz.height());
        }
        return y + lineHeight - rect.y() + m.bottom();
    }

    QList<QLayoutItem *> m_items;
    int m_hSpace = 4;
    int m_vSpace = 4;
};

QString languageFromExtension(const QString &filePath)
{
    const QString ext = QFileInfo(filePath).suffix().toLower();
    if (ext == QStringLiteral("py")) {
        return QStringLiteral("Python");
    }
    if (ext == QStringLiteral("rs")) {
        return QStringLiteral("Rust");
    }
    if (ext == QStringLiteral("ts") || ext == QStringLiteral("tsx")) {
        return QStringLiteral("TypeScript");
    }
    if (ext == QStringLiteral("js") || ext == QStringLiteral("jsx")) {
        return QStringLiteral("JavaScript");
    }
    if (ext == QStringLiteral("cpp") || ext == QStringLiteral("h") || ext == QStringLiteral("hpp") || ext == QStringLiteral("cc")) {
        return QStringLiteral("C++");
    }
    if (ext == QStringLiteral("md")) {
        return QStringLiteral("Markdown");
    }
    if (ext == QStringLiteral("json")) {
        return QStringLiteral("JSON");
    }
    if (ext == QStringLiteral("yml") || ext == QStringLiteral("yaml")) {
        return QStringLiteral("YAML");
    }
    if (ext == QStringLiteral("toml")) {
        return QStringLiteral("TOML");
    }
    return ext;
}
}

ChatInputEdit::ChatInputEdit(QWidget *parent)
    : QPlainTextEdit(parent)
{
    setPlaceholderText(QStringLiteral("Ask Kate Copilot anything… (Enter to send, Shift+Enter for newline)"));
    setMaximumHeight(96);
    setMinimumHeight(54);
}

void ChatInputEdit::keyPressEvent(QKeyEvent *event)
{
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && !(event->modifiers() & Qt::ShiftModifier)) {
        event->accept();
        Q_EMIT submitRequested();
        return;
    }
    QPlainTextEdit::keyPressEvent(event);
}

ChatWidget::ChatWidget(KateCopilotPlugin *plugin,
                       KTextEditor::MainWindow *mainWindow,
                       CopilotClient *client,
                       QWidget *parent)
    : QWidget(parent)
    , m_plugin(plugin)
    , m_mainWindow(mainWindow)
    , m_client(client)
{
    setObjectName(QStringLiteral("kateCopilotChatWidget"));
    setAutoFillBackground(true);

    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(8, 8, 8, 8);
    rootLayout->setSpacing(6);

    // Header row: sessions toggle + status + provider/model + new/full-page/settings
    auto *headerRow = new QHBoxLayout();
    headerRow->setSpacing(4);

    m_sessionsBtn = new QToolButton(this);
    m_sessionsBtn->setIcon(QIcon::fromTheme(QStringLiteral("view-history"), QIcon::fromTheme(QStringLiteral("sidebar-expand-left"))));
    m_sessionsBtn->setText(QStringLiteral("Sessions"));
    m_sessionsBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_sessionsBtn->setIconSize(QSize(14, 14));
    m_sessionsBtn->setCheckable(true);
    m_sessionsBtn->setChecked(false);
    m_sessionsBtn->setToolTip(QStringLiteral("Show or hide saved chat sessions for this repository"));
    connect(m_sessionsBtn, &QToolButton::toggled, this, &ChatWidget::onToggleSessionsPanel);
    headerRow->addWidget(m_sessionsBtn);

    m_statusLabel = new QLabel(QStringLiteral("●"), this);
    m_statusLabel->setToolTip(QStringLiteral("Local backend status"));
    headerRow->addWidget(m_statusLabel);

    m_providerCombo = new QComboBox(this);
    m_providerCombo->addItem(QStringLiteral("GitHub Copilot"), QStringLiteral("github-copilot"));
    m_providerCombo->addItem(QStringLiteral("Ollama"), QStringLiteral("ollama"));
    m_providerCombo->addItem(QStringLiteral("OpenAI"), QStringLiteral("openai"));
    m_providerCombo->addItem(QStringLiteral("Gemini"), QStringLiteral("gemini"));
    m_providerCombo->addItem(QStringLiteral("Claude"), QStringLiteral("anthropic"));
    m_providerCombo->setToolTip(QStringLiteral("Quickly switch Chat provider"));
    connect(m_providerCombo, &QComboBox::currentIndexChanged, this, &ChatWidget::onQuickProviderChanged);
    headerRow->addWidget(m_providerCombo);

    m_modelCombo = new QComboBox(this);
    m_modelCombo->setEditable(true);
    m_modelCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_modelCombo->setMinimumContentsLength(8);
    m_modelCombo->setToolTip(QStringLiteral("Chat model (same as VS Code)"));
    connect(m_modelCombo, &QComboBox::textActivated, this, &ChatWidget::onQuickModelChanged);
    if (m_modelCombo->lineEdit()) {
        connect(m_modelCombo->lineEdit(), &QLineEdit::editingFinished, this, [this]() {
            onQuickModelChanged(m_modelCombo->currentText());
        });
    }
    headerRow->addWidget(m_modelCombo, 1);

    m_fullPageBtn = new QToolButton(this);
    m_fullPageBtn->setIcon(QIcon::fromTheme(QStringLiteral("view-fullscreen")));
    m_fullPageBtn->setToolTip(QStringLiteral("Open Kate Copilot in a full-page tab (Ctrl+Alt+Shift+K)"));
    connect(m_fullPageBtn, &QToolButton::clicked, this, &ChatWidget::fullPageToggleRequested);
    headerRow->addWidget(m_fullPageBtn);

    auto *settingsBtn = new QToolButton(this);
    settingsBtn->setIcon(QIcon::fromTheme(QStringLiteral("configure")));
    settingsBtn->setToolTip(QStringLiteral("Configure Kate Copilot"));
    connect(settingsBtn, &QToolButton::clicked, this, &ChatWidget::onOpenSettings);
    headerRow->addWidget(settingsBtn);

    rootLayout->addLayout(headerRow);

    // Body splitter: Left = collapsible Sessions sidebar, Right = active chat pane
    m_bodySplitter = new QSplitter(Qt::Horizontal, this);
    m_bodySplitter->setObjectName(QStringLiteral("copilotBodySplitter"));
    m_bodySplitter->setChildrenCollapsible(false);
    m_bodySplitter->setHandleWidth(5);

    // --- Left Pane: Local Chat Sessions ---
    m_sessionsPanel = new QFrame(m_bodySplitter);
    m_sessionsPanel->setObjectName(QStringLiteral("copilotSessionsPanel"));
    m_sessionsPanel->setMinimumWidth(185);
    m_sessionsPanel->setMaximumWidth(340);
    auto *sessLayout = new QVBoxLayout(m_sessionsPanel);
    sessLayout->setContentsMargins(7, 8, 7, 7);
    sessLayout->setSpacing(6);

    auto *sessHeader = new QHBoxLayout();
    sessHeader->setSpacing(4);
    m_sessionsHeadingLabel = new QLabel(QStringLiteral("SESSIONS"), m_sessionsPanel);
    m_sessionsHeadingLabel->setObjectName(QStringLiteral("copilotSessionsHeading"));
    sessHeader->addWidget(m_sessionsHeadingLabel, 1);

    m_allReposBtn = new QToolButton(m_sessionsPanel);
    m_allReposBtn->setText(QStringLiteral("All"));
    m_allReposBtn->setCheckable(true);
    m_allReposBtn->setChecked(false);
    m_allReposBtn->setToolTip(QStringLiteral("Show sessions from all repositories (off = current repository only)"));
    connect(m_allReposBtn, &QToolButton::toggled, this, [this](bool checked) {
        m_showAllReposSessions = checked;
        refreshSessionsList();
    });
    sessHeader->addWidget(m_allReposBtn);

    auto *sessNewBtn = new QPushButton(QStringLiteral("+ New"), m_sessionsPanel);
    sessNewBtn->setObjectName(QStringLiteral("copilotQuickChip"));
    sessNewBtn->setToolTip(QStringLiteral("Start a new chat session"));
    connect(sessNewBtn, &QPushButton::clicked, this, &ChatWidget::onNewSession);
    sessHeader->addWidget(sessNewBtn);
    sessLayout->addLayout(sessHeader);

    m_sessionFilterEdit = new QLineEdit(m_sessionsPanel);
    m_sessionFilterEdit->setObjectName(QStringLiteral("copilotSessionFilter"));
    m_sessionFilterEdit->setPlaceholderText(QStringLiteral("Filter sessions…"));
    m_sessionFilterEdit->setClearButtonEnabled(true);
    connect(m_sessionFilterEdit, &QLineEdit::textChanged, this, &ChatWidget::refreshSessionsList);
    sessLayout->addWidget(m_sessionFilterEdit);

    m_sessionsList = new QListWidget(m_sessionsPanel);
    m_sessionsList->setObjectName(QStringLiteral("copilotSessionsList"));
    m_sessionsList->setFrameShape(QFrame::NoFrame);
    m_sessionsList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_sessionsList->setMouseTracking(true);
    m_sessionsList->setContextMenuPolicy(Qt::CustomContextMenu);
    m_sessionsList->setItemDelegate(new SessionItemDelegate(m_sessionsList));
    connect(m_sessionsList, &QListWidget::itemClicked, this, &ChatWidget::onSessionItemClicked);
    connect(m_sessionsList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
        if (item) {
            onRenameSession(item->data(RoleSessionId).toString());
        }
    });
    connect(m_sessionsList, &QWidget::customContextMenuRequested, this, &ChatWidget::onSessionContextMenu);
    sessLayout->addWidget(m_sessionsList, 1);

    m_sessionsEmptyLabel = new QLabel(QStringLiteral("Open a repository or folder to see its sessions."), m_sessionsPanel);
    m_sessionsEmptyLabel->setObjectName(QStringLiteral("copilotSessionsHint"));
    m_sessionsEmptyLabel->setAlignment(Qt::AlignCenter);
    m_sessionsEmptyLabel->setWordWrap(true);
    m_sessionsEmptyLabel->setContentsMargins(12, 24, 12, 24);
    m_sessionsEmptyLabel->setVisible(false);
    sessLayout->addWidget(m_sessionsEmptyLabel, 1);

    auto *sessFooter = new QHBoxLayout();
    sessFooter->setSpacing(4);
    auto *localHint = new QLabel(QStringLiteral("Saved locally"), m_sessionsPanel);
    localHint->setObjectName(QStringLiteral("copilotSessionsHint"));
    sessFooter->addWidget(localHint, 1);

    auto *renameCurBtn = new QToolButton(m_sessionsPanel);
    renameCurBtn->setIcon(QIcon::fromTheme(QStringLiteral("edit-rename")));
    renameCurBtn->setIconSize(QSize(13, 13));
    renameCurBtn->setToolTip(QStringLiteral("Rename current session"));
    connect(renameCurBtn, &QToolButton::clicked, this, [this]() {
        if (!m_currentSessionId.isEmpty()) {
            onRenameSession(m_currentSessionId);
        }
    });
    sessFooter->addWidget(renameCurBtn);

    auto *delCurBtn = new QToolButton(m_sessionsPanel);
    delCurBtn->setIcon(QIcon::fromTheme(QStringLiteral("edit-delete")));
    delCurBtn->setIconSize(QSize(13, 13));
    delCurBtn->setToolTip(QStringLiteral("Delete current session"));
    connect(delCurBtn, &QToolButton::clicked, this, [this]() {
        if (!m_currentSessionId.isEmpty()) {
            onDeleteSession(m_currentSessionId);
        }
    });
    sessFooter->addWidget(delCurBtn);
    sessLayout->addLayout(sessFooter);

    m_sessionsPanel->setVisible(false);

    // --- Right Pane: Active Chat ---
    m_chatPane = new QWidget(m_bodySplitter);
    m_chatPaneLayout = new QVBoxLayout(m_chatPane);
    m_chatPaneLayout->setContentsMargins(0, 0, 0, 0);
    m_chatPaneLayout->setSpacing(6);

    // Quick actions + current session title badge
    auto *quickRow = new QHBoxLayout();
    quickRow->setSpacing(5);
    auto *explainBtn = new QPushButton(QStringLiteral("Explain"), m_chatPane);
    explainBtn->setObjectName(QStringLiteral("copilotQuickChip"));
    explainBtn->setToolTip(QStringLiteral("Explain the current selection or file"));
    connect(explainBtn, &QPushButton::clicked, this, &ChatWidget::onExplainSelection);

    auto *fixBtn = new QPushButton(QStringLiteral("Improve / Fix"), m_chatPane);
    fixBtn->setObjectName(QStringLiteral("copilotQuickChip"));
    fixBtn->setToolTip(QStringLiteral("Find bugs or improve the current selection"));
    connect(fixBtn, &QPushButton::clicked, this, &ChatWidget::onRefactorSelection);

    auto *inlineBtn = new QPushButton(QIcon(QStringLiteral(":/icons/kate-copilot-inline.svg")), QStringLiteral("Inline Edit"), m_chatPane);
    inlineBtn->setObjectName(QStringLiteral("copilotQuickChip"));
    inlineBtn->setToolTip(QStringLiteral("Edit the selection or generate code in the editor (Ctrl+Alt+I)"));
    connect(inlineBtn, &QPushButton::clicked, this, &ChatWidget::inlineEditRequested);

    quickRow->addWidget(explainBtn);
    quickRow->addWidget(fixBtn);
    quickRow->addWidget(inlineBtn);
    quickRow->addStretch();

    m_sessionTitleLabel = new QLabel(m_chatPane);
    m_sessionTitleLabel->setObjectName(QStringLiteral("copilotSessionTitleBadge"));
    m_sessionTitleLabel->setVisible(false);
    quickRow->addWidget(m_sessionTitleLabel);

    auto *newChatBtn = new QPushButton(
        QIcon::fromTheme(QStringLiteral("list-add"), QIcon::fromTheme(QStringLiteral("document-new"))),
        QStringLiteral("New Chat"),
        m_chatPane);
    newChatBtn->setObjectName(QStringLiteral("copilotNewChatChip"));
    newChatBtn->setIconSize(QSize(13, 13));
    newChatBtn->setToolTip(QStringLiteral("Start a fresh chat session (saves current conversation)"));
    connect(newChatBtn, &QPushButton::clicked, this, &ChatWidget::onNewSession);
    quickRow->addWidget(newChatBtn);
    m_chatPaneLayout->addLayout(quickRow);

    // Chat transcript
    m_transcript = new QTextBrowser(m_chatPane);
    m_transcript->setObjectName(QStringLiteral("copilotTranscript"));
    m_transcript->setOpenLinks(false);
    m_transcript->setOpenExternalLinks(false);
    m_transcript->setReadOnly(true);
    m_transcript->setFrameShape(QFrame::NoFrame);
    m_transcript->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    connect(m_transcript, &QTextBrowser::anchorClicked, this, &ChatWidget::onAnchorClicked);
    registerTranscriptIcons();
    m_chatPaneLayout->addWidget(m_transcript, 1);

    // VS Code Copilot Edits-style Pending Agent Changes review strip (Keep All / Undo All / per-file Diff · Keep · Undo)
    m_agentReview = new AgentReviewManager(m_mainWindow, this);
    connect(m_agentReview, &AgentReviewManager::pendingEditsChanged, this, &ChatWidget::refreshAgentReviewStrip);

    m_agentReviewStrip = new QFrame(m_chatPane);
    m_agentReviewStrip->setObjectName(QStringLiteral("copilotAgentReviewStrip"));
    m_agentReviewLayout = new QVBoxLayout(m_agentReviewStrip);
    m_agentReviewLayout->setContentsMargins(8, 6, 8, 6);
    m_agentReviewLayout->setSpacing(4);
    m_agentReviewStrip->setVisible(false);
    m_chatPaneLayout->addWidget(m_agentReviewStrip);

    // VS Code-style unified composer (context chips + input + agent/send bar)
    m_composerFrame = new QFrame(m_chatPane);
    m_composerFrame->setObjectName(QStringLiteral("copilotComposer"));
    auto *composerLayout = new QVBoxLayout(m_composerFrame);
    composerLayout->setContentsMargins(7, 6, 7, 6);
    composerLayout->setSpacing(5);

    m_contextBar = new QWidget(m_composerFrame);
    m_contextBar->setObjectName(QStringLiteral("copilotContextBar"));
    new ChipFlowLayout(m_contextBar, 4, 4);
    composerLayout->addWidget(m_contextBar);

    m_input = new ChatInputEdit(m_composerFrame);
    m_input->setObjectName(QStringLiteral("copilotInput"));
    m_input->setFrameShape(QFrame::NoFrame);
    connect(m_input, &ChatInputEdit::submitRequested, this, &ChatWidget::onSendOrStop);
    composerLayout->addWidget(m_input);

    auto *bottomRow = new QHBoxLayout();
    bottomRow->setContentsMargins(0, 2, 0, 0);
    bottomRow->setSpacing(6);

    m_chkAgentWrite = new QCheckBox(QStringLiteral("Agent (edit)"), m_composerFrame);
    m_chkAgentWrite->setChecked(true);
    m_chkAgentWrite->setToolTip(
        QStringLiteral("Allow the model to edit project files with live VS Code-style in-editor diff highlights and Keep / Undo review.\n"
                       "Disabled: proposes code in chat with a [✓ Apply] button and diff preview."));
    bottomRow->addWidget(m_chkAgentWrite);

    m_reasoningCombo = new QComboBox(m_composerFrame);
    m_reasoningCombo->addItem(QStringLiteral("Reasoning: Auto"), QString());
    m_reasoningCombo->addItem(QStringLiteral("Reasoning: Off"), QStringLiteral("none"));
    m_reasoningCombo->addItem(QStringLiteral("Reasoning: Low"), QStringLiteral("low"));
    m_reasoningCombo->addItem(QStringLiteral("Reasoning: Medium"), QStringLiteral("medium"));
    m_reasoningCombo->addItem(QStringLiteral("Reasoning: High"), QStringLiteral("high"));
    m_reasoningCombo->setToolTip(
        QStringLiteral("Reasoning level (reasoning_effort) for thinking models (llama-server, OpenAI, Ollama)"));
    connect(m_reasoningCombo, &QComboBox::currentIndexChanged, this, &ChatWidget::onQuickReasoningChanged);
    bottomRow->addWidget(m_reasoningCombo);

    bottomRow->addStretch();
    m_sendBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("document-send")), QStringLiteral("Send"), m_composerFrame);
    m_sendBtn->setObjectName(QStringLiteral("copilotSendBtn"));
    connect(m_sendBtn, &QPushButton::clicked, this, &ChatWidget::onSendOrStop);
    bottomRow->addWidget(m_sendBtn);
    composerLayout->addLayout(bottomRow);

    m_chatPaneLayout->addWidget(m_composerFrame);

    // Slim footer: live free context window bar + counter
    auto *footerRow = new QHBoxLayout();
    footerRow->setContentsMargins(3, 0, 3, 0);
    footerRow->setSpacing(6);

    m_contextFooterLabel = new QLabel(QStringLiteral("Context: calculating…"), m_chatPane);
    m_contextFooterLabel->setObjectName(QStringLiteral("copilotContextFooterLabel"));
    footerRow->addWidget(m_contextFooterLabel, 1);

    m_contextProgress = new QProgressBar(m_chatPane);
    m_contextProgress->setObjectName(QStringLiteral("copilotContextProgress"));
    m_contextProgress->setRange(0, 1000);
    m_contextProgress->setValue(0);
    m_contextProgress->setTextVisible(false);
    m_contextProgress->setFixedSize(76, 5);
    footerRow->addWidget(m_contextProgress);

    m_chatPaneLayout->addLayout(footerRow);

    m_bodySplitter->addWidget(m_sessionsPanel);
    m_bodySplitter->addWidget(m_chatPane);
    m_bodySplitter->setStretchFactor(0, 0);
    m_bodySplitter->setStretchFactor(1, 1);
    rootLayout->addWidget(m_bodySplitter, 1);

    connect(m_client, &CopilotClient::backendStatusChanged, this, &ChatWidget::onBackendStatusChanged);
    connect(m_client, &CopilotClient::modelsReceived, this, &ChatWidget::onModelsReceived);
    connect(m_client, &CopilotClient::modelInfoReceived, this, &ChatWidget::onModelInfoReceived);
    connect(m_client, &CopilotClient::chatDelta, this, &ChatWidget::onChatDelta);
    connect(m_client, &CopilotClient::agentEditReceived, this, &ChatWidget::onAgentEditReceived);
    connect(m_client, &CopilotClient::chatFinished, this, &ChatWidget::onChatFinished);
    connect(m_client, &CopilotClient::chatError, this, &ChatWidget::onChatError);

    m_contextFooterTimer.setSingleShot(true);
    m_contextFooterTimer.setInterval(150);
    connect(&m_contextFooterTimer, &QTimer::timeout, this, &ChatWidget::updateContextFooter);
    connect(m_input, &QPlainTextEdit::textChanged, this, [this]() {
        m_contextFooterTimer.start();
    });

    m_selectionRefreshTimer.setSingleShot(true);
    m_selectionRefreshTimer.setInterval(65);
    connect(&m_selectionRefreshTimer, &QTimer::timeout, this, &ChatWidget::refreshSelectionStatus);

    m_renderTimer.setSingleShot(true);
    m_renderTimer.setInterval(105);
    connect(&m_renderTimer, &QTimer::timeout, this, [this]() {
        if (m_streaming && m_streamDocReady) {
            flushStreamingDelta();
        } else {
            renderConversation(false);
        }
    });

    // Smooth 60 FPS ease-out scroll glide while following live streaming output
    m_smoothScrollTimer.setInterval(16);

    // Gentle animation timer while the model is prefilling or actively thinking (<think>...</think>)
    m_thinkAnimTimer.setInterval(165);
    connect(&m_thinkAnimTimer, &QTimer::timeout, this, [this]() {
        if (!isCurrentlyThinking() || !m_streamDocReady) {
            m_thinkAnimTimer.stop();
            return;
        }
        m_thinkAnimFrame = (m_thinkAnimFrame + 1) % 10;
        flushStreamingDelta();
    });
    connect(&m_smoothScrollTimer, &QTimer::timeout, this, [this]() {
        auto *bar = m_transcript ? m_transcript->verticalScrollBar() : nullptr;
        if (!bar || !m_smoothScrollActive) {
            m_smoothScrollTimer.stop();
            return;
        }
        const int target = bar->maximum();
        const int cur = bar->value();
        const int diff = target - cur;
        if (diff <= 2) {
            m_programmaticScroll = true;
            bar->setValue(target);
            m_programmaticScroll = false;
            m_smoothScrollActive = false;
            m_smoothScrollTimer.stop();
            return;
        }
        const int step = qMax(2, static_cast<int>(diff * 0.28 + 0.5));
        m_programmaticScroll = true;
        bar->setValue(qMin(target, cur + step));
        m_programmaticScroll = false;
    });

    if (auto *bar = m_transcript->verticalScrollBar()) {
        connect(bar, &QScrollBar::valueChanged, this, [this](int val) {
            if (!m_programmaticScroll && m_smoothScrollActive) {
                if (auto *b = m_transcript->verticalScrollBar(); b && val < b->maximum() - 8) {
                    m_smoothScrollActive = false;
                    m_smoothScrollTimer.stop();
                }
            }
        });
        connect(bar, &QScrollBar::sliderPressed, this, [this]() {
            m_smoothScrollActive = false;
            m_smoothScrollTimer.stop();
        });
    }

    m_copyFeedbackTimer.setSingleShot(true);
    m_copyFeedbackTimer.setInterval(1500);
    connect(&m_copyFeedbackTimer, &QTimer::timeout, this, [this]() {
        if (m_copiedBlockIndex != -1) {
            m_copiedBlockIndex = -1;
            renderConversation(false);
        }
    });

    if (KTextEditor::Editor *editor = KTextEditor::Editor::instance()) {
        connect(editor, &KTextEditor::Editor::configChanged, this, [this](KTextEditor::Editor *) {
            onEditorThemeChanged();
        });
        connect(editor, &KTextEditor::Editor::repositoryReloaded, this, [this](KTextEditor::Editor *) {
            onEditorThemeChanged();
        });
        m_lastEditorThemeName = editor->theme().name();
    }

    if (m_mainWindow) {
        connect(m_mainWindow, &KTextEditor::MainWindow::viewChanged, this, &ChatWidget::onActiveViewChanged);
        onActiveViewChanged(m_mainWindow->activeView());
    }

    m_lastWindowBg = palette().color(QPalette::Window);
    refreshHeaderFromConfig();
    applyThemePolish();
    refreshSelectionStatus();
    onBackendStatusChanged(m_client->isBackendOnline(),
                           m_client->isBackendOnline() ? QStringLiteral("Connected") : QStringLiteral("Connecting..."));

    // Always start with a clean new session; previous sessions for this repository stay in the Sessions list
    m_activeWorkspaceKey = KateCopilotSessions::SessionStore::normalizeWorkspaceKey(currentWorkspaceDir());
    m_currentSessionWorkspace = m_activeWorkspaceKey;
    refreshSessionsList();
    renderConversation(true);

    // Kate often restores File Explorer root & initial tabs slightly after plugin construction
    QTimer::singleShot(300, this, [this]() { syncWorkspaceSessions(true); });
    QTimer::singleShot(1200, this, [this]() {
        syncWorkspaceSessions(true);
        if (m_mainWindow) {
            if (QObject *expView = m_mainWindow->pluginView(QStringLiteral("katefileexplorerplugin"))) {
                connect(expView, SIGNAL(rootPathChanged(QString)), this, SLOT(refreshSessionsList()), Qt::UniqueConnection);
            }
        }
    });
}

bool ChatWidget::isDarkTheme() const
{
    return KateCopilotUI::EditorPalette::fromEditor(palette()).isDark;
}

void ChatWidget::onEditorThemeChanged()
{
    if (m_applyingTheme) {
        return;
    }
    const auto ep = KateCopilotUI::EditorPalette::fromEditor(palette());
    m_lastEditorThemeName = ep.themeName;
    m_lastContextSignature.clear();
    applyThemePolish();
    refreshContextChips();
    updateContextFooter();
    renderConversation(false);
}

void ChatWidget::registerTranscriptIcons()
{
    if (!m_transcript || !m_transcript->document()) {
        return;
    }
    auto *doc = m_transcript->document();
    auto reg = [&](const QString &urlStr, const QString &qrcPath, int sz) {
        const QPixmap pm = QIcon(qrcPath).pixmap(sz, sz);
        if (!pm.isNull()) {
            doc->addResource(QTextDocument::ImageResource, QUrl(urlStr), pm);
        }
    };
    reg(QStringLiteral("copilot-icon://file"), QStringLiteral(":/icons/copilot-file.svg"), 24);
    reg(QStringLiteral("copilot-icon://selection"), QStringLiteral(":/icons/copilot-selection.svg"), 24);
    reg(QStringLiteral("copilot-icon://bot"), QStringLiteral(":/icons/kate-copilot.svg"), 28);
}

KTextEditor::View *ChatWidget::contextEditorView() const
{
    if (m_mainWindow) {
        if (KTextEditor::View *av = m_mainWindow->activeView()) {
            return av;
        }
    }
    return m_trackedView.data();
}

QString ChatWidget::activeEditorLanguage() const
{
    if (KTextEditor::View *v = contextEditorView()) {
        if (KTextEditor::Document *d = v->document()) {
            return d->highlightingMode();
        }
    }
    return QString();
}

void ChatWidget::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (m_client) {
        m_client->ensureStarted();
    }
    syncWorkspaceSessions(true);
}

void ChatWidget::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (m_applyingTheme) {
        return;
    }
    if (event->type() == QEvent::ApplicationPaletteChange) {
        const QColor curBg = QApplication::palette().color(QPalette::Window);
        const QString curTheme = KTextEditor::Editor::instance() ? KTextEditor::Editor::instance()->theme().name() : QString();
        if (curBg != m_lastWindowBg || curTheme != m_lastEditorThemeName) {
            m_lastWindowBg = curBg;
            if (!m_themeUpdateQueued) {
                m_themeUpdateQueued = true;
                QTimer::singleShot(0, this, [this]() {
                    m_themeUpdateQueued = false;
                    onEditorThemeChanged();
                });
            }
        }
    }
}

void ChatWidget::applyThemePolish()
{
    if (m_applyingTheme) {
        return;
    }
    m_applyingTheme = true;

    const auto ep = KateCopilotUI::EditorPalette::fromEditor(QApplication::palette());

    const QString panelBg = ep.panelBg.name();
    const QString cardBg = ep.cardBg.name();
    const QString inputBg = ep.inputBg.name();
    const QString borderCol = ep.border.name();
    const QString strongBorder = ep.strongBorder.name();
    const QString focusCol = ep.accent.name();
    const QString accentHover = ep.accentHover.name();
    const QString accentSoft = ep.accentSoftBg.name();
    const QString accentText = ep.accentText.name();
    const QString buttonFg = ep.buttonFg.name();
    const QString textCol = ep.editorFg.name();
    const QString mutedCol = ep.mutedFg.name();
    const QString transcriptBg = ep.editorBg.name();
    const QString sbHandle = ep.scrollbarHandle.name();
    const QString sbHover = ep.scrollbarHover.name();

    setStyleSheet(QStringLiteral(
                      "#kateCopilotChatWidget { background-color: %1; color: %2; }"
                      "#kateCopilotChatWidget QComboBox {"
                      "  background-color: %3; color: %2; border: 1px solid %4; border-radius: 6px; padding: 3px 8px;"
                      "}"
                      "#kateCopilotChatWidget QComboBox:hover { border-color: %5; }"
                      "#kateCopilotChatWidget QComboBox:focus { border-color: %6; }"
                      "#kateCopilotChatWidget QComboBox QAbstractItemView {"
                      "  background-color: %3; color: %2; border: 1px solid %5; selection-background-color: %7; selection-color: %8;"
                      "}"
                      "#kateCopilotChatWidget QToolButton {"
                      "  background: transparent; color: %2; border: 1px solid transparent; border-radius: 5px; padding: 3px 5px;"
                      "}"
                      "#kateCopilotChatWidget QToolButton:hover { background-color: %7; border-color: %4; }"
                      "#kateCopilotChatWidget QToolButton:checked { background-color: %7; color: %8; border-color: %6; }"
                      "#kateCopilotChatWidget QCheckBox { color: %9; spacing: 5px; font-size: 11px; }"
                      "#kateCopilotChatWidget QCheckBox:hover { color: %2; }"
                      "#kateCopilotChatWidget QPushButton#copilotQuickChip {"
                      "  background-color: %10; color: %2; border: 1px solid %4; border-radius: 6px; padding: 4px 9px; font-size: 11px;"
                      "}"
                      "#kateCopilotChatWidget QPushButton#copilotQuickChip:hover {"
                      "  background-color: %7; border-color: %6; color: %8;"
                      "}"
                      "#kateCopilotChatWidget QPushButton#copilotNewChatChip {"
                      "  background-color: %7; color: %8; border: 1px solid %6; border-radius: 6px; padding: 4px 10px; font-size: 11px; font-weight: 600;"
                      "}"
                      "#kateCopilotChatWidget QPushButton#copilotNewChatChip:hover {"
                      "  background-color: %6; color: %13;"
                      "}"
                      "QScrollBar:vertical { background: transparent; width: 7px; margin: 2px 1px; }"
                      "QScrollBar::handle:vertical { background: %11; border-radius: 3px; min-height: 24px; }"
                      "QScrollBar::handle:vertical:hover { background: %12; }"
                      "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }"
                      "QScrollBar:horizontal { background: transparent; height: 7px; margin: 1px 2px; }"
                      "QScrollBar::handle:horizontal { background: %11; border-radius: 3px; min-width: 24px; }"
                      "QScrollBar::handle:horizontal:hover { background: %12; }"
                      "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0px; }")
                      .arg(panelBg,
                           textCol,
                           inputBg,
                           borderCol,
                           strongBorder,
                           focusCol,
                           accentSoft,
                           accentText,
                           mutedCol,
                           cardBg,
                           sbHandle,
                           sbHover,
                           buttonFg));

    if (m_composerFrame) {
        m_composerFrame->setStyleSheet(
            QStringLiteral("QFrame#copilotComposer { background-color: %1; border: 1px solid %2; border-radius: 9px; }")
                .arg(inputBg, strongBorder));
    }
    if (m_input) {
        m_input->setStyleSheet(QStringLiteral(
                                   "QPlainTextEdit { background: transparent; color: %1; border: none; padding: 3px 2px; }")
                                   .arg(textCol));
    }
    if (m_transcript) {
        m_transcript->setStyleSheet(QStringLiteral(
                                        "QTextBrowser { background-color: %1; color: %2; border: 1px solid %3; border-radius: 8px; padding: 6px; }")
                                        .arg(transcriptBg, textCol, borderCol));
    }
    if (m_sendBtn && !m_streaming) {
        m_sendBtn->setStyleSheet(QStringLiteral(
                                     "QPushButton { background-color: %1; color: %2; border: none; border-radius: 6px; padding: 5px 14px; font-weight: 600; }"
                                     "QPushButton:hover { background-color: %3; }")
                                     .arg(focusCol, buttonFg, accentHover));
    }
    if (m_sessionsPanel) {
        m_sessionsPanel->setStyleSheet(
            QStringLiteral(
                "QFrame#copilotSessionsPanel { background-color: %1; border: 1px solid %2; border-radius: 8px; }"
                "QLabel#copilotSessionsHeading { color: %3; font-size: 10px; font-weight: 700; letter-spacing: 0.8px; }"
                "QLabel#copilotSessionsHint { color: %3; font-size: 10px; }"
                "QLineEdit#copilotSessionFilter { background-color: %4; color: %5; border: 1px solid %2; border-radius: 6px; padding: 4px 7px; font-size: 11px; }"
                "QLineEdit#copilotSessionFilter:focus { border-color: %6; }"
                "QListWidget#copilotSessionsList { background: transparent; border: none; outline: none; }")
                .arg(transcriptBg, borderCol, mutedCol, inputBg, textCol, focusCol));
    }
    if (m_bodySplitter) {
        m_bodySplitter->setStyleSheet(
            QStringLiteral("QSplitter#copilotBodySplitter::handle { background: transparent; }"
                           "QSplitter#copilotBodySplitter::handle:hover { background: %1; border-radius: 2px; }")
                .arg(borderCol));
    }
    if (m_sessionTitleLabel) {
        m_sessionTitleLabel->setStyleSheet(
            QStringLiteral("QLabel#copilotSessionTitleBadge { color: %1; font-size: 11px; font-weight: 600; padding: 2px 6px; }")
                .arg(mutedCol));
    }
    if (m_sessionsList && m_sessionsList->viewport()) {
        m_sessionsList->viewport()->update();
    }
    if (m_agentReviewStrip && m_agentReviewStrip->isVisible()) {
        refreshAgentReviewStrip();
    }

    m_lastWindowBg = QApplication::palette().color(QPalette::Window);
    m_applyingTheme = false;
}

void ChatWidget::onActiveViewChanged(KTextEditor::View *view)
{
    if (!view && m_fullPageMode && m_trackedView) {
        // Keep the last open editor view attached while the user works in Full-Page Copilot mode
        refreshSelectionStatus();
        return;
    }
    if (m_trackedView == view) {
        refreshSelectionStatus();
        return;
    }
    if (m_trackedView) {
        disconnect(m_trackedView, nullptr, this, nullptr);
    }
    if (m_trackedDoc) {
        disconnect(m_trackedDoc, nullptr, this, nullptr);
    }
    m_trackedView = view;
    m_trackedDoc = view ? view->document() : nullptr;
    if (m_trackedView) {
        connect(m_trackedView, &KTextEditor::View::selectionChanged, this, [this](KTextEditor::View *) {
            m_selectionRefreshTimer.start();
        });
        connect(m_trackedView, &QObject::destroyed, this, [this]() {
            m_trackedView = nullptr;
            m_trackedDoc = nullptr;
            m_selectionRefreshTimer.start();
        });
    }
    if (m_trackedDoc) {
        connect(m_trackedDoc, &KTextEditor::Document::documentNameChanged, this, [this](KTextEditor::Document *) {
            m_selectionRefreshTimer.start();
        });
        connect(m_trackedDoc, &KTextEditor::Document::documentUrlChanged, this, [this](KTextEditor::Document *) {
            m_selectionRefreshTimer.start();
            syncWorkspaceSessions(true);
        });
    }
    refreshSelectionStatus();
    syncWorkspaceSessions(true);
}

ChatWidget::SelectionSnapshot ChatWidget::captureLiveSelection() const
{
    SelectionSnapshot snap;
    KTextEditor::View *activeView = contextEditorView();
    if (!activeView || !activeView->selection()) {
        return snap;
    }
    const QString text = activeView->selectionText();
    if (text.isEmpty()) {
        return snap;
    }
    KTextEditor::Document *doc = activeView->document();
    const KTextEditor::Range range = activeView->selectionRange();
    const auto lines = effectiveOneBasedLines(range);

    snap.doc = doc;
    snap.range = range;
    snap.text = text;
    snap.filename = doc ? doc->documentName() : QString();
    snap.path = doc ? doc->url().toLocalFile() : QString();
    snap.language = doc ? doc->highlightingMode() : QString();
    snap.startLine = lines.first;
    snap.endLine = lines.second;
    return snap;
}

ChatWidget::SelectionSnapshot ChatWidget::effectiveSelection() const
{
    if (m_selectionPinned && m_pinnedSelection.isValid()) {
        return m_pinnedSelection;
    }
    return captureLiveSelection();
}

QString ChatWidget::formatSelectionSummary(const SelectionSnapshot &sel)
{
    if (!sel.isValid()) {
        return QString();
    }
    const int lineCount = qMax(1, sel.endLine - sel.startLine + 1);
    const QString rangePart = (sel.startLine == sel.endLine)
        ? QStringLiteral("L%1").arg(sel.startLine)
        : QStringLiteral("L%1–L%2 (%3 lines)").arg(sel.startLine).arg(sel.endLine).arg(lineCount);
    if (!sel.filename.isEmpty()) {
        return QStringLiteral("%1 · %2").arg(sel.filename, rangePart);
    }
    return rangePart;
}

void ChatWidget::refreshSelectionStatus()
{
    refreshContextChips();
}

void ChatWidget::refreshContextChips()
{
    if (!m_contextBar || !m_contextBar->layout()) {
        return;
    }

    KTextEditor::View *activeView = contextEditorView();
    KTextEditor::Document *activeDoc = activeView ? activeView->document() : nullptr;
    const QString activeName = activeDoc ? activeDoc->documentName() : QString();
    const QString activePath = activeDoc ? activeDoc->url().toLocalFile() : QString();
    const int activeLines = activeDoc ? activeDoc->lines() : 0;

    // Avoid duplicating the active file inside extra attached files
    if (!activePath.isEmpty()) {
        m_attachedFilePaths.removeAll(activePath);
    }

    const SelectionSnapshot sel = effectiveSelection();
    const QString wsDir = currentWorkspaceDir();
    const bool hasRepoDir = !wsDir.isEmpty() && wsDir != QDir::homePath();
    const auto ep = KateCopilotUI::EditorPalette::fromEditor(QApplication::palette());

    const QString sig = QStringLiteral("%1|%2|%3|%4|%5|%6|%7|%8|%9|%10")
                            .arg(activeName,
                                 activePath,
                                 m_includeActiveFile ? QStringLiteral("1") : QStringLiteral("0"),
                                 sel.isValid() ? formatSelectionSummary(sel) : QString(),
                                 m_includeSelection ? QStringLiteral("1") : QStringLiteral("0"),
                                 m_selectionPinned ? QStringLiteral("1") : QStringLiteral("0"),
                                 m_attachedFilePaths.join(QLatin1Char(';')),
                                 ep.themeName,
                                 hasRepoDir ? wsDir : QString(),
                                 m_repoAccess ? QStringLiteral("1") : QStringLiteral("0"));
    if (sig == m_lastContextSignature) {
        return;
    }
    m_lastContextSignature = sig;

    QLayout *layout = m_contextBar->layout();
    while (QLayoutItem *item = layout->takeAt(0)) {
        if (QWidget *w = item->widget()) {
            w->deleteLater();
        }
        delete item;
    }

    const QString activeChipCss = QStringLiteral(
                                      "QToolButton { background-color: %1; color: %2; border: 1px solid %3; "
                                      "border-radius: 5px; padding: 2px 7px; font-size: 11px; font-weight: 600; }"
                                      "QToolButton:hover { border-color: %4; }")
                                      .arg(ep.accentSoftBg.name(), ep.accentText.name(), ep.accentBorder.name(), ep.accent.name());

    const QString excludedChipCss = QStringLiteral(
                                        "QToolButton { background-color: transparent; color: %1; border: 1px dashed %2; "
                                        "border-radius: 5px; padding: 2px 7px; font-size: 11px; text-decoration: line-through; }"
                                        "QToolButton:hover { color: %3; border-color: %4; text-decoration: none; }")
                                        .arg(ep.mutedFg.name(), ep.strongBorder.name(), ep.editorFg.name(), ep.accent.name());

    const QString extraChipCss = QStringLiteral(
                                     "QToolButton { background-color: %1; color: %2; border: 1px solid %3; "
                                     "border-radius: 5px; padding: 2px 7px; font-size: 11px; }"
                                     "QToolButton:hover { border-color: %4; color: %5; }")
                                     .arg(ep.cardBg.name(), ep.editorFg.name(), ep.border.name(), ep.accent.name(), ep.accentText.name());

    const QString addBtnCss = QStringLiteral(
                                  "QToolButton { background-color: %1; color: %2; border: 1px solid %3; "
                                  "border-radius: 5px; padding: 2px 7px; font-size: 11px; }"
                                  "QToolButton:hover { background-color: %4; border-color: %5; color: %6; }")
                                  .arg(ep.cardBg.name(), ep.mutedFg.name(), ep.border.name(), ep.accentSoftBg.name(), ep.accent.name(), ep.accentText.name());

    // 1. "+ Context" picker button (VS Code style; repo context is detected & active automatically)
    auto *addCtxBtn = new QToolButton(m_contextBar);
    addCtxBtn->setIcon(QIcon(QStringLiteral(":/icons/copilot-attach.svg")));
    addCtxBtn->setIconSize(QSize(13, 13));
    addCtxBtn->setText(QStringLiteral("Context"));
    addCtxBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    addCtxBtn->setStyleSheet(addBtnCss);
    addCtxBtn->setToolTip(
        hasRepoDir
            ? QStringLiteral("Manage chat context (auto-detected repository: %1)").arg(wsDir)
            : QStringLiteral("Add or remove files from chat context"));
    connect(addCtxBtn, &QToolButton::clicked, this, &ChatWidget::onAddContextMenu);
    layout->addWidget(addCtxBtn);

    // 2. Active document interactive chip (clear ON/OFF visual state)
    if (!activeName.isEmpty()) {
        auto *docChip = new QToolButton(m_contextBar);
        docChip->setIcon(QIcon(m_includeActiveFile ? QStringLiteral(":/icons/copilot-file.svg")
                                                   : QStringLiteral(":/icons/copilot-file-off.svg")));
        docChip->setIconSize(QSize(13, 13));
        docChip->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        if (m_includeActiveFile) {
            docChip->setText(QStringLiteral("%1  ×").arg(activeName));
            docChip->setStyleSheet(activeChipCss);
            docChip->setToolTip(
                QStringLiteral("INCLUDED in context (%1 · %2 %3).\nClick to exclude the active document.")
                    .arg(activePath.isEmpty() ? activeName : activePath)
                    .arg(activeLines)
                    .arg(activeLines == 1 ? QStringLiteral("line") : QStringLiteral("lines")));
        } else {
            docChip->setText(QStringLiteral("%1  +").arg(activeName));
            docChip->setStyleSheet(excludedChipCss);
            docChip->setToolTip(
                QStringLiteral("EXCLUDED from context (%1).\nClick to include this document again.")
                    .arg(activePath.isEmpty() ? activeName : activePath));
        }
        connect(docChip, &QToolButton::clicked, this, [this]() {
            m_includeActiveFile = !m_includeActiveFile;
            m_lastContextSignature.clear();
            refreshContextChips();
        });
        layout->addWidget(docChip);
    }

    // 3. Selection chip (when text is selected or pinned)
    if (sel.isValid()) {
        auto *selChip = new QToolButton(m_contextBar);
        selChip->setIcon(QIcon(QStringLiteral(":/icons/copilot-selection.svg")));
        selChip->setIconSize(QSize(13, 13));
        selChip->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        const QString rangeTxt = (sel.startLine == sel.endLine)
            ? QStringLiteral("L%1").arg(sel.startLine)
            : QStringLiteral("L%1–L%2").arg(sel.startLine).arg(sel.endLine);

        if (m_includeSelection) {
            selChip->setText(m_selectionPinned ? QStringLiteral("Pinned %1  ×").arg(rangeTxt)
                                               : QStringLiteral("Selection %1  ×").arg(rangeTxt));
            selChip->setStyleSheet(activeChipCss);
            const QStringList previewLines = sel.text.split(QLatin1Char('\n')).mid(0, 12);
            QString tip = QStringLiteral("Selection INCLUDED (%1). Click to exclude.\n\n%2")
                              .arg(formatSelectionSummary(sel), previewLines.join(QLatin1Char('\n')));
            if (sel.text.count(QLatin1Char('\n')) >= 12) {
                tip.append(QStringLiteral("\n…"));
            }
            selChip->setToolTip(tip);
        } else {
            selChip->setText(QStringLiteral("Selection %1  +").arg(rangeTxt));
            selChip->setStyleSheet(excludedChipCss);
            selChip->setToolTip(QStringLiteral("Selection EXCLUDED. Click to include it again."));
        }
        connect(selChip, &QToolButton::clicked, this, [this]() {
            m_includeSelection = !m_includeSelection;
            m_lastContextSignature.clear();
            refreshContextChips();
        });
        layout->addWidget(selChip);

        if (m_includeSelection) {
            auto *pinBtn = new QToolButton(m_contextBar);
            pinBtn->setText(m_selectionPinned ? QStringLiteral("Unpin") : QStringLiteral("Pin"));
            pinBtn->setCheckable(true);
            pinBtn->setChecked(m_selectionPinned);
            pinBtn->setStyleSheet(addBtnCss);
            pinBtn->setToolTip(QStringLiteral("Pin this selection so it is kept when moving the cursor"));
            connect(pinBtn, &QToolButton::toggled, this, &ChatWidget::onTogglePinSelection);
            layout->addWidget(pinBtn);
        }
    }

    // 4. Extra attached files (chosen via "+ Context")
    for (const QString &filePath : std::as_const(m_attachedFilePaths)) {
        auto *fileChip = new QToolButton(m_contextBar);
        fileChip->setIcon(QIcon(QStringLiteral(":/icons/copilot-file.svg")));
        fileChip->setIconSize(QSize(13, 13));
        fileChip->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        fileChip->setText(QStringLiteral("%1  ×").arg(QFileInfo(filePath).fileName()));
        fileChip->setStyleSheet(extraChipCss);
        fileChip->setToolTip(QStringLiteral("Attached: %1\nClick to remove from context.").arg(filePath));
        connect(fileChip, &QToolButton::clicked, this, [this, filePath]() {
            m_attachedFilePaths.removeAll(filePath);
            m_lastContextSignature.clear();
            refreshContextChips();
        });
        layout->addWidget(fileChip);
    }

    m_contextBar->updateGeometry();
    updateContextFooter();
}

int ChatWidget::estimateUsedTokens() const
{
    qint64 chars = 0;
    if (m_client) {
        chars += m_client->config().systemPrompt.size();
    }
    static const QRegularExpression stripThinkRe(QStringLiteral("<think>[\\s\\S]*?(?:</think>|$)"));
    for (const ChatTurn &turn : m_history) {
        if (turn.role == QStringLiteral("user")) {
            chars += turn.content.size() + 24;
        } else if (turn.role == QStringLiteral("assistant")) {
            QString clean = turn.content;
            clean.remove(stripThinkRe);
            chars += clean.size() + 24;
        }
    }

    KTextEditor::View *activeView = contextEditorView();
    KTextEditor::Document *activeDoc = activeView ? activeView->document() : nullptr;

    if (m_includeActiveFile && activeDoc) {
        chars += activeDoc->text().size() + 80;
    }
    if (m_includeSelection) {
        const SelectionSnapshot sel = effectiveSelection();
        if (sel.isValid()) {
            chars += sel.text.size() + 80;
        }
    }
    if (!m_attachedFilePaths.isEmpty()) {
        QHash<QString, KTextEditor::Document *> openByPath;
        if (m_mainWindow) {
            for (KTextEditor::View *v : m_mainWindow->views()) {
                if (KTextEditor::Document *d = v ? v->document() : nullptr) {
                    const QString lp = d->url().toLocalFile();
                    if (!lp.isEmpty()) {
                        openByPath.insert(lp, d);
                    }
                }
            }
        }
        const QString activePath = activeDoc ? activeDoc->url().toLocalFile() : QString();
        int count = 0;
        for (const QString &filePath : m_attachedFilePaths) {
            if (filePath.isEmpty() || (m_includeActiveFile && filePath == activePath)) {
                continue;
            }
            if (KTextEditor::Document *od = openByPath.value(filePath, nullptr)) {
                chars += qMin<qint64>(12000, od->text().size()) + 80;
            } else {
                chars += qMin<qint64>(12000, QFileInfo(filePath).size()) + 80;
            }
            if (++count >= 6) {
                break;
            }
        }
    }
    if (m_input) {
        chars += m_input->toPlainText().size();
    }
    return static_cast<int>(chars / 4);
}

void ChatWidget::requestActiveModelInfo()
{
    if (!m_client || !m_client->isBackendOnline()) {
        return;
    }
    const QString prov = m_providerCombo ? m_providerCombo->currentData().toString() : m_client->config().chatProvider;
    const QString model = m_modelCombo ? m_modelCombo->currentText().trimmed() : m_client->config().chatModel;
    if (prov.isEmpty() || model.isEmpty()) {
        return;
    }
    const QString key = prov + QLatin1Char('|') + model;
    if (key == m_lastModelInfoKey && m_modelContextWindow > 0) {
        return;
    }
    m_lastModelInfoKey = key;
    m_client->fetchModelInfo(prov, model);
}

void ChatWidget::onModelInfoReceived(const QString &provider, const QString &model, int contextWindow)
{
    const QString curProv = m_providerCombo ? m_providerCombo->currentData().toString() : QString();
    const QString curModel = m_modelCombo ? m_modelCombo->currentText().trimmed() : QString();
    if (provider != curProv || model != curModel) {
        return;
    }
    m_modelContextWindow = contextWindow;
    updateContextFooter();
}

void ChatWidget::updateContextFooter()
{
    if (!m_contextFooterLabel || !m_contextProgress) {
        return;
    }
    const auto ep = KateCopilotUI::EditorPalette::fromEditor(QApplication::palette());
    const int used = estimateUsedTokens();
    const int total = m_modelContextWindow;

    auto fmtK = [](int tokens) -> QString {
        if (tokens >= 1000000) {
            return QStringLiteral("%1M").arg(static_cast<double>(tokens) / 1000000.0, 0, 'f', 1);
        }
        if (tokens >= 10000) {
            return QStringLiteral("%1k").arg(tokens / 1000);
        }
        if (tokens >= 1000) {
            return QStringLiteral("%1k").arg(static_cast<double>(tokens) / 1000.0, 0, 'f', 1);
        }
        return QString::number(tokens);
    };

    const QString curModel = m_modelCombo ? m_modelCombo->currentText().trimmed() : QString();
    QString barColor = ep.accent.name();

    if (total > 0) {
        const int freeTok = qMax(0, total - used);
        const double usedPct = qBound(0.0, (static_cast<double>(used) * 100.0) / static_cast<double>(total), 100.0);
        const double freePct = qMax(0.0, 100.0 - usedPct);
        const int permille = qBound(0, static_cast<int>(usedPct * 10.0), 1000);

        if (usedPct >= 90.0) {
            barColor = ep.errorFg.name();
        } else if (usedPct >= 75.0) {
            barColor = QStringLiteral("#f59e0b");
        }

        m_contextProgress->setVisible(true);
        m_contextProgress->setValue(permille);
        m_contextFooterLabel->setText(
            QStringLiteral("Free context: %1 / %2 (%3%)")
                .arg(fmtK(freeTok), fmtK(total))
                .arg(qRound(freePct)));

        const QString tip = QStringLiteral(
                                "Model: %1\n"
                                "Context window: %2 tokens\n"
                                "Approx. used: ~%3 tokens (%4%)\n"
                                "Free context: ~%5 tokens (%6%)\n"
                                "Includes: system prompt + history + active file + selection + attachments + draft.")
                                .arg(curModel,
                                     QLocale().toString(total),
                                     QLocale().toString(used),
                                     QString::number(usedPct, 'f', 1),
                                     QLocale().toString(freeTok),
                                     QString::number(freePct, 'f', 1));
        m_contextFooterLabel->setToolTip(tip);
        m_contextProgress->setToolTip(tip);
    } else {
        m_contextProgress->setVisible(false);
        m_contextFooterLabel->setText(QStringLiteral("Context used: ~%1 tokens").arg(fmtK(used)));
        m_contextFooterLabel->setToolTip(
            QStringLiteral("Model: %1\nEstimated tokens in current request: ~%2\n(The server did not report the context window size.)")
                .arg(curModel, QLocale().toString(used)));
    }

    m_contextFooterLabel->setStyleSheet(
        QStringLiteral("QLabel { color: %1; font-size: 10px; background: transparent; }").arg(ep.mutedFg.name()));
    m_contextProgress->setStyleSheet(
        QStringLiteral(
            "QProgressBar { background-color: %1; border: none; border-radius: 2px; }"
            "QProgressBar::chunk { background-color: %2; border-radius: 2px; }")
            .arg(ep.border.name(), barColor));
}

void ChatWidget::onAddContextMenu()
{
    QMenu menu(this);

    KTextEditor::View *activeView = m_mainWindow ? m_mainWindow->activeView() : nullptr;
    KTextEditor::Document *activeDoc = activeView ? activeView->document() : nullptr;
    const QString activePath = activeDoc ? activeDoc->url().toLocalFile() : QString();

    if (activeDoc) {
        QAction *toggleActive = menu.addAction(
            QIcon(m_includeActiveFile ? QStringLiteral(":/icons/copilot-file.svg")
                                      : QStringLiteral(":/icons/copilot-file-off.svg")),
            QStringLiteral("Active file: %1").arg(activeDoc->documentName()));
        toggleActive->setCheckable(true);
        toggleActive->setChecked(m_includeActiveFile);
        connect(toggleActive, &QAction::toggled, this, [this](bool on) {
            m_includeActiveFile = on;
            m_lastContextSignature.clear();
            refreshContextChips();
        });
    }

    const QString wsDir = currentWorkspaceDir();
    if (!wsDir.isEmpty() && wsDir != QDir::homePath()) {
        QAction *toggleRepo = menu.addAction(
            QIcon::fromTheme(QStringLiteral("folder-git"), QIcon::fromTheme(QStringLiteral("folder"))),
            QStringLiteral("Repository tools + subagent (%1)").arg(QFileInfo(wsDir).fileName()));
        toggleRepo->setCheckable(true);
        toggleRepo->setChecked(m_repoAccess);
        toggleRepo->setToolTip(wsDir);
        connect(toggleRepo, &QAction::toggled, this, [this](bool on) {
            m_repoAccess = on;
            m_lastContextSignature.clear();
            refreshContextChips();
        });
    }

    // Collect other open documents in Kate
    QList<KTextEditor::Document *> otherDocs;
    if (m_mainWindow) {
        QSet<KTextEditor::Document *> seen;
        if (activeDoc) {
            seen.insert(activeDoc);
        }
        for (KTextEditor::View *v : m_mainWindow->views()) {
            KTextEditor::Document *d = v ? v->document() : nullptr;
            if (!d || seen.contains(d) || d->url().toLocalFile().isEmpty()) {
                continue;
            }
            seen.insert(d);
            otherDocs.append(d);
        }
    }

    if (!otherDocs.isEmpty()) {
        menu.addSection(QStringLiteral("Open files in Kate"));
        for (KTextEditor::Document *d : otherDocs) {
            const QString path = d->url().toLocalFile();
            QAction *act = menu.addAction(QIcon(QStringLiteral(":/icons/copilot-file.svg")), d->documentName());
            act->setCheckable(true);
            act->setChecked(m_attachedFilePaths.contains(path));
            act->setToolTip(path);
            connect(act, &QAction::toggled, this, [this, path](bool checked) {
                if (checked) {
                    if (!m_attachedFilePaths.contains(path) && m_attachedFilePaths.size() < 6) {
                        m_attachedFilePaths.append(path);
                    }
                } else {
                    m_attachedFilePaths.removeAll(path);
                }
                m_lastContextSignature.clear();
                refreshContextChips();
            });
        }

        menu.addSeparator();
        QAction *addAllAct = menu.addAction(QStringLiteral("Attach all open files"));
        connect(addAllAct, &QAction::triggered, this, [this, otherDocs]() {
            for (KTextEditor::Document *d : otherDocs) {
                const QString path = d->url().toLocalFile();
                if (!path.isEmpty() && !m_attachedFilePaths.contains(path) && m_attachedFilePaths.size() < 6) {
                    m_attachedFilePaths.append(path);
                }
            }
            m_lastContextSignature.clear();
            refreshContextChips();
        });
    }

    menu.addSeparator();
    QAction *pickFileAct = menu.addAction(QIcon::fromTheme(QStringLiteral("document-open")),
                                          QStringLiteral("Choose project file…"));
    connect(pickFileAct, &QAction::triggered, this, [this, activePath]() {
        const QString startDir = currentWorkspaceDir();
        const QStringList picked = QFileDialog::getOpenFileNames(
            this, QStringLiteral("Attach files to Kate Copilot context"), startDir);
        for (const QString &p : picked) {
            if (!p.isEmpty() && p != activePath && !m_attachedFilePaths.contains(p) && m_attachedFilePaths.size() < 6) {
                m_attachedFilePaths.append(p);
            }
        }
        m_lastContextSignature.clear();
        refreshContextChips();
    });

    if (!m_attachedFilePaths.isEmpty()) {
        QAction *clearExtraAct = menu.addAction(QIcon::fromTheme(QStringLiteral("edit-clear")),
                                                QStringLiteral("Remove attached files (%1)").arg(m_attachedFilePaths.size()));
        connect(clearExtraAct, &QAction::triggered, this, [this]() {
            m_attachedFilePaths.clear();
            m_lastContextSignature.clear();
            refreshContextChips();
        });
    }

    menu.exec(QCursor::pos());
}

void ChatWidget::onTogglePinSelection(bool pinned)
{
    if (pinned) {
        const SelectionSnapshot live = captureLiveSelection();
        if (live.isValid()) {
            m_pinnedSelection = live;
            m_selectionPinned = true;
            m_includeSelection = true;
        } else {
            m_selectionPinned = false;
        }
    } else {
        m_selectionPinned = false;
        m_pinnedSelection = SelectionSnapshot{};
    }
    m_lastContextSignature.clear();
    refreshContextChips();
}

void ChatWidget::refreshHeaderFromConfig()
{
    const CopilotConfig &cfg = m_client->config();
    m_updatingCombo = true;
    const int idx = m_providerCombo->findData(cfg.chatProvider);
    if (idx >= 0) {
        m_providerCombo->setCurrentIndex(idx);
    }
    if (m_modelCombo->currentText() != cfg.chatModel) {
        m_modelCombo->setCurrentText(cfg.chatModel);
    }
    if (m_reasoningCombo) {
        const int rIdx = m_reasoningCombo->findData(cfg.chatReasoningEffort);
        m_reasoningCombo->setCurrentIndex(rIdx >= 0 ? rIdx : 0);
    }
    m_updatingCombo = false;
    m_modelCombo->setToolTip(
        QStringLiteral("Chat: %1 / %2\nGhost text: %3 / %4")
            .arg(cfg.chatProvider, cfg.chatModel, cfg.completionProvider, cfg.completionModel));
    if (m_client->isBackendOnline() && m_lastLoadedModelsProvider != cfg.chatProvider) {
        m_lastLoadedModelsProvider = cfg.chatProvider;
        m_client->fetchModels(cfg.chatProvider);
    }
    requestActiveModelInfo();
}

void ChatWidget::onQuickProviderChanged(int)
{
    if (m_updatingCombo || !m_plugin) {
        return;
    }
    const QString prov = m_providerCombo->currentData().toString();
    CopilotConfig cfg = m_plugin->config();
    if (cfg.chatProvider == prov) {
        return;
    }
    cfg.chatProvider = prov;
    const ProviderSettings ps = cfg.providers.value(prov);
    if (!ps.defaultChatModel.isEmpty()) {
        cfg.chatModel = ps.defaultChatModel;
    }
    m_plugin->applyConfig(cfg);
    m_lastLoadedModelsProvider = prov;
    m_modelContextWindow = 0;
    m_lastModelInfoKey.clear();
    m_client->fetchModels(prov);
    requestActiveModelInfo();
    updateContextFooter();
}

void ChatWidget::onQuickModelChanged(const QString &model)
{
    if (m_updatingCombo || !m_plugin) {
        return;
    }
    const QString trimmed = model.trimmed();
    if (trimmed.isEmpty()) {
        return;
    }
    CopilotConfig cfg = m_plugin->config();
    if (cfg.chatModel == trimmed) {
        return;
    }
    cfg.chatModel = trimmed;
    m_plugin->applyConfig(cfg);
    m_modelContextWindow = 0;
    m_lastModelInfoKey.clear();
    requestActiveModelInfo();
    updateContextFooter();
}

void ChatWidget::onQuickReasoningChanged(int)
{
    if (m_updatingCombo || !m_plugin || !m_reasoningCombo) {
        return;
    }
    const QString effort = m_reasoningCombo->currentData().toString();
    CopilotConfig cfg = m_plugin->config();
    if (cfg.chatReasoningEffort == effort) {
        return;
    }
    cfg.chatReasoningEffort = effort;
    m_plugin->applyConfig(cfg);
}

void ChatWidget::onModelsReceived(const QString &provider, const QStringList &models)
{
    if (models.isEmpty() || provider != m_providerCombo->currentData().toString()) {
        return;
    }
    const QString current = m_client->config().chatModel;
    m_updatingCombo = true;
    m_modelCombo->clear();
    m_modelCombo->addItems(models);
    m_modelCombo->setCurrentText(current.isEmpty() ? models.first() : current);
    m_updatingCombo = false;
    requestActiveModelInfo();
}

void ChatWidget::onBackendStatusChanged(bool online, const QString &message)
{
    m_statusLabel->setStyleSheet(online ? QStringLiteral("color: #2ecc71; font-size: 14px;")
                                        : QStringLiteral("color: #e67e22; font-size: 14px;"));
    m_statusLabel->setToolTip(message);
    if (online) {
        m_lastLoadedModelsProvider = m_client->config().chatProvider;
        m_client->fetchModels(m_lastLoadedModelsProvider);
        m_lastModelInfoKey.clear();
        requestActiveModelInfo();
    }
}

void ChatWidget::sendPromptWithSelection(const QString &prompt)
{
    m_includeSelection = true;
    m_lastContextSignature.clear();
    refreshContextChips();
    m_input->setPlainText(prompt);
    if (!m_streaming) {
        onSendOrStop();
    }
}

void ChatWidget::focusInputWithSelection()
{
    m_includeSelection = true;
    m_lastContextSignature.clear();
    refreshContextChips();
    m_input->setFocus();
}

void ChatWidget::onExplainSelection()
{
    sendPromptWithSelection(QStringLiteral("Explain what this code does step by step and point out any potential issues."));
}

void ChatWidget::onRefactorSelection()
{
    sendPromptWithSelection(QStringLiteral("Review this code, fix any bugs, and suggest a cleaner version."));
}

void ChatWidget::onOpenSettings()
{
    if (m_mainWindow && m_plugin) {
        m_mainWindow->showPluginConfigPage(m_plugin, 0);
    }
}

void ChatWidget::onClearChat()
{
    onNewSession();
}

void ChatWidget::setFullPageMode(bool fullPage)
{
    if (m_fullPageMode == fullPage) {
        return;
    }
    m_fullPageMode = fullPage;

    if (m_fullPageBtn) {
        if (fullPage) {
            m_fullPageBtn->setIcon(QIcon::fromTheme(QStringLiteral("view-restore"), QIcon::fromTheme(QStringLiteral("window-restore"))));
            m_fullPageBtn->setText(QStringLiteral("Sidebar"));
            m_fullPageBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            m_fullPageBtn->setToolTip(QStringLiteral("Dock Kate Copilot back to sidebar (Ctrl+Alt+Shift+K)"));
        } else {
            m_fullPageBtn->setIcon(QIcon::fromTheme(QStringLiteral("view-fullscreen")));
            m_fullPageBtn->setText(QString());
            m_fullPageBtn->setToolButtonStyle(Qt::ToolButtonIconOnly);
            m_fullPageBtn->setToolTip(QStringLiteral("Open Kate Copilot in a full-page tab (Ctrl+Alt+Shift+K)"));
        }
    }

    if (m_chatPaneLayout) {
        if (fullPage) {
            m_chatPaneLayout->setContentsMargins(10, 2, 10, 2);
        } else {
            m_chatPaneLayout->setContentsMargins(0, 0, 0, 0);
        }
    }

    // Automatically show Sessions sidebar in Full-Page mode, collapse cleanly in narrow sidebar
    if (m_sessionsBtn) {
        m_sessionsBtn->setChecked(fullPage);
    } else {
        onToggleSessionsPanel(fullPage);
    }

    updateSessionTitleDisplay();
    renderConversation(false);
}

void ChatWidget::onToggleSessionsPanel(bool visible)
{
    if (!m_sessionsPanel) {
        return;
    }
    m_sessionsPanel->setVisible(visible);
    if (visible) {
        syncWorkspaceSessions(true);
        refreshSessionsList();
        if (m_bodySplitter) {
            const int totalW = qMax(width(), 420);
            const int sideW = m_fullPageMode ? qBound(220, totalW / 4, 280) : qBound(190, totalW / 2, 230);
            m_bodySplitter->setSizes({sideW, qMax(200, totalW - sideW)});
        }
    }
}

void ChatWidget::syncWorkspaceSessions(bool allowAutoSwitch)
{
    const QString newWs = KateCopilotSessions::SessionStore::normalizeWorkspaceKey(currentWorkspaceDir());
    if (newWs == m_activeWorkspaceKey) {
        return;
    }
    m_activeWorkspaceKey = newWs;

    if (allowAutoSwitch && !m_streaming && !m_showAllReposSessions && !newWs.isEmpty()) {
        const bool curBelongsToNewWs = !m_currentSessionId.isEmpty()
            && KateCopilotSessions::SessionStore::workspacesMatch(m_currentSessionWorkspace, newWs);
        // Switching to a different repository always opens a fresh chat; old sessions remain in the sidebar list
        if (!curBelongsToNewWs) {
            if (!m_history.isEmpty() || !m_currentSessionId.isEmpty()) {
                m_renderTimer.stop();
                resetStreamingState();
                m_copyFeedbackTimer.stop();
                m_copiedBlockIndex = -1;
                m_history.clear();
                m_codeBlocks.clear();
                m_currentSessionId.clear();
                m_currentSessionTitle.clear();
                m_currentSessionCreatedAt = 0;
                updateSessionTitleDisplay();
                updateContextFooter();
                renderConversation(true);
            }
            m_currentSessionWorkspace = newWs;
        }
    }
    refreshSessionsList();
}

void ChatWidget::onNewSession()
{
    if (m_streaming) {
        m_client->cancelChatStream();
        setStreamingUi(false);
        saveCurrentSession();
    }

    m_renderTimer.stop();
    resetStreamingState();
    m_copyFeedbackTimer.stop();
    m_copiedBlockIndex = -1;
    m_history.clear();
    m_codeBlocks.clear();
    m_currentSessionId.clear();
    m_currentSessionTitle.clear();
    m_currentSessionWorkspace = KateCopilotSessions::SessionStore::normalizeWorkspaceKey(currentWorkspaceDir());
    m_currentSessionCreatedAt = 0;
    m_sessionStore.setLastActiveSessionId(QString(), m_activeWorkspaceKey);

    updateSessionTitleDisplay();
    refreshSessionsList();
    updateContextFooter();
    renderConversation(true);
    if (m_input) {
        m_input->setFocus();
    }
}

void ChatWidget::saveCurrentSession()
{
    if (m_history.isEmpty()) {
        return;
    }
    // Check that we have at least one non-empty user or assistant turn
    bool hasSubstantiveTurn = false;
    for (const ChatTurn &t : std::as_const(m_history)) {
        if ((t.role == QStringLiteral("user") || t.role == QStringLiteral("assistant")) && !t.content.trimmed().isEmpty()) {
            hasSubstantiveTurn = true;
            break;
        }
    }
    if (!hasSubstantiveTurn) {
        return;
    }

    const qint64 now = QDateTime::currentSecsSinceEpoch();
    const bool isNewSession = m_currentSessionId.isEmpty();
    if (isNewSession) {
        m_currentSessionId = KateCopilotSessions::SessionStore::generateSessionId();
        m_currentSessionCreatedAt = now;
        // Always bind a brand-new session to the actual active file/repo at send time
        m_currentSessionWorkspace = KateCopilotSessions::SessionStore::normalizeWorkspaceKey(currentWorkspaceDir());
        if (!m_currentSessionWorkspace.isEmpty()) {
            m_activeWorkspaceKey = m_currentSessionWorkspace;
        }
    } else if (m_currentSessionWorkspace.isEmpty()) {
        m_currentSessionWorkspace = KateCopilotSessions::SessionStore::normalizeWorkspaceKey(currentWorkspaceDir());
    }
    if (m_currentSessionTitle.trimmed().isEmpty()) {
        for (const ChatTurn &t : std::as_const(m_history)) {
            if (t.role == QStringLiteral("user") && !t.content.trimmed().isEmpty()) {
                m_currentSessionTitle = KateCopilotSessions::SessionStore::deriveTitleFromPrompt(t.content);
                break;
            }
        }
        if (m_currentSessionTitle.isEmpty()) {
            m_currentSessionTitle = QStringLiteral("New chat");
        }
    }

    KateCopilotSessions::SessionData data;
    data.meta.id = m_currentSessionId;
    data.meta.title = m_currentSessionTitle;
    data.meta.workspace = m_currentSessionWorkspace;
    data.meta.provider = m_providerCombo ? m_providerCombo->currentData().toString() : QString();
    data.meta.model = m_modelCombo ? m_modelCombo->currentText().trimmed() : QString();
    data.meta.createdAt = (m_currentSessionCreatedAt > 0) ? m_currentSessionCreatedAt : now;
    data.meta.updatedAt = now;

    data.turns.reserve(m_history.size());
    for (const ChatTurn &t : std::as_const(m_history)) {
        if (t.role == QStringLiteral("assistant") && t.content.isEmpty()) {
            continue;
        }
        KateCopilotSessions::StoredTurn st;
        st.role = t.role;
        st.content = t.content;
        st.modelLabel = t.modelLabel;
        for (const ContextBadgeItem &ci : t.contextItems) {
            st.contextItems.append({ci.kind, ci.label});
        }
        st.fileDiffs = t.fileDiffs;
        data.turns.append(st);
    }

    m_sessionStore.saveSession(data);
    m_sessionStore.setLastActiveSessionId(m_currentSessionId, m_currentSessionWorkspace);
    updateSessionTitleDisplay();
    refreshSessionsList();
}

void ChatWidget::loadSessionById(const QString &sessionId)
{
    if (sessionId.isEmpty()) {
        return;
    }
    // Only persist on switch if a live stream was interrupted (never touch timestamps of unchanged sessions!)
    if (m_streaming) {
        m_client->cancelChatStream();
        setStreamingUi(false);
        saveCurrentSession();
    }

    KateCopilotSessions::SessionData data;
    if (!m_sessionStore.loadSession(sessionId, data)) {
        refreshSessionsList();
        renderConversation(true);
        return;
    }

    m_renderTimer.stop();
    resetStreamingState();
    m_copyFeedbackTimer.stop();
    m_copiedBlockIndex = -1;
    m_history.clear();
    m_codeBlocks.clear();

    m_currentSessionId = data.meta.id;
    m_currentSessionTitle = data.meta.title;
    m_currentSessionWorkspace = KateCopilotSessions::SessionStore::normalizeWorkspaceKey(data.meta.workspace);
    m_currentSessionCreatedAt = data.meta.createdAt;

    m_history.reserve(data.turns.size());
    for (const KateCopilotSessions::StoredTurn &st : std::as_const(data.turns)) {
        ChatTurn turn;
        turn.role = st.role;
        turn.content = st.content;
        turn.modelLabel = st.modelLabel;
        for (const auto &ci : st.contextItems) {
            turn.contextItems.append({ci.kind, ci.label});
        }
        turn.fileDiffs = st.fileDiffs;
        m_history.append(turn);
    }

    m_sessionStore.setLastActiveSessionId(
        m_currentSessionId,
        m_currentSessionWorkspace.isEmpty() ? m_activeWorkspaceKey : m_currentSessionWorkspace);
    updateSessionTitleDisplay();
    refreshSessionsList();
    updateContextFooter();
    renderConversation(true);
}

void ChatWidget::refreshSessionsList()
{
    if (!m_sessionsList) {
        return;
    }
    const QString latestWs = KateCopilotSessions::SessionStore::normalizeWorkspaceKey(currentWorkspaceDir());
    if (latestWs != m_activeWorkspaceKey) {
        m_activeWorkspaceKey = latestWs;
    }
    const bool noRepoSelected = !m_showAllReposSessions && m_activeWorkspaceKey.isEmpty();
    const QString wsFilter = m_showAllReposSessions ? QString() : m_activeWorkspaceKey;
    const QString repoName = m_activeWorkspaceKey.isEmpty() ? QString() : QFileInfo(m_activeWorkspaceKey).fileName();

    if (m_sessionsHeadingLabel) {
        if (m_showAllReposSessions) {
            m_sessionsHeadingLabel->setText(QStringLiteral("ALL SESSIONS"));
            m_sessionsHeadingLabel->setToolTip(QStringLiteral("Showing sessions across all repositories"));
        } else if (!repoName.isEmpty()) {
            const QString elided = (repoName.size() > 16) ? repoName.left(15) + QStringLiteral("…") : repoName;
            m_sessionsHeadingLabel->setText(QStringLiteral("SESSIONS · %1").arg(elided.toUpper()));
            m_sessionsHeadingLabel->setToolTip(QStringLiteral("Showing sessions for repository: %1").arg(m_activeWorkspaceKey));
        } else {
            m_sessionsHeadingLabel->setText(QStringLiteral("SESSIONS"));
            m_sessionsHeadingLabel->setToolTip(QStringLiteral("Open a repository or folder to view its saved sessions"));
        }
    }

    const QVector<KateCopilotSessions::SessionSummary> sessions = noRepoSelected
        ? QVector<KateCopilotSessions::SessionSummary>()
        : m_sessionStore.listSessions(wsFilter);
    const QString filter = m_sessionFilterEdit ? m_sessionFilterEdit->text().trimmed().toLower() : QString();

    const QSignalBlocker sb(m_sessionsList);
    m_sessionsList->clear();

    QListWidgetItem *activeItem = nullptr;
    int shown = 0;
    for (const auto &s : sessions) {
        const QString wsName = s.workspace.isEmpty() ? QString() : QFileInfo(s.workspace).fileName();
        if (!filter.isEmpty()) {
            const bool match = s.title.toLower().contains(filter)
                || s.summary.toLower().contains(filter)
                || s.files.join(QLatin1Char(' ')).toLower().contains(filter)
                || wsName.toLower().contains(filter)
                || s.model.toLower().contains(filter);
            if (!match) {
                continue;
            }
        }

        const bool isActive = (!m_currentSessionId.isEmpty() && s.id == m_currentSessionId);
        auto *item = new QListWidgetItem(m_sessionsList);
        item->setData(RoleSessionId, s.id);
        item->setData(RoleSessionTitle, s.title);
        item->setData(RoleSessionSummary, s.summary);
        item->setData(RoleSessionFiles, s.files);
        const QString rel = KateCopilotSessions::SessionStore::formatRelativeTime(s.updatedAt);
        const QString msgTxt = (s.messageCount == 1) ? QStringLiteral("1 msg") : QStringLiteral("%1 msgs").arg(s.messageCount);
        const QString sub = rel.isEmpty() ? msgTxt : QStringLiteral("%1 · %2").arg(rel, msgTxt);
        item->setData(RoleSessionSubtitle, sub);
        // Only show repo badge when viewing All repos (in single-repo view the header already shows it)
        item->setData(RoleSessionWorkspace, m_showAllReposSessions ? wsName : QString());
        item->setData(RoleSessionAdded, s.totalAdded);
        item->setData(RoleSessionRemoved, s.totalRemoved);
        item->setData(RoleSessionActive, isActive);

        QString tip = s.title;
        if (!s.summary.isEmpty()) {
            tip.append(QStringLiteral("\n\n%1").arg(s.summary));
        }
        if (s.totalAdded > 0 || s.totalRemoved > 0) {
            tip.append(QStringLiteral("\n\nEdited: +%1 / -%2 lines").arg(s.totalAdded).arg(s.totalRemoved));
        }
        if (!s.files.isEmpty()) {
            tip.append(QStringLiteral("\n\nFiles: %1").arg(s.files.join(QStringLiteral(", "))));
        }
        if (!s.model.isEmpty()) {
            tip.append(QStringLiteral("\nModel: %1").arg(s.model));
        }
        if (!s.workspace.isEmpty()) {
            tip.append(QStringLiteral("\nRepository: %1").arg(s.workspace));
        }
        item->setToolTip(tip);
        if (isActive) {
            activeItem = item;
        }
        ++shown;
    }

    if (activeItem) {
        m_sessionsList->setCurrentItem(activeItem);
    } else {
        m_sessionsList->setCurrentRow(-1);
        m_sessionsList->clearSelection();
    }
    if (m_sessionsList->viewport()) {
        m_sessionsList->viewport()->update();
    }

    m_sessionsList->setVisible(shown > 0);
    if (m_sessionsEmptyLabel) {
        m_sessionsEmptyLabel->setVisible(shown == 0);
        if (noRepoSelected) {
            m_sessionsEmptyLabel->setText(
                QStringLiteral("Select a repository or open a project file to see its saved sessions.\n\n"
                               "Or click \"All\" above to view sessions from every repository."));
        } else if (!filter.isEmpty()) {
            m_sessionsEmptyLabel->setText(QStringLiteral("No sessions match \"%1\".").arg(filter));
        } else if (!m_showAllReposSessions && !repoName.isEmpty()) {
            m_sessionsEmptyLabel->setText(QStringLiteral("No sessions in %1 yet.\nSend a message to start one.").arg(repoName));
        } else {
            m_sessionsEmptyLabel->setText(QStringLiteral("No saved sessions yet.\nSend a message to create one."));
        }
    }
    if (m_sessionsBtn) {
        const QString label = sessions.isEmpty()
            ? QStringLiteral("Sessions")
            : QStringLiteral("Sessions (%1)").arg(sessions.size());
        m_sessionsBtn->setText(label);
        if (noRepoSelected) {
            m_sessionsBtn->setToolTip(QStringLiteral("Select a repository or open a file to view its chat sessions"));
        } else {
            m_sessionsBtn->setToolTip(
                sessions.isEmpty()
                    ? QStringLiteral("Show or hide saved chat sessions")
                    : QStringLiteral("Show or hide saved chat sessions (%1 in %2)")
                          .arg(sessions.size())
                          .arg((!m_showAllReposSessions && !repoName.isEmpty()) ? repoName : QStringLiteral("all repos")));
        }
    }
}

void ChatWidget::onSessionItemClicked(QListWidgetItem *item)
{
    if (!item) {
        return;
    }
    const QString id = item->data(RoleSessionId).toString();
    if (id.isEmpty() || id == m_currentSessionId) {
        return;
    }

    // Update visual active highlight immediately before mouseRelease finishes
    if (m_sessionsList) {
        const QSignalBlocker sb(m_sessionsList);
        for (int row = 0; row < m_sessionsList->count(); ++row) {
            if (QListWidgetItem *it = m_sessionsList->item(row)) {
                it->setData(RoleSessionActive, it->data(RoleSessionId).toString() == id);
            }
        }
        m_sessionsList->setCurrentItem(item);
        if (m_sessionsList->viewport()) {
            m_sessionsList->viewport()->update();
        }
    }

    // Load on next event loop tick so QListWidget completes click handling before any list refresh
    QTimer::singleShot(0, this, [this, id]() {
        loadSessionById(id);
        if (!m_fullPageMode && width() < 560 && m_sessionsBtn && m_sessionsBtn->isChecked()) {
            m_sessionsBtn->setChecked(false);
        }
    });
}

void ChatWidget::onSessionContextMenu(const QPoint &pos)
{
    if (!m_sessionsList) {
        return;
    }
    QListWidgetItem *item = m_sessionsList->itemAt(pos);
    if (!item) {
        return;
    }
    const QString id = item->data(RoleSessionId).toString();
    if (id.isEmpty()) {
        return;
    }

    QMenu menu(this);
    QAction *openAct = menu.addAction(QIcon::fromTheme(QStringLiteral("document-open")), QStringLiteral("Open session"));
    QAction *renameAct = menu.addAction(QIcon::fromTheme(QStringLiteral("edit-rename")), QStringLiteral("Rename…"));
    menu.addSeparator();
    QAction *deleteAct = menu.addAction(QIcon::fromTheme(QStringLiteral("edit-delete")), QStringLiteral("Delete session"));

    connect(openAct, &QAction::triggered, this, [this, id]() { loadSessionById(id); });
    connect(renameAct, &QAction::triggered, this, [this, id]() { onRenameSession(id); });
    connect(deleteAct, &QAction::triggered, this, [this, id]() { onDeleteSession(id); });
    menu.exec(m_sessionsList->viewport()->mapToGlobal(pos));
}

void ChatWidget::onRenameSession(const QString &sessionId)
{
    if (sessionId.isEmpty()) {
        return;
    }
    QString currentTitle = (sessionId == m_currentSessionId) ? m_currentSessionTitle : QString();
    if (currentTitle.isEmpty()) {
        KateCopilotSessions::SessionData data;
        if (m_sessionStore.loadSession(sessionId, data)) {
            currentTitle = data.meta.title;
        }
    }
    bool ok = false;
    const QString next = QInputDialog::getText(
        this, QStringLiteral("Rename Chat Session"), QStringLiteral("Session title:"), QLineEdit::Normal, currentTitle, &ok);
    if (!ok || next.trimmed().isEmpty()) {
        return;
    }
    if (m_sessionStore.renameSession(sessionId, next.trimmed())) {
        if (sessionId == m_currentSessionId) {
            m_currentSessionTitle = next.trimmed().left(90);
            updateSessionTitleDisplay();
        }
        refreshSessionsList();
    }
}

void ChatWidget::onDeleteSession(const QString &sessionId)
{
    if (sessionId.isEmpty()) {
        return;
    }
    m_sessionStore.deleteSession(sessionId);
    if (sessionId == m_currentSessionId) {
        m_currentSessionId.clear();
        m_currentSessionTitle.clear();
        m_currentSessionWorkspace.clear();
        m_currentSessionCreatedAt = 0;
        m_history.clear();
        m_codeBlocks.clear();
        const QString wsFilter = m_showAllReposSessions ? QString() : m_activeWorkspaceKey;
        const auto remaining = m_sessionStore.listSessions(wsFilter);
        if (!remaining.isEmpty()) {
            loadSessionById(remaining.first().id);
            return;
        }
        m_sessionStore.setLastActiveSessionId(QString(), m_activeWorkspaceKey);
        updateSessionTitleDisplay();
        updateContextFooter();
        renderConversation(true);
    }
    refreshSessionsList();
}

void ChatWidget::updateSessionTitleDisplay()
{
    if (m_sessionTitleLabel) {
        if (!m_currentSessionTitle.isEmpty() && m_fullPageMode) {
            const QString shown = (m_currentSessionTitle.size() > 48)
                ? m_currentSessionTitle.left(47) + QStringLiteral("…")
                : m_currentSessionTitle;
            m_sessionTitleLabel->setText(shown);
            m_sessionTitleLabel->setToolTip(m_currentSessionTitle);
            m_sessionTitleLabel->setVisible(true);
        } else {
            m_sessionTitleLabel->setVisible(false);
        }
    }
    Q_EMIT sessionTitleChanged(m_currentSessionTitle);
}

void ChatWidget::setStreamingUi(bool streaming)
{
    m_streaming = streaming;
    if (streaming) {
        const auto ep = KateCopilotUI::EditorPalette::fromEditor(palette());
        const QColor stopBg = ep.errorFg;
        const QColor stopHover = ep.isDark ? stopBg.lighter(112) : stopBg.darker(110);
        m_sendBtn->setText(QStringLiteral("Stop"));
        m_sendBtn->setIcon(QIcon::fromTheme(QStringLiteral("process-stop")));
        m_sendBtn->setStyleSheet(QStringLiteral(
                                     "QPushButton { background-color: %1; color: #ffffff; border: none; border-radius: 6px; padding: 5px 14px; font-weight: 600; }"
                                     "QPushButton:hover { background-color: %2; }")
                                     .arg(stopBg.name(), stopHover.name()));
    } else {
        m_sendBtn->setText(QStringLiteral("Send"));
        m_sendBtn->setIcon(QIcon::fromTheme(QStringLiteral("document-send")));
        applyThemePolish();
    }
}

QString ChatWidget::currentWorkspaceDir() const
{
    if (!m_mainWindow) {
        return QDir::homePath();
    }

    auto resolveRepoRoot = [](const QString &startDir) -> QString {
        if (startDir.isEmpty()) {
            return QString();
        }
        // Pass 1: always prefer the enclosing .git root (handles monorepos & nested subpackages like repo/lang/pyproject.toml)
        QDir gitDir(startDir);
        for (int depth = 0; depth < 12; ++depth) {
            if (gitDir.exists(QStringLiteral(".git"))) {
                return QDir::cleanPath(gitDir.absolutePath());
            }
            if (!gitDir.cdUp()) {
                break;
            }
        }
        // Pass 2: fallback to project manifest root when not inside a git repository
        QDir manifestDir(startDir);
        for (int depth = 0; depth < 8; ++depth) {
            if (manifestDir.exists(QStringLiteral("CMakeLists.txt"))
                || manifestDir.exists(QStringLiteral("package.json"))
                || manifestDir.exists(QStringLiteral("pyproject.toml"))
                || manifestDir.exists(QStringLiteral("Cargo.toml"))
                || manifestDir.exists(QStringLiteral("go.mod"))
                || manifestDir.exists(QStringLiteral("setup.py"))) {
                return QDir::cleanPath(manifestDir.absolutePath());
            }
            if (!manifestDir.cdUp()) {
                break;
            }
        }
        return QDir::cleanPath(startDir);
    };

    KTextEditor::View *activeView = contextEditorView();
    KTextEditor::Document *activeDoc = activeView ? activeView->document() : nullptr;
    if (activeDoc && !activeDoc->url().toLocalFile().isEmpty()) {
        return resolveRepoRoot(QFileInfo(activeDoc->url().toLocalFile()).absolutePath());
    }

    // Fallback to open File Explorer or Kate Project folder when no local file is active
    if (QObject *expView = m_mainWindow->pluginView(QStringLiteral("katefileexplorerplugin"))) {
        const QString root = expView->property("rootPath").toString();
        if (!root.isEmpty() && QFileInfo(root).isDir()) {
            return resolveRepoRoot(root);
        }
    }
    if (QObject *projView = m_mainWindow->pluginView(QStringLiteral("kateprojectplugin"))) {
        const QString base = projView->property("projectBaseDir").toString();
        if (!base.isEmpty() && QFileInfo(base).isDir()) {
            return resolveRepoRoot(base);
        }
    }
    return QDir::homePath();
}

QJsonObject ChatWidget::buildEditorContext(QVector<ContextBadgeItem> *contextItemsOut,
                                           SelectionSnapshot *usedSelectionOut) const
{
    QJsonObject ctx;
    QVector<ContextBadgeItem> items;
    if (!m_mainWindow) {
        return ctx;
    }

    KTextEditor::View *activeView = contextEditorView();
    KTextEditor::Document *activeDoc = activeView ? activeView->document() : nullptr;

    const QString wsDir = currentWorkspaceDir();
    const bool hasRepoDir = !wsDir.isEmpty() && wsDir != QDir::homePath();
    if (hasRepoDir || (activeDoc && !activeDoc->url().toLocalFile().isEmpty())) {
        ctx.insert(QStringLiteral("workspace_dir"), wsDir);
    }
    ctx.insert(QStringLiteral("repo_access"), m_repoAccess);

    if (m_includeSelection) {
        const SelectionSnapshot sel = effectiveSelection();
        if (sel.isValid()) {
            QJsonObject selObj;
            selObj.insert(QStringLiteral("text"), sel.text);
            selObj.insert(QStringLiteral("language"), sel.language);
            selObj.insert(QStringLiteral("filename"), sel.filename);
            selObj.insert(QStringLiteral("path"), sel.path);
            selObj.insert(QStringLiteral("start_line"), sel.startLine);
            selObj.insert(QStringLiteral("end_line"), sel.endLine);
            if (sel.range.isValid()) {
                selObj.insert(QStringLiteral("start_col"), sel.range.start().column() + 1);
                selObj.insert(QStringLiteral("end_col"), sel.range.end().column() + 1);
            }
            ctx.insert(QStringLiteral("selection"), selObj);
            items.append({QStringLiteral("selection"), formatSelectionSummary(sel)});
            if (usedSelectionOut) {
                *usedSelectionOut = sel;
            }
        }
    }

    if (m_includeActiveFile && activeView && activeDoc) {
        QJsonObject fileObj;
        fileObj.insert(QStringLiteral("filename"), activeDoc->documentName());
        fileObj.insert(QStringLiteral("path"), activeDoc->url().toLocalFile());
        fileObj.insert(QStringLiteral("language"), activeDoc->highlightingMode());
        fileObj.insert(QStringLiteral("cursor_line"), activeView->cursorPosition().line() + 1);
        fileObj.insert(QStringLiteral("content"), activeDoc->text());
        ctx.insert(QStringLiteral("active_file"), fileObj);
        items.append({QStringLiteral("file"), activeDoc->documentName()});
    }

    if (!m_attachedFilePaths.isEmpty()) {
        QHash<QString, KTextEditor::Document *> openByPath;
        for (KTextEditor::View *v : m_mainWindow->views()) {
            if (KTextEditor::Document *d = v ? v->document() : nullptr) {
                const QString lp = d->url().toLocalFile();
                if (!lp.isEmpty()) {
                    openByPath.insert(lp, d);
                }
            }
        }

        QJsonArray openFiles;
        const QString activePath = activeDoc ? activeDoc->url().toLocalFile() : QString();
        for (const QString &filePath : m_attachedFilePaths) {
            if (filePath.isEmpty() || (m_includeActiveFile && filePath == activePath)) {
                continue;
            }
            QString filename = QFileInfo(filePath).fileName();
            QString lang;
            QString content;
            if (KTextEditor::Document *openDoc = openByPath.value(filePath, nullptr)) {
                filename = openDoc->documentName();
                lang = openDoc->highlightingMode();
                content = openDoc->text().left(12000);
            } else {
                QFile f(filePath);
                if (!f.open(QIODevice::ReadOnly)) {
                    continue;
                }
                lang = languageFromExtension(filePath);
                content = QString::fromUtf8(f.read(24000)).left(12000);
            }
            QJsonObject fObj;
            fObj.insert(QStringLiteral("filename"), filename);
            fObj.insert(QStringLiteral("path"), filePath);
            fObj.insert(QStringLiteral("language"), lang);
            fObj.insert(QStringLiteral("content"), content);
            openFiles.append(fObj);
            items.append({QStringLiteral("file"), filename});
            if (openFiles.size() >= 6) {
                break;
            }
        }
        if (!openFiles.isEmpty()) {
            ctx.insert(QStringLiteral("open_files"), openFiles);
        }
    }

    if (m_chkAgentWrite && m_chkAgentWrite->isChecked()) {
        ctx.insert(QStringLiteral("agent_write"), true);
        items.append({QStringLiteral("agent"), QStringLiteral("Agent (direct edit)")});
    }

    if (contextItemsOut) {
        *contextItemsOut = items;
    }
    return ctx;
}

void ChatWidget::onSendOrStop()
{
    if (m_streaming) {
        m_renderTimer.stop();
        m_client->cancelChatStream();
        resetStreamingState();
        setStreamingUi(false);
        saveCurrentSession();
        updateContextFooter();
        renderConversation(false);
        return;
    }

    const QString userText = m_input->toPlainText().trimmed();
    if (userText.isEmpty()) {
        return;
    }

    QVector<ContextBadgeItem> contextItems;
    SelectionSnapshot usedSel;
    const QJsonObject ctx = buildEditorContext(&contextItems, &usedSel);
    if (usedSel.isValid()) {
        m_lastSentSelection = usedSel;
    }

    m_input->clear();
    m_history.append({QStringLiteral("user"), userText, contextItems, QString()});
    saveCurrentSession();

    static const QRegularExpression stripThinkRe(QStringLiteral("<think>[\\s\\S]*?(?:</think>|$)"));
    QJsonArray messages;
    for (const ChatTurn &turn : m_history) {
        if (turn.role == QStringLiteral("user") || turn.role == QStringLiteral("assistant")) {
            QString cleanContent = turn.content;
            if (turn.role == QStringLiteral("assistant")) {
                cleanContent.remove(stripThinkRe);
                cleanContent = cleanContent.trimmed();
            }
            if (cleanContent.isEmpty() && turn.role == QStringLiteral("assistant")) {
                continue;
            }
            QJsonObject m;
            m.insert(QStringLiteral("role"), turn.role);
            m.insert(QStringLiteral("content"), cleanContent);
            messages.append(m);
        }
    }

    const QString modelTag = m_modelCombo ? m_modelCombo->currentText().trimmed() : QString();
    m_history.append({QStringLiteral("assistant"), QString(), {}, modelTag});
    resetStreamingState();
    setStreamingUi(true);
    snapshotOpenDocsForAgent();
    renderConversation(true);

    m_client->startChatStream(messages, ctx);
}

void ChatWidget::snapshotOpenDocsForAgent()
{
    m_preAgentDocSnapshots.clear();
    m_agentTurnReportedPaths.clear();
    if (!m_chkAgentWrite || !m_chkAgentWrite->isChecked() || !m_mainWindow) {
        return;
    }
    for (KTextEditor::View *v : m_mainWindow->views()) {
        if (KTextEditor::Document *doc = v ? v->document() : nullptr) {
            const QString lp = doc->url().toLocalFile();
            if (lp.isEmpty()) {
                continue;
            }
            const QString canon = QFileInfo(lp).canonicalFilePath();
            const QString key = canon.isEmpty() ? QDir::cleanPath(lp) : canon;
            if (!m_preAgentDocSnapshots.contains(key)) {
                m_preAgentDocSnapshots.insert(key, doc->text());
            }
        }
    }
}

void ChatWidget::onAgentEditReceived(const AgentFileEdit &edit)
{
    if (!m_agentReview || edit.path.isEmpty()) {
        return;
    }
    const QString canon = QFileInfo(edit.path).canonicalFilePath();
    const QString normPath = canon.isEmpty() ? QDir::cleanPath(edit.path) : canon;
    m_agentTurnReportedPaths.insert(normPath);

    // Record persistent file diff snapshot on the active assistant turn so Diff stays inspectable even in saved sessions
    if (!m_history.isEmpty() && m_history.last().role == QStringLiteral("assistant")) {
        auto &diffs = m_history.last().fileDiffs;
        bool merged = false;
        for (auto &d : diffs) {
            const QString dc = QFileInfo(d.path).canonicalFilePath();
            if ((dc.isEmpty() ? QDir::cleanPath(d.path) : dc) == normPath) {
                d.updatedText = edit.updatedText;
                if (!edit.relPath.isEmpty()) {
                    d.relPath = edit.relPath;
                }
                d.startLine = qMin(d.startLine, edit.startLine);
                d.endLine = qMax(d.endLine, edit.endLine);
                d.addedLines += edit.addedLines;
                d.removedLines += edit.removedLines;
                merged = true;
                break;
            }
        }
        if (!merged) {
            KateCopilotSessions::StoredFileDiff fd;
            fd.path = normPath;
            fd.relPath = edit.relPath.isEmpty() ? QFileInfo(normPath).fileName() : edit.relPath;
            fd.existedBefore = edit.existedBefore;
            fd.startLine = edit.startLine;
            fd.endLine = edit.endLine;
            fd.addedLines = edit.addedLines;
            fd.removedLines = edit.removedLines;
            fd.originalText = edit.originalText;
            fd.updatedText = edit.updatedText;
            diffs.append(fd);
        }
    }

    // Focus editor immediately in sidebar mode so the user sees the green diff + Keep/Undo bar live
    m_agentReview->recordAgentEdit(edit, !m_fullPageMode);
    updateContextFooter();
}

void ChatWidget::reconcileExternalAgentEdits()
{
    if (!m_chkAgentWrite || !m_chkAgentWrite->isChecked() || !m_agentReview || m_preAgentDocSnapshots.isEmpty()) {
        return;
    }
    // Catch files modified by external CLI agents (e.g. GitHub Copilot CLI) that didn't emit SSE agent_edit
    for (auto it = m_preAgentDocSnapshots.constBegin(); it != m_preAgentDocSnapshots.constEnd(); ++it) {
        const QString &pathKey = it.key();
        if (m_agentTurnReportedPaths.contains(pathKey)) {
            continue;
        }
        QFile f(pathKey);
        if (!f.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QString diskText = QString::fromUtf8(f.readAll());
        if (diskText != it.value()) {
            AgentFileEdit edit;
            edit.path = pathKey;
            edit.relPath = QFileInfo(pathKey).fileName();
            edit.existedBefore = true;
            edit.originalText = it.value();
            edit.updatedText = diskText;
            m_agentReview->recordAgentEdit(edit, !m_fullPageMode);
        }
    }
    m_preAgentDocSnapshots.clear();
    m_agentTurnReportedPaths.clear();
}

void ChatWidget::refreshAgentReviewStrip()
{
    if (!m_agentReviewStrip || !m_agentReviewLayout || !m_agentReview) {
        return;
    }

    // Clear previous strip rows cleanly (note: QLayout inherits QLayoutItem, so delete l once!)
    while (QLayoutItem *item = m_agentReviewLayout->takeAt(0)) {
        if (QLayout *l = item->layout()) {
            while (QLayoutItem *sub = l->takeAt(0)) {
                if (QWidget *sw = sub->widget()) {
                    sw->deleteLater();
                }
                delete sub;
            }
            delete l;
        } else {
            if (QWidget *w = item->widget()) {
                w->deleteLater();
            }
            delete item;
        }
    }

    const auto pending = m_agentReview->pendingSummaries();
    if (pending.isEmpty()) {
        m_agentReviewStrip->setVisible(false);
        return;
    }

    const auto ep = KateCopilotUI::EditorPalette::fromEditor(palette());
    const QColor keepFg = (ep.successFg.lightness() > 135) ? QColor(QStringLiteral("#0b0f17")) : QColor(Qt::white);

    m_agentReviewStrip->setStyleSheet(
        QStringLiteral(
            "QFrame#copilotAgentReviewStrip { background-color: %1; border: 1px solid %2; border-radius: 8px; }"
            "QPushButton#reviewFileLink { background: transparent; color: %3; border: none; text-align: left; padding: 2px 3px; font-size: 11px; font-weight: 600; }"
            "QPushButton#reviewFileLink:hover { color: %4; text-decoration: underline; }"
            "QPushButton#reviewMiniDiff { background-color: %5; color: %3; border: 1px solid %6; border-radius: 5px; padding: 2px 7px; font-size: 10px; font-weight: 600; }"
            "QPushButton#reviewMiniDiff:hover { background-color: %7; border-color: %2; color: %4; }"
            "QPushButton#reviewMiniKeep { background-color: %8; color: %9; border: none; border-radius: 5px; padding: 2px 8px; font-size: 10px; font-weight: 700; }"
            "QPushButton#reviewMiniKeep:hover { background-color: %10; }"
            "QPushButton#reviewMiniUndo { background-color: %11; color: %12; border: 1px solid %13; border-radius: 5px; padding: 2px 7px; font-size: 10px; font-weight: 600; }"
            "QPushButton#reviewMiniUndo:hover { background-color: %12; color: #ffffff; }")
            .arg(ep.cardBg.name(),
                 ep.accentBorder.name(),
                 ep.editorFg.name(),
                 ep.accentText.name(),
                 ep.inputBg.name(),
                 ep.strongBorder.name(),
                 ep.accentSoftBg.name(),
                 ep.successFg.name(),
                 keepFg.name(),
                 ep.isDark ? ep.successFg.lighter(112).name() : ep.successFg.darker(110).name(),
                 ep.errorBg.name(),
                 ep.errorFg.name(),
                 ep.errorBorder.name()));

    // Header row: "✦ N file(s) changed" + Keep All / Undo All
    auto *hdrRow = new QHBoxLayout();
    hdrRow->setContentsMargins(0, 0, 0, 2);
    hdrRow->setSpacing(5);

    const QString countText = (pending.size() == 1)
        ? QStringLiteral("<span style=\"color:%1; font-weight:700;\">✦ 1 file edited</span>")
              .arg(ep.accentText.name())
        : QStringLiteral("<span style=\"color:%1; font-weight:700;\">✦ %2 files edited</span>")
              .arg(ep.accentText.name())
              .arg(pending.size());
    auto *hdrLbl = new QLabel(countText, m_agentReviewStrip);
    hdrLbl->setStyleSheet(QStringLiteral("font-size: 11px;"));
    hdrRow->addWidget(hdrLbl, 1);

    auto *keepAllBtn = new QPushButton(pending.size() == 1 ? QStringLiteral("✓ Keep") : QStringLiteral("✓ Keep All"), m_agentReviewStrip);
    keepAllBtn->setObjectName(QStringLiteral("reviewMiniKeep"));
    connect(keepAllBtn, &QPushButton::clicked, m_agentReview, &AgentReviewManager::keepAll);
    hdrRow->addWidget(keepAllBtn);

    auto *undoAllBtn = new QPushButton(pending.size() == 1 ? QStringLiteral("↩ Undo") : QStringLiteral("↩ Undo All"), m_agentReviewStrip);
    undoAllBtn->setObjectName(QStringLiteral("reviewMiniUndo"));
    connect(undoAllBtn, &QPushButton::clicked, m_agentReview, &AgentReviewManager::undoAll);
    hdrRow->addWidget(undoAllBtn);

    m_agentReviewLayout->addLayout(hdrRow);

    // Per-file rows
    for (const auto &s : pending) {
        auto *row = new QHBoxLayout();
        row->setContentsMargins(0, 1, 0, 1);
        row->setSpacing(5);

        auto *fileBtn = new QPushButton(QIcon(QStringLiteral(":/icons/copilot-file.svg")),
                                        QFileInfo(s.path).fileName(),
                                        m_agentReviewStrip);
        fileBtn->setObjectName(QStringLiteral("reviewFileLink"));
        fileBtn->setIconSize(QSize(12, 12));
        fileBtn->setCursor(Qt::PointingHandCursor);
        fileBtn->setToolTip(QStringLiteral("Jump to changes in %1").arg(s.relPath));
        const QString p = s.path;
        connect(fileBtn, &QPushButton::clicked, this, [this, p]() {
            if (m_agentReview) {
                m_agentReview->focusFile(p);
            }
        });
        row->addWidget(fileBtn, 1);

        auto *statLbl = new QLabel(
            QStringLiteral("<span style=\"color:%1; font-weight:600;\">+%2</span>&nbsp;<span style=\"color:%3; font-weight:600;\">-%4</span>")
                .arg(ep.successFg.name())
                .arg(s.addedLines)
                .arg(ep.errorFg.name())
                .arg(s.removedLines),
            m_agentReviewStrip);
        statLbl->setStyleSheet(QStringLiteral("font-size: 10px;"));
        row->addWidget(statLbl);

        auto *diffBtn = new QPushButton(QStringLiteral("Diff"), m_agentReviewStrip);
        diffBtn->setObjectName(QStringLiteral("reviewMiniDiff"));
        connect(diffBtn, &QPushButton::clicked, this, [this, p]() {
            if (m_agentReview) {
                m_agentReview->showDiffDialog(p, this);
            }
        });
        row->addWidget(diffBtn);

        if (pending.size() > 1) {
            auto *kBtn = new QPushButton(QStringLiteral("✓"), m_agentReviewStrip);
            kBtn->setObjectName(QStringLiteral("reviewMiniKeep"));
            kBtn->setToolTip(QStringLiteral("Keep changes in %1").arg(s.relPath));
            connect(kBtn, &QPushButton::clicked, this, [this, p]() {
                if (m_agentReview) {
                    m_agentReview->keepFile(p);
                }
            });
            row->addWidget(kBtn);

            auto *uBtn = new QPushButton(QStringLiteral("↩"), m_agentReviewStrip);
            uBtn->setObjectName(QStringLiteral("reviewMiniUndo"));
            uBtn->setToolTip(QStringLiteral("Undo changes in %1").arg(s.relPath));
            connect(uBtn, &QPushButton::clicked, this, [this, p]() {
                if (m_agentReview) {
                    m_agentReview->undoFile(p);
                }
            });
            row->addWidget(uBtn);
        }

        m_agentReviewLayout->addLayout(row);
    }

    m_agentReviewStrip->setVisible(true);
}

void ChatWidget::resetStreamingState()
{
    m_streamDocReady = false;
    m_streamCommittedChars = 0;
    m_streamLiveRow = -1;
    m_streamLastTailHtml.clear();
    m_smoothScrollActive = false;
    m_smoothScrollTimer.stop();
    m_thinkAnimTimer.stop();
    m_thinkAnimFrame = 0;
}

bool ChatWidget::isCurrentlyThinking() const
{
    if (!m_streaming || m_history.isEmpty() || m_history.last().role != QStringLiteral("assistant")) {
        return false;
    }
    const QString &raw = m_history.last().content;
    if (raw.trimmed().isEmpty()) {
        return true; // Waiting for first token (prefill / tool setup)
    }
    const int lastOpen = raw.lastIndexOf(QLatin1String("<think>"));
    const int lastClose = raw.lastIndexOf(QLatin1String("</think>"));
    return lastOpen >= 0 && lastOpen > lastClose;
}

void ChatWidget::startSmoothScrollToBottom()
{
    auto *bar = m_transcript ? m_transcript->verticalScrollBar() : nullptr;
    if (!bar) {
        return;
    }
    const int diff = bar->maximum() - bar->value();
    if (diff <= 4) {
        m_programmaticScroll = true;
        bar->setValue(bar->maximum());
        m_programmaticScroll = false;
        m_smoothScrollActive = false;
        m_smoothScrollTimer.stop();
        return;
    }
    m_smoothScrollActive = true;
    if (!m_smoothScrollTimer.isActive()) {
        m_smoothScrollTimer.start();
    }
}

namespace {

void populateStreamCell(QTextTableCell cell,
                        const QString &innerHtml,
                        const KateCopilotUI::EditorPalette &ep,
                        bool isTailRow)
{
    if (!cell.isValid()) {
        return;
    }
    QTextTableCellFormat cellFmt = cell.format().toTableCellFormat();
    cellFmt.setBorder(0.0);
    cellFmt.setBorderStyle(QTextFrameFormat::BorderStyle_None);
    cellFmt.setLeftPadding(11.0);
    cellFmt.setRightPadding(11.0);
    cellFmt.setTopPadding(0.0);
    cellFmt.setBottomPadding(isTailRow ? 9.0 : 2.0);
    cellFmt.setBackground(ep.cardBg);
    cell.setFormat(cellFmt);

    const QString wrapped = QStringLiteral("<div style=\"font-size:13px; color:%1;\">%2</div>")
                                .arg(ep.editorFg.name(), innerHtml);
    QTextCursor cur = cell.firstCursorPosition();
    cur.insertHtml(wrapped);

    // Collapse empty spacer blocks Qt inserts around nested <table> elements inside a cell
    const QTextBlock firstBlk = cell.firstCursorPosition().block();
    const QTextBlock lastBlk = cell.lastCursorPosition().block();
    auto shrinkEmptyBlock = [](const QTextBlock &blk) {
        if (blk.isValid() && blk.text().isEmpty() && blk.length() <= 1) {
            QTextCursor c(blk);
            QTextBlockFormat bf = blk.blockFormat();
            bf.setTopMargin(0.0);
            bf.setBottomMargin(0.0);
            bf.setLineHeight(1.0, QTextBlockFormat::FixedHeight);
            c.setBlockFormat(bf);
            QTextCharFormat cf;
            cf.setFontPointSize(1.0);
            c.setCharFormat(cf);
        }
    };
    if (firstBlk != lastBlk) {
        shrinkEmptyBlock(firstBlk);
        shrinkEmptyBlock(lastBlk);
    }
}

} // namespace

void ChatWidget::initStreamingInDocument()
{
    m_streamDocReady = false;
    m_streamCommittedChars = 0;
    m_streamLiveRow = -1;
    m_streamLastTailHtml.clear();

    QTextDocument *doc = m_transcript ? m_transcript->document() : nullptr;
    if (!doc || !doc->rootFrame()) {
        return;
    }

    QTextTable *lastTable = nullptr;
    const auto frames = doc->rootFrame()->childFrames();
    for (QTextFrame *f : frames) {
        if (auto *tbl = qobject_cast<QTextTable *>(f)) {
            lastTable = tbl;
        }
    }
    if (!lastTable || lastTable->rows() < 2 || lastTable->columns() != 1) {
        return;
    }

    m_streamLiveRow = lastTable->rows() - 1;
    m_streamDocReady = true;
    if (isCurrentlyThinking() && !m_thinkAnimTimer.isActive()) {
        m_thinkAnimTimer.start();
    }
}

void ChatWidget::flushStreamingDelta()
{
    if (!m_streaming || !m_streamDocReady || m_history.isEmpty() || m_history.last().role != QStringLiteral("assistant")) {
        return;
    }

    QTextDocument *doc = m_transcript ? m_transcript->document() : nullptr;
    if (!doc || !doc->rootFrame()) {
        return;
    }

    QTextTable *lastTable = nullptr;
    const auto frames = doc->rootFrame()->childFrames();
    for (QTextFrame *f : frames) {
        if (auto *tbl = qobject_cast<QTextTable *>(f)) {
            lastTable = tbl;
        }
    }
    if (!lastTable || m_streamLiveRow < 1 || m_streamLiveRow >= lastTable->rows()) {
        return;
    }

    const int turnIdx = m_history.size() - 1;
    const ChatTurn &turn = m_history.last();
    const QString &raw = turn.content;
    const auto ep = KateCopilotUI::EditorPalette::fromEditor(palette());
    const QString fallbackLang = activeEditorLanguage();

    // 1. Find any newly completed top-level Markdown blocks that can be locked permanently
    const int newCommittedEnd = KateCopilotUI::findCommittedMarkdownEnd(raw, m_streamCommittedChars);
    const bool hasNewCommit = newCommittedEnd > m_streamCommittedChars;
    const QString tailRaw = raw.mid(newCommittedEnd);

    // 2. Render ONLY the live trailing incomplete block with streaming stabilization
    QString tailHtml;
    if (tailRaw.trimmed().isEmpty()) {
        if (newCommittedEnd == 0) {
            tailHtml = KateCopilotUI::renderThinkingStatusHtml(ep, m_thinkAnimFrame);
        } else {
            tailHtml = QStringLiteral("<p style=\"margin:2px 0;\"><span style=\"color:%1;\">▍</span></p>")
                           .arg(ep.accent.name());
        }
    } else {
        const QString stabilized = KateCopilotUI::stabilizeStreamingTail(tailRaw);
        if (stabilized.trimmed().isEmpty()) {
            tailHtml = (newCommittedEnd == 0)
                ? KateCopilotUI::renderThinkingStatusHtml(ep, m_thinkAnimFrame)
                : QStringLiteral("<p style=\"margin:2px 0;\"><span style=\"color:%1;\">▍</span></p>").arg(ep.accent.name());
        } else {
            QStringList dummyBlocks;
            tailHtml = KateCopilotUI::renderMarkdownToHtml(
                stabilized, ep, dummyBlocks, -1, fallbackLang, turnIdx, turn.expandThinking, /*isStreaming=*/true, m_thinkAnimFrame);
        }
    }

    if (isCurrentlyThinking()) {
        if (!m_thinkAnimTimer.isActive()) {
            m_thinkAnimTimer.start();
        }
    } else {
        m_thinkAnimTimer.stop();
    }

    if (!hasNewCommit && tailHtml == m_streamLastTailHtml) {
        return;
    }

    auto *bar = m_transcript->verticalScrollBar();
    const int prevScroll = bar ? bar->value() : 0;
    const bool wasAtBottom = !bar || m_smoothScrollActive || (bar->maximum() - bar->value() <= 48);

    QWidget *vp = m_transcript->viewport();
    if (vp) {
        vp->setUpdatesEnabled(false);
    }

    // 3. Atomic in-place row update: NEVER touches earlier messages or previously committed blocks!
    m_programmaticScroll = true;
    QTextCursor editCur(doc);
    editCur.beginEditBlock();
    if (hasNewCommit) {
        const QString committedSlice = raw.mid(m_streamCommittedChars, newCommittedEnd - m_streamCommittedChars);
        const QString committedHtml = KateCopilotUI::renderMarkdownToHtml(
            committedSlice, ep, m_codeBlocks, m_copiedBlockIndex, fallbackLang, turnIdx, turn.expandThinking, /*isStreaming=*/false);

        if (!committedHtml.trimmed().isEmpty()) {
            lastTable->removeRows(m_streamLiveRow, 1);
            lastTable->appendRows(1);
            populateStreamCell(lastTable->cellAt(m_streamLiveRow, 0), committedHtml, ep, /*isTailRow=*/false);
            ++m_streamLiveRow;

            lastTable->appendRows(1);
            populateStreamCell(lastTable->cellAt(m_streamLiveRow, 0), tailHtml, ep, /*isTailRow=*/true);
        } else {
            lastTable->removeRows(m_streamLiveRow, 1);
            lastTable->appendRows(1);
            populateStreamCell(lastTable->cellAt(m_streamLiveRow, 0), tailHtml, ep, /*isTailRow=*/true);
        }
        m_streamCommittedChars = newCommittedEnd;
    } else {
        lastTable->removeRows(m_streamLiveRow, 1);
        lastTable->appendRows(1);
        populateStreamCell(lastTable->cellAt(m_streamLiveRow, 0), tailHtml, ep, /*isTailRow=*/true);
    }
    editCur.endEditBlock();
    m_streamLastTailHtml = tailHtml;

    if (QAbstractTextDocumentLayout *docLayout = doc->documentLayout()) {
        (void)docLayout->documentSize();
    }
    if (bar) {
        bar->setValue(qMin(prevScroll, bar->maximum()));
    }
    m_programmaticScroll = false;
    if (vp) {
        vp->setUpdatesEnabled(true);
        vp->update();
    }

    if (wasAtBottom && bar) {
        startSmoothScrollToBottom();
    }
}

void ChatWidget::scheduleStreamingRender()
{
    if (!m_renderTimer.isActive()) {
        // Calm cadence: 180ms while inside <think>, 105ms for live rich Markdown
        int intervalMs = 105;
        if (!m_history.isEmpty() && m_history.last().role == QStringLiteral("assistant")) {
            const QString &raw = m_history.last().content;
            const int lastOpen = raw.lastIndexOf(QLatin1String("<think>"));
            const int lastClose = raw.lastIndexOf(QLatin1String("</think>"));
            if (lastOpen >= 0 && lastOpen > lastClose) {
                intervalMs = 180;
            }
        }
        m_renderTimer.setInterval(intervalMs);
        m_renderTimer.start();
    }
}

void ChatWidget::onChatDelta(const QString &delta)
{
    if (!m_streaming) {
        return;
    }
    if (m_history.isEmpty() || m_history.last().role != QStringLiteral("assistant")) {
        const QString modelTag = m_modelCombo ? m_modelCombo->currentText().trimmed() : QString();
        m_history.append({QStringLiteral("assistant"), delta, {}, modelTag});
    } else {
        m_history.last().content.append(delta);
    }
    scheduleStreamingRender();
}

void ChatWidget::onChatFinished()
{
    if (!m_streaming) {
        return;
    }
    m_renderTimer.stop();
    resetStreamingState();
    setStreamingUi(false);
    saveCurrentSession();
    reconcileExternalAgentEdits();
    updateContextFooter();
    renderConversation(false);
}

void ChatWidget::onChatError(const QString &error)
{
    if (!m_streaming) {
        return;
    }
    m_renderTimer.stop();
    resetStreamingState();
    setStreamingUi(false);
    if (!m_history.isEmpty() && m_history.last().role == QStringLiteral("assistant") && m_history.last().content.isEmpty()) {
        m_history.removeLast();
    }
    m_history.append({QStringLiteral("error"), error, {}, QString()});
    saveCurrentSession();
    renderConversation(true);
}

void ChatWidget::renderConversation(bool forceScrollBottom)
{
    const bool wasGlidingBottom = m_smoothScrollActive;
    resetStreamingState();

    auto *bar = m_transcript->verticalScrollBar();
    const int prevScroll = bar ? bar->value() : 0;
    const bool wasAtBottom = !bar || wasGlidingBottom || (bar->maximum() - bar->value() <= 48);

    m_codeBlocks.clear();
    const auto ep = KateCopilotUI::EditorPalette::fromEditor(palette());
    const QString fallbackLang = activeEditorLanguage();

    QString html = QStringLiteral(
                       "<html><body style=\"margin:2px; font-size:13px; color:%1; background-color:%2;\">")
                       .arg(ep.editorFg.name(), ep.editorBg.name());

    const QString userBg = ep.userBg.name();
    const QString userBorder = ep.userBorder.name();
    const QString asstBg = ep.cardBg.name();
    const QString asstBorder = ep.border.name();
    const QString badgeCol = ep.accentText.name();
    const QString accentCol = ep.accent.name();
    const QString mutedCol = ep.mutedFg.name();
    const QString chipBg = ep.inlineCodeBg.name();
    const QString errBg = ep.errorBg.name();
    const QString errBorder = ep.errorBorder.name();
    const QString errFg = ep.errorFg.name();
    const QString kbdStyle = QStringLiteral(
                                 "background-color:%1; color:%2; font-family:'%3',monospace; font-size:11px; font-weight:600;")
                                 .arg(ep.inlineCodeBg.name(), ep.inlineCodeFg.name(), ep.monoFont.family());

    if (m_history.isEmpty()) {
        html.append(QStringLiteral(
                        "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
                        "style=\"margin-top:6px; border:1px solid %1; background-color:%2;\">"
                        "<tr><td style=\"padding:11px 13px;\">"
                        "<p style=\"margin:0 0 5px 0; font-size:14px; font-weight:700; color:%3;\">"
                        "<img src=\"copilot-icon://bot\" width=\"15\" height=\"15\" style=\"vertical-align:middle;\"/>&nbsp; Kate Copilot ready</p>"
                        "<p style=\"margin:0 0 6px 0; font-size:11.5px; color:%4; line-height:1.45;\">"
                        "Theme: <b style=\"color:%5;\">%6</b> · "
                        "<code style=\"%7\">&nbsp;Ctrl+Alt+I&nbsp;</code> Inline Edit · "
                        "<code style=\"%7\">&nbsp;Tab&nbsp;</code> Ghost text · "
                        "<code style=\"%7\">&nbsp;Ctrl+Alt+Shift+K&nbsp;</code> Full Page"
                        "</p></td></tr></table>")
                        .arg(asstBorder, asstBg, badgeCol, mutedCol, ep.editorFg.name(), ep.themeName.toHtmlEscaped(), kbdStyle));
    } else {
        for (int tIdx = 0; tIdx < m_history.size(); ++tIdx) {
            ChatTurn &turn = m_history[tIdx];
            const bool isActiveStreamingTurn = m_streaming && (tIdx == m_history.size() - 1) && (turn.role == QStringLiteral("assistant"));
            if (turn.role == QStringLiteral("user")) {
                QString badgeHtml;
                if (!turn.contextItems.isEmpty()) {
                    QStringList pills;
                    for (const ContextBadgeItem &ci : turn.contextItems) {
                        if (ci.kind == QStringLiteral("file")) {
                            pills.append(QStringLiteral(
                                             "<span style=\"background-color:%1; color:%2; font-size:11px;\">"
                                             "&nbsp;<img src=\"copilot-icon://file\" width=\"11\" height=\"11\" style=\"vertical-align:middle;\"/>"
                                             "&nbsp;%3&nbsp;</span>")
                                             .arg(chipBg, badgeCol, ci.label.toHtmlEscaped()));
                        } else if (ci.kind == QStringLiteral("selection")) {
                            pills.append(QStringLiteral(
                                             "<span style=\"background-color:%1; color:%2; font-size:11px;\">"
                                             "&nbsp;<img src=\"copilot-icon://selection\" width=\"11\" height=\"11\" style=\"vertical-align:middle;\"/>"
                                             "&nbsp;%3&nbsp;</span>")
                                             .arg(chipBg, badgeCol, ci.label.toHtmlEscaped()));
                        } else if (ci.kind == QStringLiteral("agent")) {
                            pills.append(QStringLiteral(
                                             "<span style=\"background-color:%1; color:%2; font-size:11px; font-weight:600;\">"
                                             "&nbsp;✦ %3&nbsp;</span>")
                                             .arg(chipBg, ep.successFg.name(), ci.label.toHtmlEscaped()));
                        }
                    }
                    if (!pills.isEmpty()) {
                        badgeHtml = QStringLiteral("<div style=\"margin-bottom:5px;\">%1</div>")
                                        .arg(pills.join(QStringLiteral("&nbsp; ")));
                    }
                } else {
                    badgeHtml = QStringLiteral(
                                    "<div style=\"margin-bottom:4px; font-size:10px; color:%1; font-style:italic;\">No file in context</div>")
                                    .arg(mutedCol);
                }
                const QString body = turn.content.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
                html.append(QStringLiteral(
                                "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
                                "style=\"margin-top:6px; margin-bottom:6px; border:1px solid %1; background-color:%2;\">"
                                "<tr>"
                                "<td width=\"3\" style=\"background-color:%3;\"></td>"
                                "<td style=\"padding:8px 10px;\">"
                                "%4"
                                "<div style=\"margin-bottom:3px; font-size:11px; font-weight:700; color:%5;\">YOU</div>"
                                "<div style=\"color:%6; line-height:1.45;\">%7</div>"
                                "</td></tr></table>")
                                .arg(userBorder, userBg, accentCol, badgeHtml, badgeCol, ep.editorFg.name(), body));
            } else if (turn.role == QStringLiteral("assistant")) {
                const int startIdx = m_codeBlocks.size();
                QString body;
                if (isActiveStreamingTurn) {
                    body = KateCopilotUI::renderThinkingStatusHtml(ep, m_thinkAnimFrame);
                } else if (turn.content.isEmpty()) {
                    body = QStringLiteral("<p style=\"margin:2px 0; color:%1; font-style:italic;\">(The model finished without returning any response content.)</p>").arg(mutedCol);
                } else if (!turn.cachedHtml.isEmpty()
                           && turn.cachedThemeName == ep.themeName
                           && turn.cachedStartBlockIndex == startIdx
                           && turn.cachedCopiedBlockIndex == m_copiedBlockIndex) {
                    body = turn.cachedHtml;
                    m_codeBlocks.append(turn.cachedCodeBlocks);
                } else {
                    body = KateCopilotUI::renderMarkdownToHtml(
                        turn.content, ep, m_codeBlocks, m_copiedBlockIndex, fallbackLang, tIdx, turn.expandThinking);
                    if (!isActiveStreamingTurn) {
                        turn.cachedHtml = body;
                        turn.cachedCodeBlocks = m_codeBlocks.mid(startIdx);
                        turn.cachedThemeName = ep.themeName;
                        turn.cachedStartBlockIndex = startIdx;
                        turn.cachedCopiedBlockIndex = m_copiedBlockIndex;
                    } else {
                        turn.cachedHtml.clear();
                    }
                }
                QString modelPill;
                if (!turn.modelLabel.isEmpty()) {
                    modelPill = QStringLiteral("&nbsp;&nbsp;<span style=\"font-weight:400; color:%1;\">%2</span>")
                                    .arg(mutedCol, turn.modelLabel.toHtmlEscaped());
                }
                if (isActiveStreamingTurn) {
                    // 2-row streaming card: Row 0 = immutable header, Row 1+ = committed blocks & live tail
                    html.append(QStringLiteral(
                                    "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
                                    "style=\"margin-top:6px; margin-bottom:8px; border:1px solid %1; background-color:%2;\">"
                                    "<tr><td style=\"padding:9px 11px 4px 11px; border:0;\">"
                                    "<div style=\"font-size:11px; font-weight:700; color:%3;\">"
                                    "<img src=\"copilot-icon://bot\" width=\"13\" height=\"13\" style=\"vertical-align:middle;\"/>&nbsp; COPILOT%4</div>"
                                    "</td></tr>"
                                    "<tr><td style=\"padding:0px 11px 9px 11px; border:0; color:%5;\">%6</td></tr>"
                                    "</table>")
                                    .arg(asstBorder, asstBg, badgeCol, modelPill, ep.editorFg.name(), body));
                } else {
                    html.append(QStringLiteral(
                                    "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
                                    "style=\"margin-top:6px; margin-bottom:8px; border:1px solid %1; background-color:%2;\">"
                                    "<tr><td style=\"padding:9px 11px;\">"
                                    "<div style=\"margin-bottom:5px; font-size:11px; font-weight:700; color:%3;\">"
                                    "<img src=\"copilot-icon://bot\" width=\"13\" height=\"13\" style=\"vertical-align:middle;\"/>&nbsp; COPILOT%4</div>"
                                    "<div style=\"color:%5;\">%6</div>"
                                    "</td></tr></table>")
                                    .arg(asstBorder, asstBg, badgeCol, modelPill, ep.editorFg.name(), body));
                }
            } else {
                html.append(QStringLiteral(
                                "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
                                "style=\"margin-top:6px; margin-bottom:6px; border:1px solid %1; background-color:%2;\">"
                                "<tr>"
                                "<td width=\"3\" style=\"background-color:%3;\"></td>"
                                "<td style=\"padding:8px 10px; color:%4;\">"
                                "<b style=\"color:%3;\">Error:</b> %5"
                                "</td></tr></table>")
                                .arg(errBorder, errBg, errFg, ep.editorFg.name(), turn.content.toHtmlEscaped()));
            }
        }
    }

    html.append(QStringLiteral("</body></html>"));

    // Atomic repaint: freeze painting + lay out synchronously + restore scroll cleanly
    QWidget *vp = m_transcript->viewport();
    m_transcript->setUpdatesEnabled(false);
    if (vp) {
        vp->setUpdatesEnabled(false);
    }
    m_transcript->setHtml(html);
    if (QTextDocument *doc = m_transcript->document()) {
        if (vp && vp->width() > 0) {
            doc->setTextWidth(vp->width());
        }
        if (QAbstractTextDocumentLayout *docLayout = doc->documentLayout()) {
            (void)docLayout->documentSize();
        }
    }
    if (bar) {
        m_programmaticScroll = true;
        if (forceScrollBottom || wasAtBottom) {
            bar->setValue(bar->maximum());
        } else {
            bar->setValue(qMin(prevScroll, bar->maximum()));
        }
        m_programmaticScroll = false;
    }
    if (vp) {
        vp->setUpdatesEnabled(true);
        vp->update();
    }
    m_transcript->setUpdatesEnabled(true);

    if (m_streaming) {
        initStreamingInDocument();
        if (!m_history.isEmpty() && !m_history.last().content.isEmpty()) {
            flushStreamingDelta();
        }
    }
}

void ChatWidget::onAnchorClicked(const QUrl &url)
{
    if (url.scheme() == QStringLiteral("http") || url.scheme() == QStringLiteral("https")) {
        QDesktopServices::openUrl(url);
        return;
    }
    if (url.scheme() != QStringLiteral("copilot")) {
        return;
    }
    const QString action = url.host();
    const QString param = url.path().mid(1);
    if (action == QStringLiteral("openfile")) {
        // Format: copilot://openfile/<line>/<base64urlPath>
        const QStringList parts = param.split(QLatin1Char('/'));
        int line = 1;
        QString targetPath;
        if (parts.size() >= 2) {
            line = qMax(1, parts.at(0).toInt());
            targetPath = QString::fromUtf8(QByteArray::fromBase64(parts.at(1).toLatin1(), QByteArray::Base64UrlEncoding));
        } else {
            const QUrlQuery q(url);
            targetPath = QUrl::fromPercentEncoding(q.queryItemValue(QStringLiteral("path"), QUrl::FullyEncoded).toUtf8());
            line = qMax(1, q.queryItemValue(QStringLiteral("line")).toInt());
        }
        if (!targetPath.isEmpty()) {
            openCitedFile(targetPath, line);
        }
        return;
    }
    if (action == QStringLiteral("opendiff")) {
        // Format: copilot://opendiff/<turnIdx>/<base64urlPath>
        const QStringList parts = param.split(QLatin1Char('/'));
        int turnIdx = -1;
        QString targetPath;
        if (parts.size() >= 2) {
            bool okTurn = false;
            const int parsed = parts.at(0).toInt(&okTurn);
            turnIdx = okTurn ? parsed : -1;
            targetPath = QString::fromUtf8(QByteArray::fromBase64(parts.at(1).toLatin1(), QByteArray::Base64UrlEncoding));
        } else {
            const QUrlQuery q(url);
            targetPath = QUrl::fromPercentEncoding(q.queryItemValue(QStringLiteral("path"), QUrl::FullyEncoded).toUtf8());
            bool okTurn = false;
            const int parsed = q.queryItemValue(QStringLiteral("turn")).toInt(&okTurn);
            turnIdx = okTurn ? parsed : -1;
        }
        if (!targetPath.isEmpty()) {
            openCitedFileDiff(targetPath, turnIdx);
        }
        return;
    }
    if (action == QStringLiteral("opensession")) {
        if (!param.isEmpty()) {
            loadSessionById(param);
        }
        return;
    }
    if (action == QStringLiteral("togglesessions")) {
        if (m_sessionsBtn) {
            m_sessionsBtn->setChecked(true);
        } else {
            onToggleSessionsPanel(true);
        }
        return;
    }
    bool ok = false;
    const int idx = param.toInt(&ok);
    if (!ok) {
        return;
    }
    if (action == QStringLiteral("togglethink")) {
        if (idx >= 0 && idx < m_history.size()) {
            m_history[idx].expandThinking = !m_history[idx].expandThinking;
            m_history[idx].cachedHtml.clear();
            // Instant zero-rebuild live toggle when expanding/collapsing an active <think> block!
            if (m_streaming && m_streamDocReady && idx == m_history.size() - 1 && isCurrentlyThinking()) {
                m_streamLastTailHtml.clear();
                flushStreamingDelta();
            } else {
                renderConversation(false);
            }
        }
        return;
    }
    if (idx < 0 || idx >= m_codeBlocks.size()) {
        return;
    }
    if (action == QStringLiteral("apply")) {
        applyCodeBlockWithDiffApproval(idx);
    } else if (action == QStringLiteral("insert")) {
        insertCodeBlock(idx, false);
    } else if (action == QStringLiteral("replace")) {
        insertCodeBlock(idx, true);
    } else if (action == QStringLiteral("copy")) {
        copyCodeBlock(idx);
    }
}

void ChatWidget::openCitedFile(const QString &relOrAbsPath, int lineOneBased)
{
    if (!m_mainWindow || relOrAbsPath.isEmpty()) {
        return;
    }
    QString absPath;
    if (QFileInfo(relOrAbsPath).isAbsolute() && QFileInfo::exists(relOrAbsPath)) {
        absPath = QDir::cleanPath(relOrAbsPath);
    } else {
        // Check saved turn diffs first (preserves exact absolute path across sessions)
        for (int i = m_history.size() - 1; i >= 0 && absPath.isEmpty(); --i) {
            for (const auto &fd : m_history.at(i).fileDiffs) {
                if ((fd.relPath == relOrAbsPath || QFileInfo(fd.path).fileName() == QFileInfo(relOrAbsPath).fileName())
                    && QFileInfo::exists(fd.path)) {
                    absPath = fd.path;
                    break;
                }
            }
        }
        if (absPath.isEmpty()) {
            const QString base = m_currentSessionWorkspace.isEmpty() ? currentWorkspaceDir() : m_currentSessionWorkspace;
            const QString cand = QDir(base).filePath(relOrAbsPath);
            if (QFileInfo::exists(cand)) {
                absPath = QDir::cleanPath(cand);
            }
        }
    }
    if (absPath.isEmpty()) {
        return;
    }
    if (KTextEditor::View *v = m_mainWindow->openUrl(QUrl::fromLocalFile(absPath))) {
        const int targetLine = qMax(0, lineOneBased - 1);
        v->setCursorPosition(KTextEditor::Cursor(targetLine, 0));
        v->setFocus();
    }
}

void ChatWidget::openCitedFileDiff(const QString &relOrAbsPath, int turnIdx)
{
    if (relOrAbsPath.isEmpty()) {
        return;
    }

    // Resolve saved diff record from the cited turn (or latest matching turn)
    KateCopilotSessions::StoredFileDiff found;
    bool hasFound = false;
    auto searchTurn = [&](int ti) {
        if (ti < 0 || ti >= m_history.size()) {
            return;
        }
        for (const auto &fd : m_history.at(ti).fileDiffs) {
            if (fd.relPath == relOrAbsPath || fd.path == relOrAbsPath
                || QFileInfo(fd.path).fileName() == QFileInfo(relOrAbsPath).fileName()) {
                found = fd;
                hasFound = true;
                return;
            }
        }
    };
    if (turnIdx >= 0) {
        searchTurn(turnIdx);
    }
    if (!hasFound) {
        for (int ti = m_history.size() - 1; ti >= 0 && !hasFound; --ti) {
            searchTurn(ti);
        }
    }

    // 1. If this file still has a live pending Agent edit, open the interactive Keep/Undo Diff dialog!
    QString candidateAbs = hasFound ? found.path : QString();
    if (candidateAbs.isEmpty()) {
        const QString base = m_currentSessionWorkspace.isEmpty() ? currentWorkspaceDir() : m_currentSessionWorkspace;
        candidateAbs = QFileInfo(relOrAbsPath).isAbsolute() ? relOrAbsPath : QDir(base).filePath(relOrAbsPath);
    }
    if (m_agentReview && !candidateAbs.isEmpty() && m_agentReview->hasPendingPath(candidateAbs)) {
        m_agentReview->showDiffDialog(candidateAbs, this);
        return;
    }

    // 2. Otherwise show the saved historical syntax-highlighted Diff dialog for consulting past sessions!
    if (!hasFound || (found.originalText.isEmpty() && found.updatedText.isEmpty())) {
        openCitedFile(relOrAbsPath, hasFound ? found.startLine : 1);
        return;
    }

    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Saved Edit Diff — %1").arg(found.relPath));
    dlg.resize(820, 560);

    const auto ep = KateCopilotUI::EditorPalette::fromEditor(palette());
    dlg.setStyleSheet(QStringLiteral("QDialog { background-color: %1; color: %2; }")
                          .arg(ep.panelBg.name(), ep.editorFg.name()));

    auto *vbox = new QVBoxLayout(&dlg);
    int added = 0;
    int removed = 0;
    const QString langHint = QFileInfo(found.path.isEmpty() ? found.relPath : found.path).suffix();
    const QString diffHtml = InlineEditWidget::renderUnifiedDiffHtml(
        found.originalText, found.updatedText, true, ep.isDark, added, removed, langHint, /*contextLines=*/5);

    const QString spanTxt = (found.endLine > found.startLine)
        ? QStringLiteral("L%1–L%2").arg(found.startLine).arg(found.endLine)
        : QStringLiteral("L%1").arg(found.startLine);

    auto *hdr = new QLabel(
        QStringLiteral("<b>%1</b> &nbsp;<span style=\"color:%2;\">%3</span> &nbsp; "
                       "(<span style=\"color:%4;\">+%5</span> / <span style=\"color:%6;\">-%7</span> lines)")
            .arg(found.relPath.toHtmlEscaped(), ep.mutedFg.name(), spanTxt, ep.successFg.name())
            .arg(added)
            .arg(ep.errorFg.name())
            .arg(removed),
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
    auto *openBtn = buttons->addButton(QStringLiteral("Open File at %1").arg(spanTxt), QDialogButtonBox::ActionRole);
    connect(openBtn, &QPushButton::clicked, &dlg, [&]() {
        dlg.accept();
        openCitedFile(found.path.isEmpty() ? found.relPath : found.path, found.startLine);
    });
    buttons->addButton(QStringLiteral("Close"), QDialogButtonBox::RejectRole);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    vbox->addWidget(buttons);

    dlg.exec();
}

void ChatWidget::applyCodeBlockWithDiffApproval(int index)
{
    if (!m_mainWindow || index < 0 || index >= m_codeBlocks.size()) {
        return;
    }
    KTextEditor::View *view = contextEditorView();
    if (!view || !view->document()) {
        return;
    }
    KTextEditor::Document *doc = view->document();
    const QString &proposed = m_codeBlocks.at(index);

    // Determine target: active selection, snapshotted selection, or full active file
    bool applyToSelection = false;
    KTextEditor::Range targetRange = doc->documentRange();
    QString originalText = doc->text();
    QString targetTitle = QStringLiteral("Full file: %1").arg(doc->documentName());

    if (view->selection() && !view->selectionText().isEmpty()) {
        applyToSelection = true;
        targetRange = view->selectionRange();
        originalText = view->selectionText();
        const auto lines = effectiveOneBasedLines(targetRange);
        targetTitle = QStringLiteral("Selection in %1 (L%2–L%3)").arg(doc->documentName()).arg(lines.first).arg(lines.second);
    } else {
        const SelectionSnapshot &snap = m_selectionPinned && m_pinnedSelection.isValid() ? m_pinnedSelection : m_lastSentSelection;
        if (snap.isValid() && snap.doc == doc && snap.range.isValid() && doc->text(snap.range) == snap.text) {
            applyToSelection = true;
            targetRange = snap.range;
            originalText = snap.text;
            targetTitle = QStringLiteral("Selection in %1 (L%2–L%3)").arg(doc->documentName()).arg(snap.startLine).arg(snap.endLine);
        }
    }

    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Approve Changes — Kate Copilot"));
    dlg.resize(780, 520);

    const auto ep = KateCopilotUI::EditorPalette::fromEditor(palette());
    dlg.setStyleSheet(QStringLiteral("QDialog { background-color: %1; color: %2; }")
                          .arg(ep.panelBg.name(), ep.editorFg.name()));

    auto *vbox = new QVBoxLayout(&dlg);
    int added = 0;
    int removed = 0;
    const QString diffLang = (!doc->highlightingMode().isEmpty() && doc->highlightingMode() != QStringLiteral("None"))
        ? doc->highlightingMode()
        : QFileInfo(doc->url().toLocalFile()).suffix();
    const QString diffHtml = InlineEditWidget::renderUnifiedDiffHtml(
        originalText, proposed, true, ep.isDark, added, removed, diffLang, applyToSelection ? -1 : 5);

    auto *hdr = new QLabel(
        QStringLiteral("<b>%1</b> &nbsp; (<span style=\"color:%2;\">+%3</span> / <span style=\"color:%4;\">-%5</span> lines)")
            .arg(targetTitle.toHtmlEscaped(), ep.successFg.name())
            .arg(added)
            .arg(ep.errorFg.name())
            .arg(removed),
        &dlg);
    vbox->addWidget(hdr);

    auto *browser = new QTextBrowser(&dlg);
    browser->setReadOnly(true);
    browser->setLineWrapMode(QTextEdit::NoWrap);
    browser->setStyleSheet(QStringLiteral(
                               "QTextBrowser { background-color: %1; color: %2; border: 1px solid %3; border-radius: 6px; }")
                               .arg(ep.editorBg.name(), ep.editorFg.name(), ep.border.name()));
    browser->setHtml(diffHtml);
    vbox->addWidget(browser, 1);

    auto *buttons = new QDialogButtonBox(&dlg);
    auto *approveBtn = buttons->addButton(QStringLiteral("✓ Approve & Apply"), QDialogButtonBox::AcceptRole);
    approveBtn->setStyleSheet(QStringLiteral(
                                  "QPushButton { background-color: %1; color: %2; border: none; border-radius: 6px; padding: 6px 14px; font-weight: 600; }"
                                  "QPushButton:hover { background-color: %3; }")
                                  .arg(ep.accent.name(), ep.buttonFg.name(), ep.accentHover.name()));
    buttons->addButton(QStringLiteral("Cancel"), QDialogButtonBox::RejectRole);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    vbox->addWidget(buttons);

    if (dlg.exec() == QDialog::Accepted) {
        KTextEditor::Document::EditingTransaction tx(doc);
        if (applyToSelection) {
            doc->replaceText(targetRange, proposed);
        } else {
            doc->setText(proposed);
        }
        view->setFocus();
    }
}

void ChatWidget::insertCodeBlock(int index, bool replaceSelection)
{
    if (!m_mainWindow || index < 0 || index >= m_codeBlocks.size()) {
        return;
    }
    KTextEditor::View *view = contextEditorView();
    if (!view || !view->document()) {
        return;
    }
    KTextEditor::Document *doc = view->document();
    const QString &code = m_codeBlocks.at(index);

    if (replaceSelection) {
        if (view->selection()) {
            KTextEditor::Document::EditingTransaction tx(doc);
            doc->replaceText(view->selectionRange(), code);
            view->setFocus();
            return;
        }
        // Fallback: if user deselected after sending, replace the exact snapshotted range if unchanged
        const SelectionSnapshot &snap = m_selectionPinned && m_pinnedSelection.isValid() ? m_pinnedSelection : m_lastSentSelection;
        if (snap.isValid() && snap.doc == doc && snap.range.isValid() && doc->text(snap.range) == snap.text) {
            KTextEditor::Document::EditingTransaction tx(doc);
            doc->replaceText(snap.range, code);
            view->setFocus();
            return;
        }
        m_history.append({QStringLiteral("error"),
                          QStringLiteral("No text is selected in the editor to replace. Select the target block or use [Insert]."),
                          {},
                          QString()});
        renderConversation(true);
        return;
    }

    {
        KTextEditor::Document::EditingTransaction tx(doc);
        doc->insertText(view->cursorPosition(), code);
    }
    view->setFocus();
}

void ChatWidget::copyCodeBlock(int index)
{
    if (index < 0 || index >= m_codeBlocks.size()) {
        return;
    }
    if (auto *cb = QApplication::clipboard()) {
        cb->setText(m_codeBlocks.at(index));
    }
    m_copiedBlockIndex = index;
    m_copyFeedbackTimer.start();
    renderConversation(false);
}
