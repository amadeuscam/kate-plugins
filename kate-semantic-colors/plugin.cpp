#include "fallbacktokenizer.h"
#include "semantictokenclient.h"
#include "semantictokens.h"
#include "themepalette.h"

#include <KActionCollection>
#include <KPluginFactory>
#include <KTextEditor/Document>
#include <KTextEditor/MainWindow>
#include <KTextEditor/MovingRange>
#include <KTextEditor/Plugin>
#include <KTextEditor/View>
#include <KXMLGUIClient>
#include <KXMLGUIFactory>

#include <QAction>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QUrl>

namespace
{
constexpr qreal kSemanticZDepth = -600.0;
constexpr int kMaxFullFallbackLines = 5000;
constexpr int kViewportPaddingLines = 220;
constexpr int kMaxTokensApplied = 35000;
} // namespace

class SemanticColorsPluginView : public QObject, public KXMLGUIClient
{
    Q_OBJECT

public:
    SemanticColorsPluginView(KTextEditor::Plugin *plugin, KTextEditor::MainWindow *mainWindow)
        : QObject(mainWindow)
        , m_mainWindow(mainWindow)
    {
        Q_UNUSED(plugin);
        m_client = new SemanticTokenClient(this);
        connect(m_client, &SemanticTokenClient::tokensReady, this, &SemanticColorsPluginView::onLspTokensReady);

        m_refreshTimer.setSingleShot(true);
        m_refreshTimer.setInterval(140);
        connect(&m_refreshTimer, &QTimer::timeout, this, &SemanticColorsPluginView::refreshActiveView);

        m_toggleAct = actionCollection()->addAction(QStringLiteral("kate_semantic_colors_toggle"));
        m_toggleAct->setText(QStringLiteral("Semantic Colors: Activar resaltado estilo VS Code"));
        m_toggleAct->setCheckable(true);
        m_toggleAct->setChecked(true);
        connect(m_toggleAct, &QAction::toggled, this, [this](bool enabled) {
            m_enabled = enabled;
            if (!enabled) {
                clearAllDocuments();
            } else {
                scheduleRefresh(20);
            }
        });

        auto *reloadAct = actionCollection()->addAction(QStringLiteral("kate_semantic_colors_reload"));
        reloadAct->setText(QStringLiteral("Semantic Colors: Recargar tema y reglas"));
        connect(reloadAct, &QAction::triggered, this, [this]() {
            m_lastThemeName.clear();
            scheduleRefresh(10);
        });

        auto *editRulesAct = actionCollection()->addAction(QStringLiteral("kate_semantic_colors_edit_rules"));
        editRulesAct->setText(QStringLiteral("Semantic Colors: Editar reglas personalizadas (JSON)"));
        connect(editRulesAct, &QAction::triggered, this, &SemanticColorsPluginView::openUserRulesFile);

        if (m_mainWindow->guiFactory()) {
            m_mainWindow->guiFactory()->addClient(this);
        }

        connect(m_mainWindow, &KTextEditor::MainWindow::viewCreated, this, &SemanticColorsPluginView::attachToView);
        connect(m_mainWindow, &KTextEditor::MainWindow::viewChanged, this, [this](KTextEditor::View *v) {
            if (v) {
                attachToView(v);
                scheduleRefresh(30);
            }
        });

        const auto existing = m_mainWindow->views();
        for (KTextEditor::View *v : existing) {
            attachToView(v);
        }
        scheduleRefresh(80);
    }

