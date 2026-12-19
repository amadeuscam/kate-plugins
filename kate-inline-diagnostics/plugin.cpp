#include "diagnosticmodel.h"

#include <KPluginFactory>
#include <KSyntaxHighlighting/Theme>
#include <KTextEditor/Document>
#include <KTextEditor/Editor>
#include <KTextEditor/InlineNoteProvider>
#include <KTextEditor/MainWindow>
#include <KTextEditor/Plugin>
#include <KTextEditor/View>

#include <QAbstractItemModel>
#include <QAbstractProxyModel>
#include <QDynamicPropertyChangeEvent>
#include <QEvent>
#include <QFontMetrics>
#include <QFontMetricsF>
#include <QFrame>
#include <QLabel>
#include <QLoggingCategory>
#include <QPainter>
#include <QPointer>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTimer>
#include <QTreeView>
#include <QVBoxLayout>

#include <cmath>
#include <utility>

Q_LOGGING_CATEGORY(inlineDiagnosticsLog, "kate.inline.diagnostics", QtInfoMsg)

class DiagnosticCard : public QFrame
{
public:
    explicit DiagnosticCard(QWidget *parent)
        : QFrame(parent)
    {
        setObjectName(QStringLiteral("diagnosticDetailsCard"));
        setAttribute(Qt::WA_StyledBackground);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(16, 14, 16, 14);
        layout->setSpacing(8);
        m_heading = new QLabel(QStringLiteral("DIAGNOSTICOS"), this);
        QFont headingFont = m_heading->font();
        headingFont.setBold(true);
        m_heading->setFont(headingFont);
        layout->addWidget(m_heading);

        m_text = new QTextBrowser(this);
        m_text->setObjectName(QStringLiteral("diagnosticDetails"));
        m_text->setFrameShape(QFrame::NoFrame);
        m_text->setOpenLinks(false);
        m_text->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_text->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_text->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        m_text->document()->setDocumentMargin(0);
        layout->addWidget(m_text);
    }

    void showDiagnostic(const InlineDiagnostic &diagnostic, const QPoint &globalPos)
    {
        const QPalette colors = parentWidget()->palette();
        const QColor background = colors.color(QPalette::Window);
        const QColor text = colors.color(QPalette::WindowText);
        const QColor border = colors.color(QPalette::Mid);
        const QColor accent = colors.color(QPalette::Highlight);
        setStyleSheet(QStringLiteral(
                          "QFrame#diagnosticDetailsCard { background-color: %1; color: %2; "
                          "border: 1px solid %3; border-radius: 8px; } "
                          "QFrame#diagnosticDetailsCard QLabel { color: %2; background: transparent; border: 0; } "
                          "QFrame#diagnosticDetailsCard QTextBrowser { color: %2; background: transparent; border: 0; }")
                          .arg(background.name(), text.name(), border.name()));
        m_heading->setStyleSheet(QStringLiteral("color: %1;").arg(accent.name()));

        QString html;
        const auto theme = KTextEditor::Editor::instance()->theme();
        for (const auto &detail : diagnostic.details) {
            const auto style = detail.severity == 1 ? KSyntaxHighlighting::Theme::Error : KSyntaxHighlighting::Theme::Warning;
            const QColor severityColor = QColor::fromRgba(theme.textColor(style));
            const QString title = detail.severity == 1 ? QStringLiteral("Error") : QStringLiteral("Aviso");
            QString message = detail.message.toHtmlEscaped();
            message.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
            html += QStringLiteral("<p><b><span style=\"color:%1\">%2</span></b><br>%3</p>")
                        .arg(severityColor.name(), title, message);
        }
        m_text->setHtml(html);
        setUpdatesEnabled(false);
        const int cardWidth = qMax(1, qMin(520, parentWidget()->width()));
        setFixedWidth(cardWidth);
        const int textWidth = qMax(1, cardWidth - 50);
        m_text->document()->setTextWidth(textWidth);
        const int maximumTextHeight = qMax(30, parentWidget()->height() - m_heading->sizeHint().height() - 70);
        const int textHeight = qBound(30, qCeil(m_text->document()->size().height()) + 8, maximumTextHeight);
        m_text->setFixedHeight(textHeight);
        adjustSize();

        const QPoint anchor = parentWidget()->mapFromGlobal(globalPos);
        const QRect bounds = parentWidget()->rect();
        const int x = qBound(0, anchor.x() + 14, qMax(0, bounds.width() - width()));
        int y = anchor.y() + 20;
        if (y + height() > bounds.height()) {
            y = anchor.y() - height() - 12;
        }
        move(x, qBound(0, y, qMax(0, bounds.height() - height())));
        show();
        raise();
        setUpdatesEnabled(true);
    }

private:
    QLabel *m_heading;
    QTextBrowser *m_text;
};

