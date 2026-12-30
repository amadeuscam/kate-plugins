#include "blamegutter.h"
#include "blameparser.h"
#include "gitdiffwidget.h"
#include "gitengine.h"
#include "gitlenswidget.h"

#include <KActionCollection>
#include <KPluginFactory>
#include <KTextEditor/Application>
#include <KTextEditor/Document>
#include <KTextEditor/Editor>
#include <KTextEditor/InlineNoteProvider>
#include <KTextEditor/MainWindow>
#include <KTextEditor/Plugin>
#include <KTextEditor/View>
#include <KXMLGUIClient>
#include <KXMLGUIFactory>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QDynamicPropertyChangeEvent>
#include <QEvent>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QTextLayout>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

class WrappingLabel : public QLabel
{
public:
    using QLabel::QLabel;

    QSize minimumSizeHint() const override
    {
        return {1, fontMetrics().height()};
    }

    QSize sizeHint() const override
    {
        return {qMin(300, fontMetrics().horizontalAdvance(text())), fontMetrics().height()};
    }

    int heightForWidth(int width) const override
    {
        return qCeil(layoutText(qMax(1, width), nullptr));
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setPen(palette().color(foregroundRole()));
        layoutText(qMax(1, contentsRect().width()), &painter);
    }

private:
    qreal layoutText(int width, QPainter *painter) const
    {
        QTextLayout textLayout(text(), font());
        QTextOption options;
        options.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        textLayout.setTextOption(options);
        textLayout.beginLayout();
        qreal height = 0;
        while (true) {
            QTextLine line = textLayout.createLine();
            if (!line.isValid()) {
                break;
            }
            line.setLineWidth(width);
            line.setPosition(QPointF(0, height));
            height += line.height();
        }
        textLayout.endLayout();
        if (painter) {
            textLayout.draw(painter, contentsRect().topLeft());
        }
        return qMax(height, qreal(fontMetrics().height()));
    }
};

class BlameCard : public QFrame
{
    Q_OBJECT
public:
    explicit BlameCard(QWidget *parent)
        : QFrame(parent)
    {
        setObjectName(QStringLiteral("blameDetailsCard"));
        setAttribute(Qt::WA_StyledBackground);

        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(16, 14, 16, 14);
        layout->setSpacing(9);

        auto *headingLayout = new QHBoxLayout;
        headingLayout->setSpacing(8);
        m_gitIcon = new QLabel(this);
        m_gitIcon->setObjectName(QStringLiteral("blameGitIcon"));
        m_gitIcon->setFixedSize(20, 20);
        headingLayout->addWidget(m_gitIcon);
        m_heading = new QLabel(QStringLiteral("GITSTUDIO BLAME"), this);
        QFont headingFont = m_heading->font();
        headingFont.setBold(true);
        m_heading->setFont(headingFont);
        headingLayout->addWidget(m_heading);
        headingLayout->addStretch();
        m_ageBadge = new QLabel(this);
        m_ageBadge->setObjectName(QStringLiteral("blameAgeBadge"));
        headingLayout->addWidget(m_ageBadge);
        layout->addLayout(headingLayout);

        m_summary = new WrappingLabel(this);
        m_summary->setObjectName(QStringLiteral("blameSummary"));
        m_summary->setTextFormat(Qt::PlainText);
        m_summary->setWordWrap(true);
        QFont summaryFont = m_summary->font();
        summaryFont.setBold(true);
        summaryFont.setPointSizeF(summaryFont.pointSizeF() * 1.1);
        m_summary->setFont(summaryFont);
        layout->addWidget(m_summary);

        m_details = new QWidget(this);
        auto *detailsLayout = new QVBoxLayout(m_details);
        detailsLayout->setContentsMargins(0, 0, 0, 0);
        detailsLayout->setSpacing(9);

        auto *identityLayout = new QHBoxLayout;
        identityLayout->setSpacing(10);
        m_avatar = new QLabel(m_details);
        m_avatar->setObjectName(QStringLiteral("blameAvatar"));
        m_avatar->setFixedSize(36, 36);
        identityLayout->addWidget(m_avatar, 0, Qt::AlignTop);

        auto *identityText = new QVBoxLayout;
        identityText->setSpacing(2);
        m_author = new WrappingLabel(m_details);
        m_email = new WrappingLabel(m_details);
        m_date = new QLabel(m_details);
        m_hash = new WrappingLabel(m_details);
        for (auto *label : {m_author, m_email, m_date, m_hash}) {
            label->setTextFormat(Qt::PlainText);
            label->setWordWrap(true);
        }
        m_author->setObjectName(QStringLiteral("blameAuthor"));
        m_email->setObjectName(QStringLiteral("blameEmail"));
        m_hash->setObjectName(QStringLiteral("blameHash"));
        QFont authorFont = m_author->font();
        authorFont.setBold(true);
        m_author->setFont(authorFont);
        m_hash->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        identityText->addWidget(m_author);
        identityText->addWidget(m_email);
        identityLayout->addLayout(identityText, 1);
        detailsLayout->addLayout(identityLayout);

        auto *metadataLayout = new QFormLayout;
        metadataLayout->setHorizontalSpacing(16);
        metadataLayout->setVerticalSpacing(7);
        metadataLayout->addRow(QStringLiteral("Date"), m_date);
        metadataLayout->addRow(QStringLiteral("Commit"), m_hash);
        detailsLayout->addLayout(metadataLayout);

        m_statLabel = new QLabel(m_details);
        m_statLabel->setObjectName(QStringLiteral("blameStatLabel"));
        m_statLabel->setWordWrap(true);
        m_statLabel->setVisible(false);
        detailsLayout->addWidget(m_statLabel);

        // GitLens quick action bar
        auto *actionsRow = new QHBoxLayout;
        actionsRow->setSpacing(6);
        auto makeActionBtn = [this](const QString &iconName, const QString &text, const QString &tip) {
            auto *btn = new QPushButton(QIcon::fromTheme(iconName), text, m_details);
            btn->setObjectName(QStringLiteral("blameActionBtn"));
            btn->setCursor(Qt::PointingHandCursor);
            btn->setToolTip(tip);
            return btn;
        };

        auto *btnShow = makeActionBtn(QStringLiteral("vcs-commit"), QStringLiteral("Show Commit"), QStringLiteral("Inspect full commit and diff in Kate GitStudio"));
        connect(btnShow, &QPushButton::clicked, this, [this]() {
            hide();
            Q_EMIT showCommitRequested(m_currentHash);
        });
        actionsRow->addWidget(btnShow);

        auto *btnCompare = makeActionBtn(QStringLiteral("vcs-diff"), QStringLiteral("Compare"), QStringLiteral("Compare this commit with working tree"));
        connect(btnCompare, &QPushButton::clicked, this, [this]() {
            hide();
            Q_EMIT compareWithWorkingRequested(m_currentHash);
        });
        actionsRow->addWidget(btnCompare);

        auto *btnHistory = makeActionBtn(QStringLiteral("view-history"), QStringLiteral("History"), QStringLiteral("Open file history in Kate GitStudio"));
        connect(btnHistory, &QPushButton::clicked, this, [this]() {
            hide();
            Q_EMIT fileHistoryRequested();
        });
        actionsRow->addWidget(btnHistory);

        m_copyBtn = makeActionBtn(QStringLiteral("edit-copy"), QStringLiteral("Copy SHA"), QStringLiteral("Copy full commit hash"));
        connect(m_copyBtn, &QPushButton::clicked, this, [this]() {
            if (!m_currentHash.isEmpty()) {
                QApplication::clipboard()->setText(m_currentHash);
                m_copyBtn->setText(QStringLiteral("Copied"));
                QTimer::singleShot(1200, this, [this]() {
                    if (m_copyBtn) {
                        m_copyBtn->setText(QStringLiteral("Copy SHA"));
                    }
                });
            }
        });
        actionsRow->addWidget(m_copyBtn);
        actionsRow->addStretch(1);
        detailsLayout->addLayout(actionsRow);

        layout->addWidget(m_details);
    }

