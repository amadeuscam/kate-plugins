#include "completionstyler.h"
#include "sighelpclient.h"
#include "signatureparser.h"
#include "signaturepopup.h"

#include <KActionCollection>
#include <KPluginFactory>
#include <KTextEditor/Cursor>
#include <KTextEditor/Document>
#include <KTextEditor/MainWindow>
#include <KTextEditor/Plugin>
#include <KTextEditor/Range>
#include <KTextEditor/View>
#include <KXMLGUIClient>
#include <KXMLGUIFactory>

#include <QAction>
#include <QEvent>
#include <QKeyEvent>
#include <QKeySequence>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QUrl>

class SignatureHelpPluginView : public QObject, public KXMLGUIClient
{
    Q_OBJECT

public:
    SignatureHelpPluginView(KTextEditor::Plugin *plugin, KTextEditor::MainWindow *mainWindow)
        : QObject(mainWindow)
        , m_mainWindow(mainWindow)
    {
        Q_UNUSED(plugin);
        m_client = new SigHelpClient(this);
        m_popup = new SignaturePopupWidget();
        m_completionStyler = new CompletionStyler(mainWindow, this);

        connect(m_client, &SigHelpClient::signatureHelpReady, this, &SignatureHelpPluginView::onSignatureHelpReady);

        m_queryTimer.setSingleShot(true);
        m_queryTimer.setInterval(60);
        connect(&m_queryTimer, &QTimer::timeout, this, &SignatureHelpPluginView::executePendingQuery);

        auto *triggerAct = actionCollection()->addAction(QStringLiteral("kate_signature_help_trigger"));
        triggerAct->setText(QStringLiteral("Parameter Hints: Show Function Parameters"));
        actionCollection()->setDefaultShortcut(triggerAct, QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Space));
        connect(triggerAct, &QAction::triggered, this, &SignatureHelpPluginView::triggerManually);

        m_autoToggleAct = actionCollection()->addAction(QStringLiteral("kate_signature_help_auto"));
        m_autoToggleAct->setText(QStringLiteral("Parameter Hints: Trigger Automatically"));
        m_autoToggleAct->setCheckable(true);
        m_autoToggleAct->setChecked(true);
        connect(m_autoToggleAct, &QAction::toggled, this, [this](bool enabled) {
            m_autoEnabled = enabled;
            if (!enabled) {
                hideAll();
            }
        });

        auto *styleCompAct = actionCollection()->addAction(QStringLiteral("kate_completion_modern_style"));
        styleCompAct->setText(QStringLiteral("Completion Popup: Modern VS Code Style"));
        styleCompAct->setCheckable(true);
        styleCompAct->setChecked(true);
        connect(styleCompAct, &QAction::toggled, this, [this](bool enabled) {
            if (m_completionStyler) {
                m_completionStyler->setEnabled(enabled);
            }
        });

        if (m_mainWindow->guiFactory()) {
            m_mainWindow->guiFactory()->addClient(this);
        }

        connect(m_mainWindow, &KTextEditor::MainWindow::viewCreated, this, &SignatureHelpPluginView::attachToView);
        connect(m_mainWindow, &KTextEditor::MainWindow::viewChanged, this, [this](KTextEditor::View *v) {
            hideAll();
            if (v) {
                attachToView(v);
            }
        });