class DiagnosticNotes : public KTextEditor::InlineNoteProvider
{
public:
    DiagnosticNotes(KTextEditor::View *view, QAbstractItemModel *model, QObject *parent)
        : m_view(view)
        , m_model(model)
    {
        setParent(parent);
        m_refreshTimer.setSingleShot(true);
        m_refreshTimer.setInterval(50);
        connect(&m_refreshTimer, &QTimer::timeout, this, [this] { refresh(); });
        m_hideTimer.setSingleShot(true);
        m_hideTimer.setInterval(250);
        connect(&m_hideTimer, &QTimer::timeout, this, [this] {
            if (!m_overNote && !m_overCard && m_card) {
                m_card->hide();
            }
        });
        const auto queue = [this] { m_refreshTimer.start(); };
        connect(model, &QAbstractItemModel::rowsInserted, this, queue);
        connect(model, &QAbstractItemModel::rowsRemoved, this, queue);
        connect(model, &QAbstractItemModel::modelReset, this, queue);
        connect(model, &QAbstractItemModel::dataChanged, this, queue);
        connect(model, &QAbstractItemModel::layoutChanged, this, queue);
        connect(model, &QObject::destroyed, this, [this] {
            m_refreshTimer.stop();
            hideCard();
            m_diagnostics.clear();
            Q_EMIT inlineNotesReset();
        });
        connect(view->document(), &KTextEditor::Document::textChanged, this, [this] {
            m_refreshTimer.stop();
            hideCard();
            m_diagnostics.clear();
            Q_EMIT inlineNotesReset();
        });
        connect(view->document(), &KTextEditor::Document::documentUrlChanged, this, queue);
        connect(view, &KTextEditor::View::displayRangeChanged, this, [this] { hideCard(); });
        connect(view, &KTextEditor::View::configChanged, this, [this] {
            hideCard();
            Q_EMIT inlineNotesReset();
        });
        view->installEventFilter(this);
        connect(view, &QObject::destroyed, this, &QObject::deleteLater);
        view->registerInlineNoteProvider(this);
        refresh();
    }

    ~DiagnosticNotes() override
    {
        delete m_card;
        if (m_view) {
            m_view->removeEventFilter(this);
            m_view->unregisterInlineNoteProvider(this);
        }
    }

    QList<int> inlineNotes(int line) const override
    {
        if (!m_view || !m_diagnostics.contains(line) || isCoveredByCopilot(line)) {
            return {};
        }
        const auto blame = m_view->property("_kateLineBlameInline").toMap();
        if (!blame.isEmpty() && blame.value(QStringLiteral("line")).toInt() == line) {
            // Separate providers' virtual columns do not reserve space for each other in Kate.
            const QFont font = m_view->configValue(QStringLiteral("font")).value<QFont>();
            const QFontMetrics metrics(font);
            const QFontMetricsF metricsF(font);
            const qreal spaceWidth = qMax<qreal>(1.0, metricsF.horizontalAdvance(QLatin1Char(' ')));
            const QString blameText = blame.value(QStringLiteral("text")).toString();
            const qreal blameWidth = qMax<qreal>(metrics.horizontalAdvance(blameText), metricsF.horizontalAdvance(blameText)) + 8.0;
            const int blameCols = static_cast<int>(std::ceil(blameWidth / spaceWidth));
            return {m_view->document()->lineLength(line) + 4 + blameCols + 2};
        }
        return {m_view->document()->lineLength(line) + 2};
    }

    QSize inlineNoteSize(const KTextEditor::InlineNote &note) const override
    {
        const auto it = m_diagnostics.constFind(note.position().line());
        if (it == m_diagnostics.cend()) {
            return {};
        }
        QFont font = note.font();
        font.setItalic(true);
        const QFontMetrics metrics(font);
        return {metrics.horizontalAdvance(noteText(*it)) + 16, note.lineHeight()};
    }

    void paintInlineNote(const KTextEditor::InlineNote &note, QPainter &painter, Qt::LayoutDirection) const override
    {
        const auto it = m_diagnostics.constFind(note.position().line());
        if (it == m_diagnostics.cend()) {
            return;
        }
        QFont font = note.font();
        font.setItalic(true);
        painter.setFont(font);
        const auto style = it->severity == 1 ? KSyntaxHighlighting::Theme::Error : KSyntaxHighlighting::Theme::Warning;
        QColor color = QColor::fromRgba(KTextEditor::Editor::instance()->theme().textColor(style));
        QColor background = color;
        background.setAlpha(32);
        const QRect rect(QPoint(0, 0), inlineNoteSize(note));
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(background);
        painter.drawRoundedRect(rect.adjusted(0, 1, -1, -1), 4, 4);
        painter.setPen(color);
        painter.drawText(rect.adjusted(6, 0, -6, 0), Qt::AlignVCenter | Qt::AlignLeft, noteText(*it));
    }