    void showLine(const BlameLine &line, const QPoint &globalPos, const QString &fileDirPath = {})
    {
        m_currentHash = line.uncommitted ? QString() : line.hash;
        ++m_statReqId;

        const QPalette colors = parentWidget()->palette();
        const QColor background = colors.color(QPalette::Window);
        const QColor text = colors.color(QPalette::WindowText);
        const QColor border = colors.color(QPalette::Mid);
        const QColor accent = colors.color(QPalette::Highlight);
        setStyleSheet(QStringLiteral(
                          "QFrame#blameDetailsCard { background-color: %1; color: %2; "
                          "border: 1px solid %3; border-radius: 8px; } "
                          "QFrame#blameDetailsCard QLabel { color: %2; background: transparent; border: 0; } "
                          "QFrame#blameDetailsCard QPushButton#blameActionBtn { background-color: rgba(128,128,128,0.14); "
                          "color: %2; border: 1px solid %3; border-radius: 5px; padding: 3px 8px; font-size: 11px; } "
                          "QFrame#blameDetailsCard QPushButton#blameActionBtn:hover { border-color: %4; background-color: rgba(%5,%6,%7,0.22); }")
                          .arg(background.name(),
                               text.name(),
                               border.name(),
                               accent.name(),
                               QString::number(accent.red()),
                               QString::number(accent.green()),
                               QString::number(accent.blue())));
        m_heading->setStyleSheet(QStringLiteral("color: %1;").arg(accent.name()));

        QIcon gitIcon = QIcon::fromTheme(QStringLiteral("git"));
        if (gitIcon.isNull()) {
            gitIcon = QIcon::fromTheme(QStringLiteral("preferences-git"));
        }
        m_gitIcon->setVisible(!gitIcon.isNull());
        if (!gitIcon.isNull()) {
            m_gitIcon->setPixmap(gitIcon.pixmap(m_gitIcon->size(), devicePixelRatioF()));
        }

        m_statLabel->setVisible(false);
        m_statLabel->clear();
        m_copyBtn->setText(QStringLiteral("Copy SHA"));

        const QColor heat = line.heatmapColor();
        m_ageBadge->setText(line.uncommitted ? QStringLiteral("Uncommitted") : line.relativeAge());
        m_ageBadge->setStyleSheet(QStringLiteral("color: %1; font-weight: 600;").arg(heat.name()));

        m_summary->setText(line.uncommitted ? QStringLiteral("Uncommitted") : line.summary);
        m_details->setVisible(!line.uncommitted);
        if (line.uncommitted) {
            m_summary->setText(QStringLiteral("This line has uncommitted changes"));
        } else {
            const QStringList words = line.author.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
            QString initials = words.isEmpty() ? QStringLiteral("?") : words.first().left(1);
            if (words.size() > 1) {
                initials += words.last().left(1);
            }
            const qreal scale = devicePixelRatioF();
            QPixmap avatar(QSize(36, 36) * scale);
            avatar.setDevicePixelRatio(scale);
            avatar.fill(Qt::transparent);
            QPainter painter(&avatar);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(accent);
            painter.drawEllipse(QRectF(0, 0, 36, 36));
            painter.setPen(colors.color(QPalette::HighlightedText));
            QFont font = m_author->font();
            font.setBold(true);
            painter.setFont(font);
            painter.drawText(QRectF(0, 0, 36, 36), Qt::AlignCenter, initials.toUpper());
            painter.end();
            m_avatar->setPixmap(avatar);
            m_author->setText(line.author);
            m_email->setText(line.email);
            m_email->setVisible(!line.email.isEmpty());
            m_date->setText(line.dateTime);
            m_hash->setText(line.hash);

            // Fetch shortstat asynchronously for this commit
            if (!fileDirPath.isEmpty() && !line.hash.isEmpty()) {
                const quint64 reqId = m_statReqId;
                const QString hash = line.hash;
                QPointer<BlameCard> self(this);
                (void)QtConcurrent::run([self, reqId, fileDirPath, hash]() {
                    const QString stat = GitEngine::loadCommitQuickStat(fileDirPath, hash);
                    if (!self || stat.isEmpty()) {
                        return;
                    }
                    QMetaObject::invokeMethod(
                        self,
                        [self, reqId, stat]() {
                            if (self && self->isVisible() && self->m_statReqId == reqId) {
                                self->m_statLabel->setText(stat);
                                self->m_statLabel->setVisible(true);
                                self->adjustSize();
                            }
                        },
                        Qt::QueuedConnection);
                });
            }
        }

        setUpdatesEnabled(false);
        setFixedWidth(qMax(1, qMin(480, parentWidget()->width())));
        for (auto *label : {m_summary, m_author, m_email, m_date, m_hash}) {
            label->setMinimumHeight(0);
        }
        show();
        layout()->activate();
        m_details->layout()->activate();
        for (auto *label : {m_summary, m_author, m_email, m_date, m_hash}) {
            if (label->isVisible()) {
                label->setMinimumHeight(qMax(0, label->heightForWidth(label->width())));
            }
        }
        layout()->invalidate();
        resize(width(), layout()->sizeHint().height());
        layout()->activate();
        const QPoint anchor = parentWidget()->mapFromGlobal(globalPos);
        const QRect bounds = parentWidget()->rect();
        const int x = qBound(0, anchor.x() + 14, qMax(0, bounds.width() - width()));
        int y = anchor.y() + 20;
        if (y + height() > bounds.height()) {
            y = anchor.y() - height() - 12;
        }
        move(x, qBound(0, y, qMax(0, bounds.height() - height())));
        raise();
        setUpdatesEnabled(true);
    }

Q_SIGNALS:
    void showCommitRequested(const QString &hash);
    void compareWithWorkingRequested(const QString &hash);
    void fileHistoryRequested();

private:
    QString m_currentHash;
    quint64 m_statReqId = 0;