    ~SemanticColorsPluginView() override
    {
        m_refreshTimer.stop();
        if (m_client) {
            m_client->cancel();
        }
        clearAllDocuments();
        if (m_mainWindow && m_mainWindow->guiFactory()) {
            m_mainWindow->guiFactory()->removeClient(this);
        }
    }

private Q_SLOTS:
    void openUserRulesFile()
    {
        const QString path = ThemePalette::defaultUserConfigPath();
        QFileInfo fi(path);
        QDir().mkpath(fi.absolutePath());
        if (!fi.exists()) {
            QFile f(path);
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                f.write(ThemePalette::sampleUserConfigJson().toUtf8());
            }
        }
        if (m_mainWindow) {
            m_mainWindow->openUrl(QUrl::fromLocalFile(path));
        }
    }

    void refreshActiveView()
    {
        if (!m_enabled || !m_mainWindow) {
            return;
        }
        KTextEditor::View *view = m_mainWindow->activeView();
        if (!view || !view->document()) {
            return;
        }
        KTextEditor::Document *doc = view->document();
        ensurePaletteSynced(view);

        const QUrl url = doc->url();
        if (url.isLocalFile()) {
            m_pendingDoc = doc;
            m_pendingView = view;
            m_pendingReqId = m_client->requestTokens(url.toString(QUrl::FullyEncoded));
        } else {
            applyFallbackHighlighting(view, doc);
        }
    }

    void onLspTokensReady(int requestId, const QString &uri, bool supported, const QVector<SemanticToken> &tokens)
    {
        if (!m_enabled || requestId != m_pendingReqId) {
            return;
        }
        KTextEditor::View *view = m_pendingView.data();
        KTextEditor::Document *doc = m_pendingDoc.data();
        if (!view || !doc || view->document() != doc) {
            return;
        }
        if (doc->url().toString(QUrl::FullyEncoded) != uri) {
            return;
        }

        ensurePaletteSynced(view);

        if (supported && !tokens.isEmpty()) {
            applyTokens(doc, tokens);
        } else {
            applyFallbackHighlighting(view, doc);
        }
    }