        const auto existing = m_mainWindow->views();
        for (KTextEditor::View *v : existing) {
            attachToView(v);
        }
    }

    ~SignatureHelpPluginView() override
    {
        m_queryTimer.stop();
        if (m_client) {
            m_client->cancel();
        }
        const auto copy = m_attachedViews;
        for (KTextEditor::View *v : copy) {
            detachFromView(v);
        }
        delete m_popup.data();
        if (m_mainWindow && m_mainWindow->guiFactory()) {
            m_mainWindow->guiFactory()->removeClient(this);
        }
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (!m_popup || !m_popup->isVisible()) {
            return QObject::eventFilter(watched, event);
        }

        if (event->type() == QEvent::FocusOut) {
            hideAll();
            return QObject::eventFilter(watched, event);
        }

        if (event->type() == QEvent::KeyPress) {
            auto *ke = static_cast<QKeyEvent *>(event);
            if (ke->key() == Qt::Key_Escape && ke->modifiers() == Qt::NoModifier) {
                hideAll();
                event->accept();
                return true;
            }
            if (ke->key() == Qt::Key_Up && ke->modifiers() == Qt::AltModifier) {
                m_popup->previousSignature();
                event->accept();
                return true;
            }
            if (ke->key() == Qt::Key_Down && ke->modifiers() == Qt::AltModifier) {
                m_popup->nextSignature();
                event->accept();
                return true;
            }
        }
        return QObject::eventFilter(watched, event);
    }

private Q_SLOTS:
    void triggerManually()
    {
        KTextEditor::View *view = m_mainWindow ? m_mainWindow->activeView() : nullptr;
        if (!view || !view->document()) {
            return;
        }
        attachToView(view);
        m_pendingView = view;
        m_pendingManual = true;
        m_queryTimer.stop();
        executePendingQuery();
    }

    void executePendingQuery()
    {
        KTextEditor::View *view = m_pendingView.data();
        if (!view || !m_mainWindow || view != m_mainWindow->activeView() || !view->document()) {
            return;
        }
        KTextEditor::Document *doc = view->document();
        const QUrl url = doc->url();
        if (!url.isLocalFile()) {
            return;
        }

        const KTextEditor::Cursor cur = view->cursorPosition();
        if (!m_pendingManual) {
            const int startLine = qMax(0, cur.line() - 25);
            const QString prefix = doc->text(KTextEditor::Range(KTextEditor::Cursor(startLine, 0), cur));
            if (!SignatureParser::isInsideFunctionCall(prefix)) {
                hideAll();
                return;
            }
        }

        m_pendingCursor = cur;
        m_pendingReqId = m_client->requestSignatureHelp(url.toString(QUrl::FullyEncoded), cur.line(), cur.column());
    }

    void onSignatureHelpReady(int requestId, const SignatureHelpData &data)
    {
        if (requestId != m_pendingReqId) {
            return;
        }
        KTextEditor::View *view = m_pendingView.data();
        if (!view || !m_mainWindow || view != m_mainWindow->activeView() || data.isEmpty()) {
            if (m_popup) {
                m_popup->hidePopup();
            }
            return;
        }
        if (m_popup) {
            m_popup->showSignature(view, view->cursorPosition(), data);
        }
    }