    QLabel *m_heading = nullptr;
    QLabel *m_gitIcon = nullptr;
    QLabel *m_ageBadge = nullptr;
    QLabel *m_summary = nullptr;
    QWidget *m_details = nullptr;
    QLabel *m_avatar = nullptr;
    QLabel *m_author = nullptr;
    QLabel *m_email = nullptr;
    QLabel *m_date = nullptr;
    QLabel *m_hash = nullptr;
    QLabel *m_statLabel = nullptr;
    QPushButton *m_copyBtn = nullptr;
};

class BlameView : public KTextEditor::InlineNoteProvider
{
    Q_OBJECT
public:
    BlameView(KTextEditor::View *view, QObject *parent)
        : m_view(view)
    {
        setParent(parent);
        m_timer.setSingleShot(true);
        m_timer.setInterval(600);
        connect(&m_timer, &QTimer::timeout, this, [this] { refresh(); });
        m_hideTimer.setSingleShot(true);
        m_hideTimer.setInterval(260);
        connect(&m_hideTimer, &QTimer::timeout, this, [this] {
            if (!m_overNote && !m_overCard && m_card) {
                m_card->hide();
            }
        });

        auto *doc = view->document();
        connect(doc, &KTextEditor::Document::textChanged, this, [this] { schedule(); });
        connect(doc, &KTextEditor::Document::documentUrlChanged, this, [this] {
            schedule();
            Q_EMIT documentUrlUpdated(m_view);
        });
        connect(doc, &KTextEditor::Document::documentSavedOrUploaded, this, [this] {
            schedule();
            Q_EMIT documentSaved(m_view);
        });
        connect(doc, &KTextEditor::Document::reloaded, this, [this] { schedule(); });

        m_cursorLine = view->cursorPosition().line();
        connect(view, &KTextEditor::View::cursorPositionChanged, this, [this](KTextEditor::View *, KTextEditor::Cursor position) {
            if (m_cursorLine != position.line()) {
                const int previousLine = m_cursorLine;
                m_cursorLine = position.line();
                hideCard();
                publishInlineNote();
                Q_EMIT inlineNotesChanged(previousLine);
                Q_EMIT inlineNotesChanged(m_cursorLine);
                Q_EMIT cursorLineChanged(m_view, m_cursorLine);
            }
        });
        connect(view, &KTextEditor::View::displayRangeChanged, this, [this] { hideCard(); });
        connect(view, &KTextEditor::View::annotationActivated, this, [this](KTextEditor::View *, int line) {
            if (line >= 0 && line < m_lines.size() && !m_lines.at(line).uncommitted) {
                Q_EMIT showCommitRequested(m_view, m_lines.at(line).hash);
            }
        });
        connect(view, &KTextEditor::View::annotationContextMenuAboutToShow, this, [this](KTextEditor::View *, QMenu *menu, int line) {
            if (!menu || line < 0 || line >= m_lines.size()) {
                return;
            }
            const BlameLine &bl = m_lines.at(line);
            if (bl.uncommitted) {
                return;
            }
            menu->addSeparator();
            const QString hash = bl.hash;
            menu->addAction(QIcon::fromTheme(QStringLiteral("vcs-commit")), QStringLiteral("GitStudio: Show Commit (%1)").arg(hash.left(7)), this, [this, hash]() {
                Q_EMIT showCommitRequested(m_view, hash);
            });
            menu->addAction(QIcon::fromTheme(QStringLiteral("vcs-diff")), QStringLiteral("GitStudio: Compare with Working Tree"), this, [this, hash]() {
                Q_EMIT compareWithWorkingRequested(m_view, hash);
            });
            menu->addAction(QIcon::fromTheme(QStringLiteral("edit-copy")), QStringLiteral("GitStudio: Copy Commit SHA"), this, [hash]() {
                QApplication::clipboard()->setText(hash);
            });
        });

        view->installEventFilter(this);
        connect(view, &QObject::destroyed, this, &QObject::deleteLater);
        view->registerInlineNoteProvider(this);
        schedule();
    }