private:
    void scheduleRefresh(int delayMs)
    {
        if (!m_enabled) {
            return;
        }
        m_refreshTimer.start(delayMs);
    }

    void ensurePaletteSynced(KTextEditor::View *view)
    {
        if (!view) {
            return;
        }
        const KSyntaxHighlighting::Theme theme = view->theme();
        if (m_lastThemeName != theme.name()) {
            m_palette.rebuild(theme);
            m_lastThemeName = theme.name();
        }
    }

    void clearDocumentRanges(KTextEditor::Document *doc)
    {
        auto it = m_docRanges.find(doc);
        if (it == m_docRanges.end()) {
            return;
        }
        qDeleteAll(it.value());
        it.value().clear();
        m_docRanges.erase(it);
    }

    void clearAllDocuments()
    {
        for (auto it = m_docRanges.begin(); it != m_docRanges.end(); ++it) {
            qDeleteAll(it.value());
        }
        m_docRanges.clear();
    }

    void applyTokens(KTextEditor::Document *doc, const QVector<SemanticToken> &tokens)
    {
        if (!doc) {
            return;
        }
        clearDocumentRanges(doc);

        const int lineCount = doc->lines();
        QVector<KTextEditor::MovingRange *> newRanges;
        newRanges.reserve(qMin(tokens.size(), kMaxTokensApplied));

        int applied = 0;
        for (const SemanticToken &tok : tokens) {
            if (applied >= kMaxTokensApplied) {
                break;
            }
            if (tok.line < 0 || tok.line >= lineCount || tok.column < 0 || tok.length <= 0) {
                continue;
            }
            const int lineLen = doc->lineLength(tok.line);
            if (tok.column >= lineLen) {
                continue;
            }
            const int endCol = qMin(lineLen, tok.column + tok.length);
            if (endCol <= tok.column) {
                continue;
            }

            KTextEditor::Attribute::Ptr attr = m_palette.attributeFor(tok.type, tok.modifiers);
            if (!attr) {
                continue;
            }

            KTextEditor::MovingRange *mr = doc->newMovingRange(
                KTextEditor::Range(tok.line, tok.column, tok.line, endCol),
                KTextEditor::MovingRange::DoNotExpand);
            mr->setZDepth(kSemanticZDepth);
            mr->setAttribute(attr);
            newRanges.append(mr);
            ++applied;
        }

        if (!newRanges.isEmpty()) {
            m_docRanges.insert(doc, std::move(newRanges));
        }
    }

    void applyFallbackHighlighting(KTextEditor::View *view, KTextEditor::Document *doc)
    {
        if (!doc) {
            return;
        }
        const FallbackTokenizer::Language lang = FallbackTokenizer::detectLanguage(
            doc->highlightingMode(), doc->documentName());
        if (lang == FallbackTokenizer::Language::None) {
            clearDocumentRanges(doc);
            return;
        }

        const int lineCount = doc->lines();
        int startLine = 0;
        int endLine = lineCount - 1;
        if (lineCount > kMaxFullFallbackLines && view) {
            const int firstVis = view->firstDisplayedLine();
            const int lastVis = view->lastDisplayedLine();
            startLine = qMax(0, firstVis - kViewportPaddingLines);
            endLine = qMin(lineCount - 1, lastVis + kViewportPaddingLines);
        }

        QStringList lines;
        lines.reserve(endLine + 1);
        for (int i = 0; i <= endLine; ++i) {
            lines.append(doc->line(i));
        }

        const QVector<SemanticToken> tokens = FallbackTokenizer::tokenize(lines, lang, startLine, endLine);
        applyTokens(doc, tokens);
    }

    void attachToView(KTextEditor::View *view)
    {
        if (!view || m_attachedViews.contains(view)) {
            return;
        }
        m_attachedViews.insert(view);

        connect(view, &QObject::destroyed, this, [this, view]() {
            m_attachedViews.remove(view);
        });

        // Live theme change reaction!
        connect(view, &KTextEditor::View::configChanged, this, [this](KTextEditor::View *v) {
            if (!m_enabled || !v || !m_mainWindow || v != m_mainWindow->activeView()) {
                return;
            }
            const QString newTheme = v->theme().name();
            if (newTheme != m_lastThemeName) {
                m_lastThemeName.clear();
                scheduleRefresh(30);
            }
        });

        connect(view, &KTextEditor::View::verticalScrollPositionChanged, this, [this](KTextEditor::View *v) {
            if (!m_enabled || !v || !v->document() || v->document()->lines() <= kMaxFullFallbackLines) {
                return;
            }
            if (m_mainWindow && v == m_mainWindow->activeView()) {
                scheduleRefresh(120);
            }
        });

        attachToDocument(view->document());
    }

    void attachToDocument(KTextEditor::Document *doc)
    {
        if (!doc || m_attachedDocs.contains(doc)) {
            return;
        }
        m_attachedDocs.insert(doc);

        connect(doc, &KTextEditor::Document::textChanged, this, [this](KTextEditor::Document *d) {
            if (m_mainWindow && m_mainWindow->activeView() && m_mainWindow->activeView()->document() == d) {
                scheduleRefresh(160);
            }
        });

        connect(doc, &KTextEditor::Document::highlightingModeChanged, this, [this](KTextEditor::Document *d) {
            if (m_mainWindow && m_mainWindow->activeView() && m_mainWindow->activeView()->document() == d) {
                scheduleRefresh(40);
            }
        });

        connect(doc, &KTextEditor::Document::documentSavedOrUploaded, this, [this](KTextEditor::Document *d, bool) {
            if (m_mainWindow && m_mainWindow->activeView() && m_mainWindow->activeView()->document() == d) {
                scheduleRefresh(40);
            }
        });

        connect(doc, &KTextEditor::Document::aboutToClose, this, [this](KTextEditor::Document *d) {
            clearDocumentRanges(d);
            m_attachedDocs.remove(d);
        });

        connect(doc, &QObject::destroyed, this, [this, doc]() {
            m_docRanges.remove(doc);
            m_attachedDocs.remove(doc);
        });
    }

    KTextEditor::MainWindow *m_mainWindow = nullptr;
    SemanticTokenClient *m_client = nullptr;
    QAction *m_toggleAct = nullptr;
    QTimer m_refreshTimer;
    ThemePalette m_palette;
    QString m_lastThemeName;
    bool m_enabled = true;

    int m_pendingReqId = -1;
    QPointer<KTextEditor::View> m_pendingView;
    QPointer<KTextEditor::Document> m_pendingDoc;

    QSet<KTextEditor::View *> m_attachedViews;
    QSet<KTextEditor::Document *> m_attachedDocs;
    QHash<KTextEditor::Document *, QVector<KTextEditor::MovingRange *>> m_docRanges;
};

class SemanticColorsPlugin : public KTextEditor::Plugin
{
    Q_OBJECT

public:
    explicit SemanticColorsPlugin(QObject *parent = nullptr, const QList<QVariant> & = {})
        : KTextEditor::Plugin(parent)
    {
    }

    QObject *createView(KTextEditor::MainWindow *mainWindow) override
    {
        return new SemanticColorsPluginView(this, mainWindow);
    }
};

K_PLUGIN_FACTORY_WITH_JSON(SemanticColorsPluginFactory,
                           "katesemanticcolorsplugin.json",
                           registerPlugin<SemanticColorsPlugin>();)

#include "plugin.moc"