private:
    void hideAll()
    {
        m_queryTimer.stop();
        m_pendingReqId = -1;
        if (m_client) {
            m_client->cancel();
        }
        if (m_popup) {
            m_popup->hidePopup();
        }
    }

    void scheduleQuery(KTextEditor::View *view, int delayMs, bool manual = false)
    {
        m_pendingView = view;
        m_pendingManual = manual;
        m_queryTimer.start(delayMs);
    }

    void attachToView(KTextEditor::View *view)
    {
        if (!view || m_attachedViews.contains(view)) {
            return;
        }
        m_attachedViews.insert(view);
        view->installEventFilter(this);
        if (QWidget *proxy = view->focusProxy()) {
            proxy->installEventFilter(this);
        }

        connect(view, &QObject::destroyed, this, [this, view]() {
            m_attachedViews.remove(view);
            if (m_pendingView == view) {
                hideAll();
            }
        });

        connect(view, &KTextEditor::View::displayRangeChanged, this, [this, view]() {
            if (m_popup && m_popup->isShowingForView(view)) {
                hideAll();
            }
        });

        connect(view, &KTextEditor::View::cursorPositionChanged, this, [this](KTextEditor::View *v, const KTextEditor::Cursor &pos) {
            if (!m_autoEnabled || !v || !v->document() || !m_mainWindow || v != m_mainWindow->activeView()) {
                return;
            }
            if (!m_popup || !m_popup->isShowingForView(v)) {
                return;
            }
            const int startLine = qMax(0, pos.line() - 25);
            const QString prefix = v->document()->text(KTextEditor::Range(KTextEditor::Cursor(startLine, 0), pos));
            if (!SignatureParser::isInsideFunctionCall(prefix)) {
                hideAll();
                return;
            }
            scheduleQuery(v, 75, false);
        });

        if (KTextEditor::Document *doc = view->document()) {
            QPointer<SignatureHelpPluginView> self(this);
            QPointer<KTextEditor::View> safeView(view);
            connect(doc, &KTextEditor::Document::textInserted, view,
                    [self, safeView](KTextEditor::Document *d, const KTextEditor::Cursor &pos, const QString &text) {
                        Q_UNUSED(pos);
                        if (!self || !safeView || !d || !self->m_mainWindow || self->m_mainWindow->activeView() != safeView.data()) {
                            return;
                        }
                        if (text.isEmpty()) {
                            return;
                        }

                        // 1. Multi-import auto-completion (Python, TypeScript/JavaScript, Rust)
                        {
                            const KTextEditor::Cursor cur = safeView->cursorPosition();
                            const QString linePrefix = d->text(KTextEditor::Range(KTextEditor::Cursor(cur.line(), 0), cur));
                            const int ctxStart = qMax(0, cur.line() - 12);
                            const QString recentLines = d->text(KTextEditor::Range(KTextEditor::Cursor(ctxStart, 0), cur));
                            if (SignatureParser::shouldTriggerMultiImport(d->highlightingMode(), d->documentName(), linePrefix, recentLines, text)) {
                                QTimer::singleShot(35, safeView.data(), [safeView]() {
                                    if (safeView && !safeView->isCompletionActive()) {
                                        safeView->forceCompletion();
                                    }
                                });
                            }
                        }

                        if (!self->m_autoEnabled) {
                            return;
                        }

                        // 2. VS Code-style floating Parameter Hints on '(' / '()' / ',' or while already inside a call
                        const bool triggerChar = text.contains(QLatin1Char('(')) || text.contains(QLatin1Char(','));
                        const bool closedParen = text.contains(QLatin1Char(')')) && !text.contains(QLatin1Char('('));
                        const bool popupActive = self->m_popup && self->m_popup->isShowingForView(safeView.data());

                        if (triggerChar || popupActive || closedParen) {
                            self->scheduleQuery(safeView.data(), triggerChar ? 60 : 90, false);
                        }
                    });
        }
    }

    void detachFromView(KTextEditor::View *view)
    {
        if (!view || !m_attachedViews.contains(view)) {
            return;
        }
        m_attachedViews.remove(view);
        view->removeEventFilter(this);
        if (QWidget *proxy = view->focusProxy()) {
            proxy->removeEventFilter(this);
        }
    }

    KTextEditor::MainWindow *m_mainWindow = nullptr;
    SigHelpClient *m_client = nullptr;
    QPointer<SignaturePopupWidget> m_popup;
    CompletionStyler *m_completionStyler = nullptr;
    QSet<KTextEditor::View *> m_attachedViews;
    QPointer<KTextEditor::View> m_pendingView;
    KTextEditor::Cursor m_pendingCursor = KTextEditor::Cursor::invalid();
    int m_pendingReqId = -1;
    bool m_pendingManual = false;
    bool m_autoEnabled = true;
    QTimer m_queryTimer;
    QAction *m_autoToggleAct = nullptr;
};

class SignatureHelpPlugin : public KTextEditor::Plugin
{
    Q_OBJECT

public:
    explicit SignatureHelpPlugin(QObject *parent = nullptr, const QVariantList & = {})
        : KTextEditor::Plugin(parent)
    {
    }

    QObject *createView(KTextEditor::MainWindow *mainWindow) override
    {
        return new SignatureHelpPluginView(this, mainWindow);
    }
};

K_PLUGIN_FACTORY_WITH_JSON(SignatureHelpPluginFactory, "katesignaturehelpplugin.json", registerPlugin<SignatureHelpPlugin>();)

#include "plugin.moc"