    ~BlameView() override
    {
        delete m_card;
        if (m_view) {
            if (m_gutterEnabled) {
                m_view->setAnnotationBorderVisible(false);
            }
            m_view->setProperty("_kateLineBlameInline", QVariant());
            m_view->removeEventFilter(this);
            m_view->unregisterInlineNoteProvider(this);
        }
        cancelProcess();
    }

    void setGutterEnabled(bool enabled)
    {
        if (!m_view || m_gutterEnabled == enabled) {
            return;
        }
        m_gutterEnabled = enabled;
        if (enabled) {
            if (!m_annotationModel) {
                m_annotationModel = new BlameAnnotationModel(this);
                m_annotationDelegate = new BlameHeatmapDelegate(this);
            }
            m_annotationModel->setLines(m_lines);
            m_view->setAnnotationModel(m_annotationModel);
            m_view->setAnnotationItemDelegate(m_annotationDelegate);
            m_view->setAnnotationUniformItemSizes(true);
            m_view->setAnnotationBorderVisible(true);
        } else {
            m_view->setAnnotationBorderVisible(false);
        }
    }

    bool isGutterEnabled() const { return m_gutterEnabled; }

    void triggerRefresh() { schedule(); }

    QList<int> inlineNotes(int line) const override
    {
        if (!m_view || line != m_cursorLine || line < 0 || line >= m_lines.size()
            || textForLine(line).isEmpty() || isCoveredByCopilot(line)) {
            return {};
        }
        return {m_view->document()->lineLength(line) + 4};
    }

    QSize inlineNoteSize(const KTextEditor::InlineNote &note) const override
    {
        return {QFontMetrics(note.font()).horizontalAdvance(textForLine(note.position().line())) + 8, note.lineHeight()};
    }

    void paintInlineNote(const KTextEditor::InlineNote &note, QPainter &painter, Qt::LayoutDirection) const override
    {
        QColor color = m_view->palette().color(QPalette::Text);
        color.setAlpha(145);
        painter.setFont(note.font());
        painter.setPen(color);
        painter.drawText(QRect(QPoint(0, 0), inlineNoteSize(note)), Qt::AlignVCenter | Qt::AlignLeft, textForLine(note.position().line()));
    }

    void inlineNoteFocusInEvent(const KTextEditor::InlineNote &note, const QPoint &globalPos) override
    {
        const int index = note.position().line();
        if (!m_view || index < 0 || index >= m_lines.size() || isCoveredByCopilot(index)) {
            return;
        }
        if (!m_card) {
            m_card = new BlameCard(m_view);
            m_card->installEventFilter(this);
            connect(m_card, &BlameCard::showCommitRequested, this, [this](const QString &hash) {
                Q_EMIT showCommitRequested(m_view, hash);
            });
            connect(m_card, &BlameCard::compareWithWorkingRequested, this, [this](const QString &hash) {
                Q_EMIT compareWithWorkingRequested(m_view, hash);
            });
            connect(m_card, &BlameCard::fileHistoryRequested, this, [this]() {
                Q_EMIT fileHistoryRequested(m_view);
            });
        }
        m_view->setProperty("_kateInlineHoverOwner", QStringLiteral("blame"));
        m_overNote = true;
        m_hideTimer.stop();
        const QString fileDir = (m_view->document() && m_view->document()->url().isLocalFile())
            ? QFileInfo(m_view->document()->url().toLocalFile()).absolutePath()
            : QString();
        m_card->showLine(m_lines.at(index), globalPos, fileDir);
    }