    void inlineNoteFocusInEvent(const KTextEditor::InlineNote &note, const QPoint &globalPos) override
    {
        const auto it = m_diagnostics.constFind(note.position().line());
        if (!m_view || it == m_diagnostics.cend() || isCoveredByCopilot(note.position().line())) {
            return;
        }
        if (!m_card) {
            m_card = new DiagnosticCard(m_view);
            m_card->installEventFilter(this);
        }
        m_view->setProperty("_kateInlineHoverOwner", QStringLiteral("diagnostics"));
        m_overNote = true;
        m_hideTimer.stop();
        m_card->showDiagnostic(*it, globalPos);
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
                       && (static_cast<QDynamicPropertyChangeEvent *>(event)->propertyName() == "_kateLineBlameInline"
                           || static_cast<QDynamicPropertyChangeEvent *>(event)->propertyName() == "_kateCopilotGhostInline")) {
                hideCard();
                Q_EMIT inlineNotesReset();
            } else if (event->type() == QEvent::DynamicPropertyChange
                       && static_cast<QDynamicPropertyChangeEvent *>(event)->propertyName() == "_kateInlineHoverOwner"
                       && m_view->property("_kateInlineHoverOwner").toString() != QLatin1String("diagnostics")) {
                hideCard();
            }
        }
        return KTextEditor::InlineNoteProvider::eventFilter(watched, event);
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

    void hideCard()
    {
        m_hideTimer.stop();
        m_overNote = false;
        m_overCard = false;
        if (m_card) {
            m_card->hide();
        }
    }

    QString noteText(const InlineDiagnostic &diagnostic) const
    {
        const QString prefix = diagnostic.severity == 1 ? QStringLiteral("Error: ") : QStringLiteral("Aviso: ");
        const QString suffix = diagnostic.count > 1 ? QStringLiteral(" (+%1)").arg(diagnostic.count - 1) : QString();
        return prefix + diagnostic.message + suffix;
    }

    void refresh()
    {
        if (!m_view || !m_model) {
            return;
        }
        const auto diagnostics = readDiagnostics(m_model, m_view->document()->url());
        if (m_diagnostics == diagnostics) {
            return;
        }
        hideCard();
        m_diagnostics = diagnostics;
        int errors = 0;
        int warnings = 0;
        for (const auto &diagnostic : std::as_const(m_diagnostics)) {
            diagnostic.severity == 1 ? ++errors : ++warnings;
        }
        qCDebug(inlineDiagnosticsLog) << "Inline errors:" << errors << "warnings:" << warnings;
        Q_EMIT inlineNotesReset();
    }

    QPointer<KTextEditor::View> m_view;
    QPointer<QAbstractItemModel> m_model;
    QPointer<DiagnosticCard> m_card;
    QTimer m_refreshTimer;
    QTimer m_hideTimer;
    QHash<int, InlineDiagnostic> m_diagnostics;
    bool m_overNote = false;
    bool m_overCard = false;
};

class DiagnosticWindow : public QObject
{
public:
    DiagnosticWindow(KTextEditor::MainWindow *window, QObject *parent)
        : QObject(parent)
    {
        QObject *diagnosticsView = window->property("diagnosticsView").value<QObject *>();
        auto *tree = diagnosticsView ? diagnosticsView->findChild<QTreeView *>() : nullptr;
        QAbstractItemModel *model = tree ? tree->model() : nullptr;
        while (auto *proxy = qobject_cast<QAbstractProxyModel *>(model)) {
            model = proxy->sourceModel();
        }
        if (!model) {
            const QString message = QStringLiteral("Diagnosticos en linea: no se pudo acceder al modelo de diagnosticos de Kate.");
            qWarning().noquote() << message;
            window->showMessage({{QStringLiteral("text"), message},
                                 {QStringLiteral("type"), QStringLiteral("Warning")},
                                 {QStringLiteral("category"), QStringLiteral("Diagnosticos en linea")}});
            return;
        }
        qCDebug(inlineDiagnosticsLog) << "Connected to Kate diagnostics model";
        const auto addView = [this, model](KTextEditor::View *view) {
            if (view && !m_views.contains(view)) {
                m_views.insert(view);
                connect(view, &QObject::destroyed, this, [this, view] { m_views.remove(view); });
                new DiagnosticNotes(view, model, this);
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

class DiagnosticPlugin : public KTextEditor::Plugin
{
public:
    explicit DiagnosticPlugin(QObject *parent)
        : KTextEditor::Plugin(parent)
    {
    }

    QObject *createView(KTextEditor::MainWindow *window) override
    {
        return new DiagnosticWindow(window, this);
    }
};

K_PLUGIN_FACTORY_WITH_JSON(DiagnosticPluginFactory, "kateinlinediagnosticsplugin.json", registerPlugin<DiagnosticPlugin>();)

#include "plugin.moc"
