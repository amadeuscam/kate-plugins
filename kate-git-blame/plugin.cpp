#include "blameparser.h"

#include <KPluginFactory>
#include <KTextEditor/Document>
#include <KTextEditor/InlineNoteProvider>
#include <KTextEditor/MainWindow>
#include <KTextEditor/Plugin>
#include <KTextEditor/View>

#include <QEvent>
#include <QDynamicPropertyChangeEvent>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QTextLayout>
#include <QTimer>
#include <QVBoxLayout>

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
        m_heading = new QLabel(QStringLiteral("GIT BLAME"), this);
        QFont headingFont = m_heading->font();
        headingFont.setBold(true);
        m_heading->setFont(headingFont);
        headingLayout->addWidget(m_heading);
        headingLayout->addStretch();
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
        metadataLayout->addRow(QStringLiteral("Fecha"), m_date);
        metadataLayout->addRow(QStringLiteral("Commit"), m_hash);
        detailsLayout->addLayout(metadataLayout);
        layout->addWidget(m_details);
    }

    void showLine(const BlameLine &line, const QPoint &globalPos)
    {
        const QPalette colors = parentWidget()->palette();
        const QColor background = colors.color(QPalette::Window);
        const QColor text = colors.color(QPalette::WindowText);
        const QColor border = colors.color(QPalette::Mid);
        const QColor accent = colors.color(QPalette::Highlight);
        setStyleSheet(QStringLiteral(
                          "QFrame#blameDetailsCard { background-color: %1; color: %2; "
                          "border: 1px solid %3; border-radius: 8px; } "
                          "QFrame#blameDetailsCard QLabel { color: %2; background: transparent; border: 0; }")
                          .arg(background.name(), text.name(), border.name()));
        m_heading->setStyleSheet(QStringLiteral("color: %1;").arg(accent.name()));
        QIcon gitIcon = QIcon::fromTheme(QStringLiteral("git"));
        if (gitIcon.isNull()) {
            gitIcon = QIcon::fromTheme(QStringLiteral("preferences-git"));
        }
        m_gitIcon->setVisible(!gitIcon.isNull());
        if (!gitIcon.isNull()) {
            m_gitIcon->setPixmap(gitIcon.pixmap(m_gitIcon->size(), devicePixelRatioF()));
        }
        m_summary->setText(line.uncommitted ? QStringLiteral("Sin confirmar") : line.summary);
        m_details->setVisible(!line.uncommitted);
        if (line.uncommitted) {
            m_summary->setText(QStringLiteral("Esta linea tiene cambios sin confirmar"));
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
        }
        setUpdatesEnabled(false);
        setFixedWidth(qMax(1, qMin(460, parentWidget()->width())));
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

private:
    QLabel *m_heading;
    QLabel *m_gitIcon;
    QLabel *m_summary;
    QWidget *m_details;
    QLabel *m_avatar;
    QLabel *m_author;
    QLabel *m_email;
    QLabel *m_date;
    QLabel *m_hash;
};

class BlameView : public KTextEditor::InlineNoteProvider
{
public:
    BlameView(KTextEditor::View *view, QObject *parent)
        : m_view(view)
    {
        setParent(parent);
        m_timer.setSingleShot(true);
        m_timer.setInterval(600);
        connect(&m_timer, &QTimer::timeout, this, [this] { refresh(); });
        m_hideTimer.setSingleShot(true);
        m_hideTimer.setInterval(250);
        connect(&m_hideTimer, &QTimer::timeout, this, [this] {
            if (!m_overNote && !m_overCard && m_card) {
                m_card->hide();
            }
        });
        auto *doc = view->document();
        connect(doc, &KTextEditor::Document::textChanged, this, [this] { schedule(); });
        connect(doc, &KTextEditor::Document::documentUrlChanged, this, [this] { schedule(); });
        connect(doc, &KTextEditor::Document::documentSavedOrUploaded, this, [this] { schedule(); });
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
            }
        });
        connect(view, &KTextEditor::View::displayRangeChanged, this, [this] { hideCard(); });
        view->installEventFilter(this);
        connect(view, &QObject::destroyed, this, &QObject::deleteLater);
        view->registerInlineNoteProvider(this);
        schedule();
    }

    ~BlameView() override
    {
        delete m_card;
        if (m_view) {
            m_view->setProperty("_kateLineBlameInline", QVariant());
            m_view->removeEventFilter(this);
            m_view->unregisterInlineNoteProvider(this);
        }
        cancelProcess();
    }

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
        }
        m_view->setProperty("_kateInlineHoverOwner", QStringLiteral("blame"));
        m_overNote = true;
        m_hideTimer.stop();
        m_card->showLine(m_lines.at(index), globalPos);
    }

    void inlineNoteFocusOutEvent(const KTextEditor::InlineNote &) override
    {
        m_overNote = false;
        m_hideTimer.start();
    }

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
            } else if (event->type() == QEvent::DynamicPropertyChange
                       && static_cast<QDynamicPropertyChangeEvent *>(event)->propertyName() == "_kateCopilotGhostInline") {
                hideCard();
                publishInlineNote();
                if (m_cursorLine >= 0) {
                    Q_EMIT inlineNotesChanged(m_cursorLine);
                } else {
                    Q_EMIT inlineNotesReset();
                }
            } else if (event->type() == QEvent::DynamicPropertyChange
                       && static_cast<QDynamicPropertyChangeEvent *>(event)->propertyName() == "_kateInlineHoverOwner"
                       && m_view->property("_kateInlineHoverOwner").toString() != QLatin1String("blame")) {
                hideCard();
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
                qWarning("Git Blame por linea: %s", qPrintable(process->errorString()));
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
                    publishInlineNote();
                    Q_EMIT inlineNotesReset();
                } else {
                    qWarning("Git Blame por linea: respuesta de git invalida");
                }
            } else {
                qInfo("Git Blame por linea: %s", process->readAllStandardError().constData());
            }
            process->deleteLater();
        });
        process->start();
    }

    QPointer<KTextEditor::View> m_view;
    QPointer<QProcess> m_process;
    QPointer<BlameCard> m_card;
    QTimer m_timer;
    QTimer m_hideTimer;
    QVector<BlameLine> m_lines;
    int m_cursorLine = -1;
    bool m_overNote = false;
    bool m_overCard = false;
};

class BlameWindow : public QObject
{
public:
    BlameWindow(KTextEditor::MainWindow *window, QObject *parent)
        : QObject(parent)
    {
        const auto addView = [this](KTextEditor::View *view) {
            if (view && !m_views.contains(view)) {
                m_views.insert(view);
                connect(view, &QObject::destroyed, this, [this, view] { m_views.remove(view); });
                new BlameView(view, this);
            }
        };
        connect(window, &KTextEditor::MainWindow::viewCreated, this, addView);
        for (auto *view : window->views()) {
            addView(view);
        }
    }

private:
    QSet<KTextEditor::View *> m_views;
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
        return new BlameWindow(window, this);
    }
};

K_PLUGIN_FACTORY_WITH_JSON(BlamePluginFactory, "katelineblameplugin.json", registerPlugin<BlamePlugin>();)

#include "plugin.moc"