    void inlineNoteFocusOutEvent(const KTextEditor::InlineNote &) override
    {
        m_overNote = false;
        m_hideTimer.start();
    }

Q_SIGNALS:
    void showCommitRequested(KTextEditor::View *view, const QString &hash);
    void compareWithWorkingRequested(KTextEditor::View *view, const QString &hash);
    void fileHistoryRequested(KTextEditor::View *view);
    void cursorLineChanged(KTextEditor::View *view, int line);
    void documentUrlUpdated(KTextEditor::View *view);
    void documentSaved(KTextEditor::View *view);

private:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == m_card) {
            if (event->type() == QEvent::Enter) {
                m_overCard = true;
                m_hideTimer.stop();
            } else if (event->type() == QEvent::Leave) {
                m_overCard = false;
                m_hideTimer.start();
            }
        } else if (watched == m_view) {
            if (event->type() == QEvent::Hide || event->type() == QEvent::Resize) {
                hideCard();
            } else if (event->type() == QEvent::DynamicPropertyChange) {
                const QByteArray prop = static_cast<QDynamicPropertyChangeEvent *>(event)->propertyName();
                if (prop == "_kateCopilotGhostInline") {
                    hideCard();
                    publishInlineNote();
                    if (m_cursorLine >= 0) {
                        Q_EMIT inlineNotesChanged(m_cursorLine);
                    } else {
                        Q_EMIT inlineNotesReset();
                    }
                } else if (prop == "_kateInlineHoverOwner"
                           && m_view->property("_kateInlineHoverOwner").toString() != QLatin1String("blame")) {
                    hideCard();
                }
            }
        }
        return KTextEditor::InlineNoteProvider::eventFilter(watched, event);
    }

    void hideCard()
    {
        m_hideTimer.stop();
        m_overNote = false;
        m_overCard = false;
        if (m_card) {
            m_card->hide();
        }
    }

    bool isCoveredByCopilot(int line) const
    {
        if (!m_view) {
            return false;
        }
        const auto ghost = m_view->property("_kateCopilotGhostInline").toMap();
        if (ghost.isEmpty()) {
            return false;
        }
        const int startLine = ghost.value(QStringLiteral("line"), -1).toInt();
        const int endLine = ghost.value(QStringLiteral("endLine"), startLine).toInt();
        return line >= startLine && line <= endLine;
    }

    QString textForLine(int index) const
    {
        if (index < 0 || index >= m_lines.size()) {
            return {};
        }
        return m_lines.at(index).inlineText();
    }

    void publishInlineNote()
    {
        if (!m_view) {
            return;
        }
        const QString text = textForLine(m_cursorLine);
        if (m_cursorLine < 0 || m_cursorLine >= m_lines.size() || text.isEmpty() || isCoveredByCopilot(m_cursorLine)) {
            if (!m_view->property("_kateLineBlameInline").isNull()) {
                m_view->setProperty("_kateLineBlameInline", QVariant());
            }
            return;
        }
        const QVariantMap published{
            {QStringLiteral("line"), m_cursorLine},
            {QStringLiteral("text"), text},
        };
        if (m_view->property("_kateLineBlameInline").toMap() != published) {
            m_view->setProperty("_kateLineBlameInline", published);
        }
    }

    void cancelProcess()
    {
        if (!m_process) {
            return;
        }
        m_process->disconnect(this);
        m_process->kill();
        m_process->deleteLater();
        m_process = nullptr;
    }

    void schedule()
    {
        cancelProcess();
        m_lines.clear();
        if (m_annotationModel) {
            m_annotationModel->setLines({});
        }
        publishInlineNote();
        hideCard();
        Q_EMIT inlineNotesReset();
        m_timer.start();
    }

    void refresh()
    {
        if (!m_view || !m_view->document()->url().isLocalFile()) {
            return;
        }
        const QFileInfo file(m_view->document()->url().toLocalFile());
        if (!file.isFile()) {
            return;
        }
        const QByteArray contents = m_view->document()->text().toUtf8();
        auto *process = new QProcess(this);
        m_process = process;
        process->setWorkingDirectory(file.absolutePath());
        process->setProgram(QStringLiteral("git"));
        process->setArguments({QStringLiteral("--no-optional-locks"), QStringLiteral("blame"),
                               QStringLiteral("--line-porcelain"), QStringLiteral("--contents"),
                               QStringLiteral("-"), QStringLiteral("--"), file.fileName()});
        connect(process, &QProcess::started, this, [process, contents] {
            process->write(contents);
            process->closeWriteChannel();
        });
        connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) {
                qWarning("Inline Git Blame: %s", qPrintable(process->errorString()));
                if (m_process == process) {
                    m_process = nullptr;
                }
                process->deleteLater();
            }
        });
        connect(process, &QProcess::finished, this, [this, process](int code, QProcess::ExitStatus status) {
            if (m_process != process) {
                return;
            }
            m_process = nullptr;
            if (status == QProcess::NormalExit && code == 0) {
                QVector<BlameLine> lines;
                if (parseBlame(process->readAllStandardOutput(), lines)) {
                    m_lines = std::move(lines);
                    if (m_annotationModel) {
                        m_annotationModel->setLines(m_lines);
                    }
                    publishInlineNote();
                    Q_EMIT inlineNotesReset();
                } else {
                    qWarning("Inline Git Blame: invalid git output");
                }
            } else {
                qInfo("Inline Git Blame: %s", process->readAllStandardError().constData());
            }
            process->deleteLater();
        });
        process->start();
    }

    QPointer<KTextEditor::View> m_view;
    QPointer<QProcess> m_process;
    QPointer<BlameCard> m_card;
    BlameAnnotationModel *m_annotationModel = nullptr;
    BlameHeatmapDelegate *m_annotationDelegate = nullptr;
    QTimer m_timer;
    QTimer m_hideTimer;
    QVector<BlameLine> m_lines;
    int m_cursorLine = -1;
    bool m_overNote = false;
    bool m_overCard = false;
    bool m_gutterEnabled = false;
};

class BlameWindow : public QObject, public KXMLGUIClient
{
    Q_OBJECT
public:
    BlameWindow(KTextEditor::MainWindow *window, KTextEditor::Plugin *plugin, QObject *parent)
        : QObject(parent)
        , m_window(window)
    {
        setComponentName(QStringLiteral("katelineblameplugin"), QStringLiteral("Kate GitStudio"));

        // 1. Create Kate GitStudio sidebar tool view (gracefully skipped in minimal mock hosts)
        if (m_window) {
            QIcon icon = QIcon::fromTheme(QStringLiteral("git"));
            if (icon.isNull()) {
                icon = QIcon::fromTheme(QStringLiteral("vcs-branch"));
            }
            m_toolView = m_window->createToolView(plugin,
                                                  QStringLiteral("kate_gitlens_sidebar"),
                                                  KTextEditor::MainWindow::Left,
                                                  icon,
                                                  QStringLiteral("GitStudio"));
            if (m_toolView) {
                m_gitLens = new GitLensWidget(m_toolView);
                if (auto *existing = m_toolView->layout()) {
                    existing->setContentsMargins(0, 0, 0, 0);
                    existing->addWidget(m_gitLens);
                } else {
                    auto *lay = new QVBoxLayout(m_toolView);
                    lay->setContentsMargins(0, 0, 0, 0);
                    lay->addWidget(m_gitLens);
                }

                if (auto *ed = KTextEditor::Editor::instance()) {
                    m_gitLens->applyTheme(ed->theme());
                    connect(ed, &KTextEditor::Editor::configChanged, this, [this]() {
                        if (auto *e = KTextEditor::Editor::instance()) {
                            const auto theme = e->theme();
                            if (m_gitLens) {
                                m_gitLens->applyTheme(theme);
                            }
                            for (const QPointer<GitDiffWidget> &dw : std::as_const(m_diffTabs)) {
                                if (dw) {
                                    dw->applyTheme(theme);
                                }
                            }
                        }
                    });
                }

                connect(m_gitLens, &GitLensWidget::detectRepoRequested, this, &BlameWindow::detectAndSyncRepository);
                connect(m_gitLens, &GitLensWidget::toggleBlameGutterRequested, this, &BlameWindow::toggleActiveBlameGutter);
                connect(m_gitLens, &GitLensWidget::openFileRequested, this, [this](const QString &absPath) {
                    if (m_window && !absPath.isEmpty()) {
                        m_window->openUrl(QUrl::fromLocalFile(absPath));
                    }
                });
                connect(m_gitLens, &GitLensWidget::openDiffTabRequested, this, &BlameWindow::openDiffTab);
                connect(m_gitLens, &GitLensWidget::openRevisionContentRequested, this, &BlameWindow::openRevisionDocument);
                connect(m_gitLens, &GitLensWidget::repoMutated, this, [this]() {
                    for (auto it = m_blameViews.begin(); it != m_blameViews.end(); ++it) {
                        if (it.value()) {
                            it.value()->triggerRefresh();
                        }
                    }
                });
            }

            // 2. Register Kate actions
            auto *ac = actionCollection();
            auto *showPanelAct = ac->addAction(QStringLiteral("kate_gitlens_show"));
            showPanelAct->setText(QStringLiteral("GitStudio: Show Kate GitStudio Panel"));
            showPanelAct->setIcon(icon);
            ac->setDefaultShortcut(showPanelAct, QKeySequence(QStringLiteral("Alt+Shift+G")));
            connect(showPanelAct, &QAction::triggered, this, [this]() {
                if (m_window && m_toolView) {
                    m_window->showToolView(m_toolView);
                }
            });

            auto *toggleGutterAct = ac->addAction(QStringLiteral("kate_gitlens_toggle_gutter"));
            toggleGutterAct->setText(QStringLiteral("GitStudio: Toggle File Blame Heatmap"));
            toggleGutterAct->setIcon(QIcon::fromTheme(QStringLiteral("view-history")));
            ac->setDefaultShortcut(toggleGutterAct, QKeySequence(QStringLiteral("Alt+Shift+B")));
            connect(toggleGutterAct, &QAction::triggered, this, &BlameWindow::toggleActiveBlameGutter);

            auto *fileHistAct = ac->addAction(QStringLiteral("kate_gitlens_file_history"));
            fileHistAct->setText(QStringLiteral("GitStudio: Show Active File History"));
            fileHistAct->setIcon(QIcon::fromTheme(QStringLiteral("view-history")));
            connect(fileHistAct, &QAction::triggered, this, [this]() {
                if (m_window && m_toolView && m_gitLens) {
                    m_window->showToolView(m_toolView);
                    m_gitLens->showFileHistoryTab(false);
                }
            });

            auto *lineHistAct = ac->addAction(QStringLiteral("kate_gitlens_line_history"));
            lineHistAct->setText(QStringLiteral("GitStudio: Show Current Line History"));
            lineHistAct->setIcon(QIcon::fromTheme(QStringLiteral("view-history")));
            connect(lineHistAct, &QAction::triggered, this, [this]() {
                if (m_window && m_toolView && m_gitLens) {
                    m_window->showToolView(m_toolView);
                    m_gitLens->showFileHistoryTab(true);
                }
            });

            auto *diffHeadAct = ac->addAction(QStringLiteral("kate_gitlens_diff_head"));
            diffHeadAct->setText(QStringLiteral("GitStudio: Compare Active File with HEAD"));
            diffHeadAct->setIcon(QIcon::fromTheme(QStringLiteral("vcs-diff")));
            connect(diffHeadAct, &QAction::triggered, this, [this]() {
                if (!m_window || !m_gitLens) {
                    return;
                }
                KTextEditor::View *v = m_window->activeView();
                if (!v || !v->document() || !v->document()->url().isLocalFile()) {
                    return;
                }
                const QString abs = v->document()->url().toLocalFile();
                const QString root = GitEngine::findRepoRoot(abs);
                const QString rel = GitEngine::relativePathInRepo(root, abs);
                if (!rel.isEmpty()) {
                    m_gitLens->compareCommitWithWorking(QStringLiteral("HEAD"), rel);
                }
            });

            if (m_window->guiFactory()) {
                m_window->guiFactory()->addClient(this);
            }

            connect(m_window, &KTextEditor::MainWindow::viewChanged, this, &BlameWindow::onActiveViewChanged);
            connect(m_window, &KTextEditor::MainWindow::widgetRemoved, this, [this](QWidget *w) {
                if (auto *dw = qobject_cast<GitDiffWidget *>(w)) {
                    m_diffTabs.removeAll(dw);
                    for (auto it = m_diffTabsByKey.begin(); it != m_diffTabsByKey.end();) {
                        if (it.value() == dw || it.value().isNull()) {
                            it = m_diffTabsByKey.erase(it);
                        } else {
                            ++it;
                        }
                    }
                }
            });
        }

        // 3. Attach inline blame + gutter support to every view
        const auto addView = [this](KTextEditor::View *view) {
            if (view && !m_blameViews.contains(view)) {
                auto *bv = new BlameView(view, this);
                m_blameViews.insert(view, bv);
                connect(view, &QObject::destroyed, this, [this, view] { m_blameViews.remove(view); });
                connect(bv, &BlameView::showCommitRequested, this, [this](KTextEditor::View *v, const QString &hash) {
                    if (!m_gitLens || !m_window || !m_toolView) {
                        return;
                    }
                    syncActiveViewToGitLens(v);
                    m_window->showToolView(m_toolView);
                    m_gitLens->inspectCommit(hash);
                });
                connect(bv, &BlameView::compareWithWorkingRequested, this, [this](KTextEditor::View *v, const QString &hash) {
                    if (!m_gitLens || !v || !v->document() || !v->document()->url().isLocalFile()) {
                        return;
                    }
                    syncActiveViewToGitLens(v);
                    const QString abs = v->document()->url().toLocalFile();
                    const QString rel = GitEngine::relativePathInRepo(GitEngine::findRepoRoot(abs), abs);
                    if (!rel.isEmpty()) {
                        m_gitLens->compareCommitWithWorking(hash, rel);
                    }
                });
                connect(bv, &BlameView::fileHistoryRequested, this, [this](KTextEditor::View *v) {
                    if (!m_gitLens || !m_window || !m_toolView) {
                        return;
                    }
                    syncActiveViewToGitLens(v);
                    m_window->showToolView(m_toolView);
                    m_gitLens->showFileHistoryTab(false);
                });
                connect(bv, &BlameView::cursorLineChanged, this, [this](KTextEditor::View *v, int line) {
                    if (m_gitLens && m_window && m_window->activeView() == v) {
                        m_gitLens->setActiveCursorLine(line);
                    }
                });
                connect(bv, &BlameView::documentUrlUpdated, this, [this](KTextEditor::View *v) {
                    if (!m_gitLens || !v) {
                        return;
                    }
                    if (m_window && (m_window->activeView() == v || m_gitLens->repoRoot().isEmpty())) {
                        syncActiveViewToGitLens(v);
                    }
                });
                connect(bv, &BlameView::documentSaved, this, [this](KTextEditor::View *v) {
                    if (m_gitLens && m_window && m_window->activeView() == v) {
                        m_gitLens->refreshAll();
                    }
                });
            }
        };
        if (m_window) {
            connect(m_window, &KTextEditor::MainWindow::viewCreated, this, addView);
            for (auto *view : m_window->views()) {
                addView(view);
            }
            if (auto *ed = KTextEditor::Editor::instance()) {
                if (auto *app = ed->application()) {
                    connect(app, &KTextEditor::Application::documentCreated, this, [this](KTextEditor::Document *doc) {
                        if (!doc) {
                            return;
                        }
                        connect(doc, &KTextEditor::Document::documentUrlChanged, this, [this]() {
                            if (m_gitLens && m_gitLens->repoRoot().isEmpty()) {
                                detectAndSyncRepository();
                            }
                        });
                    });
                }
            }
            connectToKateProjectPlugin();
            connectToFileExplorerPlugin();
            detectAndSyncRepository();
            // Retry briefly after startup in case Kate restores session documents, kateprojectplugin, or file explorer right after us
            QTimer::singleShot(300, this, [this]() {
                connectToKateProjectPlugin();
                connectToFileExplorerPlugin();
                detectAndSyncRepository();
            });
            QTimer::singleShot(1200, this, [this]() {
                connectToKateProjectPlugin();
                connectToFileExplorerPlugin();
                if (m_gitLens && m_gitLens->repoRoot().isEmpty()) {
                    detectAndSyncRepository();
                }
            });
        }
    }

    ~BlameWindow() override
    {
        if (m_window && m_window->guiFactory()) {
            m_window->guiFactory()->removeClient(this);
        }
        const auto tabs = m_diffTabs;
        m_diffTabs.clear();
        for (const QPointer<GitDiffWidget> &dw : tabs) {
            if (dw && m_window) {
                m_window->removeWidget(dw);
            }
        }
        delete m_toolView.data();
    }

private Q_SLOTS:
    void onKateProjectChanged()
    {
        connectToKateProjectPlugin();
        const QString projBase = activeKateProjectBaseDir();
        if (!projBase.isEmpty() && m_gitLens && !m_gitLens->isUserPinned()) {
            const QString root = GitEngine::findRepoRoot(projBase);
            if (!root.isEmpty()) {
                m_gitLens->setRepositoryRoot(root, false);
                return;
            }
        }
        detectAndSyncRepository();
    }

    void onFileExplorerRootChanged(const QString &explorerRoot)
    {
        if (!m_gitLens || explorerRoot.isEmpty()) {
            return;
        }
        const QString root = GitEngine::findRepoRoot(explorerRoot);
        if (!root.isEmpty()) {
            m_gitLens->setRepositoryRoot(root, false);
        }
    }

private:
    void connectToFileExplorerPlugin()
    {
        if (!m_window || m_fileExplorerView) {
            return;
        }
        QObject *feView = m_window->pluginView(QStringLiteral("katefileexplorerplugin"));
        if (!feView) {
            return;
        }
        m_fileExplorerView = feView;
        if (feView->metaObject()->indexOfSignal("rootPathChanged(QString)") >= 0) {
            connect(feView, SIGNAL(rootPathChanged(QString)), this, SLOT(onFileExplorerRootChanged(QString)));
        }
    }

    QString activeFileExplorerRoot() const
    {
        if (m_fileExplorerView) {
            const QString p = QDir::cleanPath(m_fileExplorerView->property("rootPath").toString());
            if (!p.isEmpty() && QFileInfo(p).isDir()) {
                return p;
            }
        }
        QSettings feCfg(QStringLiteral("kate-plugins"), QStringLiteral("kate-file-explorer"));
        const QString saved = QDir::cleanPath(feCfg.value(QStringLiteral("lastRoot")).toString());
        if (!saved.isEmpty() && QFileInfo(saved).isDir()) {
            return saved;
        }
        return {};
    }

    void connectToKateProjectPlugin()
    {
        if (!m_window || m_kateProjectView) {
            return;
        }
        QObject *projView = m_window->pluginView(QStringLiteral("kateprojectplugin"));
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
            connect(projView, SIGNAL(pluginProjectAdded(QString, QString)), this, SLOT(onKateProjectChanged()));
        }
    }

    QString activeKateProjectBaseDir() const
    {
        if (!m_kateProjectView) {
            return {};
        }
        const QString baseDir = QDir::cleanPath(m_kateProjectView->property("projectBaseDir").toString());
        if (!baseDir.isEmpty() && QFileInfo(baseDir).isDir()) {
            return baseDir;
        }
        return {};
    }

    void detectAndSyncRepository()
    {
        if (!m_gitLens) {
            return;
        }
        connectToKateProjectPlugin();

        // 1. Active view local file
        if (m_window) {
            if (KTextEditor::View *v = m_window->activeView()) {
                if (v->document() && v->document()->url().isLocalFile()) {
                    const QString abs = v->document()->url().toLocalFile();
                    const QString root = GitEngine::findRepoRoot(abs);
                    if (!root.isEmpty()) {
                        m_gitLens->setActiveDocument(abs, v->cursorPosition().line());
                        if (BlameView *bv = m_blameViews.value(v).data()) {
                            m_gitLens->setBlameGutterChecked(bv->isGutterEnabled());
                        }
                        return;
                    }
                }
            }
        }

        // 2. Active Kate project plugin base directory
        const QString projBase = activeKateProjectBaseDir();
        if (!projBase.isEmpty()) {
            const QString root = GitEngine::findRepoRoot(projBase);
            if (!root.isEmpty()) {
                m_gitLens->setRepositoryRoot(root, false);
                return;
            }
        }

        // 3. Any open view in this window
        if (m_window) {
            for (KTextEditor::View *v : m_window->views()) {
                if (v && v->document() && v->document()->url().isLocalFile()) {
                    const QString abs = v->document()->url().toLocalFile();
                    const QString root = GitEngine::findRepoRoot(abs);
                    if (!root.isEmpty()) {
                        m_gitLens->setActiveDocument(abs, v->cursorPosition().line());
                        return;
                    }
                }
            }
        }

        // 4. Any open document in Kate's application (includes .ipynb / hidden raw documents)
        if (auto *ed = KTextEditor::Editor::instance()) {
            if (auto *app = ed->application()) {
                for (KTextEditor::Document *doc : app->documents()) {
                    if (doc && doc->url().isLocalFile()) {
                        const QString abs = doc->url().toLocalFile();
                        const QString root = GitEngine::findRepoRoot(abs);
                        if (!root.isEmpty()) {
                            m_gitLens->setActiveDocument(abs, 0);
                            return;
                        }
                    }
                }
            }
        }

        // 5. File Explorer's active or last-opened folder (covers Welcome tab startup!)
        connectToFileExplorerPlugin();
        const QString feRoot = activeFileExplorerRoot();
        if (!feRoot.isEmpty()) {
            const QString root = GitEngine::findRepoRoot(feRoot);
            if (!root.isEmpty()) {
                m_gitLens->setRepositoryRoot(root, false);
                return;
            }
        }

        // 6. GitLens's own last opened repository
        {
            QSettings glCfg(QStringLiteral("kate-plugins"), QStringLiteral("kate-git-blame"));
            const QString lastRepo = QDir::cleanPath(glCfg.value(QStringLiteral("lastRepoRoot")).toString());
            if (!lastRepo.isEmpty() && QFileInfo(lastRepo).isDir()) {
                const QString root = GitEngine::findRepoRoot(lastRepo);
                if (!root.isEmpty()) {
                    m_gitLens->setRepositoryRoot(root, false);
                    return;
                }
            }
        }

        // 7. Working directory fallback
        const QString cwdRoot = GitEngine::findRepoRoot(QDir::currentPath());
        if (!cwdRoot.isEmpty()) {
            m_gitLens->setRepositoryRoot(cwdRoot, false);
        }
    }

    void syncActiveViewToGitLens(KTextEditor::View *view)
    {
        if (!m_gitLens || !view || !view->document()) {
            return;
        }
        if (view->document()->url().isLocalFile()) {
            const QString abs = view->document()->url().toLocalFile();
            m_gitLens->setActiveDocument(abs, view->cursorPosition().line());
            if (m_gitLens->repoRoot().isEmpty()) {
                detectAndSyncRepository();
            }
        } else if (m_gitLens->repoRoot().isEmpty()) {
            detectAndSyncRepository();
        }
        if (BlameView *bv = m_blameViews.value(view).data()) {
            m_gitLens->setBlameGutterChecked(bv->isGutterEnabled());
        }
    }

    void onActiveViewChanged(KTextEditor::View *view)
    {
        if (view) {
            syncActiveViewToGitLens(view);
        } else if (m_gitLens && m_gitLens->repoRoot().isEmpty()) {
            detectAndSyncRepository();
        }
    }

    void toggleActiveBlameGutter()
    {
        if (!m_window) {
            return;
        }
        KTextEditor::View *v = m_window->activeView();
        if (!v) {
            return;
        }
        if (BlameView *bv = m_blameViews.value(v).data()) {
            const bool next = !bv->isGutterEnabled();
            bv->setGutterEnabled(next);
            if (m_gitLens) {
                m_gitLens->setBlameGutterChecked(next);
            }
        }
    }

    void openDiffTab(const QString &title, const QString &subtitle, const QString &diffText, const QString &commitHash)
    {
        if (!m_window) {
            return;
        }
        const QString tabKey = QStringLiteral("%1|%2|%3").arg(title, subtitle, commitHash);
        if (QPointer<GitDiffWidget> existing = m_diffTabsByKey.value(tabKey)) {
            existing->setDiffContent(title, subtitle, diffText, commitHash);
            m_window->activateWidget(existing);
            return;
        }

        auto *dw = new GitDiffWidget(false);
        if (auto *ed = KTextEditor::Editor::instance()) {
            dw->applyTheme(ed->theme());
        }
        dw->setDiffContent(title, subtitle, diffText, commitHash);
        if (m_window->addWidget(dw)) {
            m_diffTabs.append(dw);
            m_diffTabsByKey.insert(tabKey, dw);
            m_window->activateWidget(dw);
        } else {
            dw->deleteLater();
        }
    }

    void openRevisionDocument(const QString &suggestedName, const QString &content)
    {
        if (!m_window) {
            return;
        }
        if (KTextEditor::View *v = m_window->openUrl(QUrl())) {
            if (auto *doc = v->document()) {
                doc->setText(content);
                doc->setReadWrite(false);
                doc->setModified(false);
                Q_UNUSED(suggestedName);
            }
        }
    }

    QPointer<KTextEditor::MainWindow> m_window;
    QPointer<QObject> m_kateProjectView;
    QPointer<QObject> m_fileExplorerView;
    QPointer<QWidget> m_toolView;
    QPointer<GitLensWidget> m_gitLens;
    QHash<KTextEditor::View *, QPointer<BlameView>> m_blameViews;
    QList<QPointer<GitDiffWidget>> m_diffTabs;
    QHash<QString, QPointer<GitDiffWidget>> m_diffTabsByKey;
};

class BlamePlugin : public KTextEditor::Plugin
{
public:
    explicit BlamePlugin(QObject *parent)
        : KTextEditor::Plugin(parent)
    {
    }

    QObject *createView(KTextEditor::MainWindow *window) override
    {
        return new BlameWindow(window, this, this);
    }
};

K_PLUGIN_FACTORY_WITH_JSON(BlamePluginFactory, "katelineblameplugin.json", registerPlugin<BlamePlugin>();)

#include "plugin.moc"
