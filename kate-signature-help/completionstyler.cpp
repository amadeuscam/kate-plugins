#include "completionstyler.h"

#include <KTextEditor/MainWindow>

#include <QApplication>
#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QHeaderView>
#include <QIcon>
#include <QPainter>
#include <QRegularExpression>
#include <QSet>
#include <QStackedWidget>
#include <QTextBrowser>
#include <QTimer>
#include <QTreeView>
#include <algorithm>

namespace {

QColor blendColors(const QColor &a, const QColor &b, qreal t)
{
    const qreal k = qBound<qreal>(0.0, t, 1.0);
    return QColor::fromRgbF(a.redF() * (1.0 - k) + b.redF() * k,
                            a.greenF() * (1.0 - k) + b.greenF() * k,
                            a.blueF() * (1.0 - k) + b.blueF() * k);
}

bool isCompletionWidget(const QObject *obj)
{
    if (!obj || !obj->isWidgetType()) {
        return false;
    }
    const char *cls = obj->metaObject()->className();
    return cls && (qstrcmp(cls, "KateCompletionWidget") == 0 || obj->inherits("KateCompletionWidget"));
}

bool isDocTipWidget(const QObject *obj)
{
    if (!obj || !obj->isWidgetType()) {
        return false;
    }
    const char *cls = obj->metaObject()->className();
    if (cls && (qstrcmp(cls, "DocTip") == 0 || obj->inherits("DocTip"))) {
        return true;
    }
    // In KF6 KTextEditor, DocTip inherits QFrame without Q_OBJECT, so its meta-class is "QFrame".
    // Identify it structurally: a QFrame child of KTextEditor::ViewPrivate holding a QStackedWidget + QTextBrowser.
    if (isCompletionWidget(obj)) {
        return false;
    }
    const auto *frame = qobject_cast<const QFrame *>(obj);
    if (!frame) {
        return false;
    }
    const QWidget *parent = frame->parentWidget();
    if (!parent || !parent->inherits("KTextEditor::View")) {
        return false;
    }
    return frame->findChild<QStackedWidget *>() != nullptr && frame->findChild<QTextBrowser *>() != nullptr;
}

bool isKnownKindTag(const QString &s)
{
    static const QSet<QString> kKinds = {
        QStringLiteral("module"),
        QStringLiteral("package"),
        QStringLiteral("class"),
        QStringLiteral("function"),
        QStringLiteral("method"),
        QStringLiteral("builtin"),
        QStringLiteral("property"),
        QStringLiteral("variable"),
        QStringLiteral("constant"),
        QStringLiteral("keyword"),
        QStringLiteral("snippet"),
        QStringLiteral("type"),
        QStringLiteral("struct"),
        QStringLiteral("enum"),
        QStringLiteral("interface"),
        QStringLiteral("trait"),
        QStringLiteral("field"),
        QStringLiteral("macro"),
        QStringLiteral("namespace"),
        QStringLiteral("file"),
        QStringLiteral("folder"),
    };
    return kKinds.contains(s.toLower());
}

} // namespace

// ── CompletionItemDelegate ───────────────────────────────────────────────────

CompletionItemDelegate::CompletionItemDelegate(QObject *parent)
    : QStyledItemDelegate(parent)
{
}

void CompletionItemDelegate::setPaletteColors(const QColor &fg,
                                              const QColor &panelBg,
                                              const QColor &border,
                                              const QColor &accent,
                                              bool isDark)
{
    m_fg = fg;
    m_panelBg = panelBg;
    m_border = border;
    m_accent = accent;
    m_isDark = isDark;
}

CompletionItemDelegate::ParsedEntry CompletionItemDelegate::parseDisplayText(const QString &rawText)
{
    ParsedEntry out;
    const QString trimmed = rawText.trimmed();
    if (trimmed.isEmpty()) {
        return out;
    }

    QString head = trimmed;
    QString bracketed;

    // KateCompletionModel merges CodeCompletionModel::Arguments into Column 1, so LSP details
    // like "langchain [<module 'langchain'>]" or "fn(x) [(x: int) -> list[str]]" arrive in Column 1.
    // Extract a balanced trailing "[...]" separated by whitespace.
    if (trimmed.endsWith(QLatin1Char(']'))) {
        int depth = 0;
        int openIdx = -1;
        for (int i = trimmed.size() - 1; i >= 0; --i) {
            const QChar ch = trimmed.at(i);
            if (ch == QLatin1Char(']')) {
                ++depth;
            } else if (ch == QLatin1Char('[')) {
                --depth;
                if (depth == 0) {
                    openIdx = i;
                    break;
                }
            }
        }
        if (openIdx > 0 && trimmed.at(openIdx - 1).isSpace()) {
            head = trimmed.left(openIdx).trimmed();
            bracketed = trimmed.mid(openIdx);
        }
    }

    // Separate optional "(args)" suffix from symbol name
    const int parenIdx = head.indexOf(QLatin1Char('('));
    if (parenIdx > 0 && head.endsWith(QLatin1Char(')'))) {
        out.symbol = head.left(parenIdx).trimmed();
        out.args = head.mid(parenIdx).trimmed();
    } else {
        out.symbol = head;
    }

    if (!bracketed.isEmpty()) {
        out.detail = cleanDetail(out.symbol, bracketed, &out.isKindPill);
    }
    return out;
}

QString CompletionItemDelegate::cleanDetail(const QString &symbolName, const QString &rawDetail, bool *isKindPillOut)
{
    if (isKindPillOut) {
        *isKindPillOut = false;
    }
    QString s = rawDetail.trimmed();
    if (s.isEmpty()) {
        return {};
    }

    // Strip Kate LSPClient's outer "[...]" wrapper
    if (s.size() >= 2 && s.startsWith(QLatin1Char('[')) && s.endsWith(QLatin1Char(']'))) {
        s = s.mid(1, s.size() - 2).trimmed();
    }
    if (s.isEmpty()) {
        return {};
    }

    const QString sym = symbolName.trimmed();

    // Python / ty verbose representations: "<module 'langchain_community'>"
    static const QRegularExpression modRx(QStringLiteral("^<module\\s+['\"]([^'\"]+)['\"]>$"));
    if (const QRegularExpressionMatch m = modRx.match(s); m.hasMatch()) {
        const QString modPath = m.captured(1).trimmed();
        if (modPath == sym || modPath.endsWith(QLatin1Char('.') + sym)) {
            if (isKindPillOut) {
                *isKindPillOut = true;
            }
            return QStringLiteral("module");
        }
        return QStringLiteral("module · %1").arg(modPath);
    }

    // "<class 'Foo'>" or "class Foo"
    static const QRegularExpression clsRx(QStringLiteral("^(?:<class\\s+['\"]([^'\"]+)['\"]>|class\\s+([A-Za-z0-9_\\.]+))$"));
    if (const QRegularExpressionMatch m = clsRx.match(s); m.hasMatch()) {
        const QString clsName = m.captured(1).isEmpty() ? m.captured(2) : m.captured(1);
        if (clsName == sym || clsName.endsWith(QLatin1Char('.') + sym)) {
            if (isKindPillOut) {
                *isKindPillOut = true;
            }
            return QStringLiteral("class");
        }
        return QStringLiteral("class · %1").arg(clsName);
    }

    // "<built-in function ...>" / "<builtin_function_or_method ...>" / "<function ...>" / "<method ...>"
    if ((s.startsWith(QStringLiteral("<built-in function "), Qt::CaseInsensitive)
         || s.startsWith(QStringLiteral("<builtin_function_or_method "), Qt::CaseInsensitive))
        && s.endsWith(QLatin1Char('>'))) {
        if (isKindPillOut) {
            *isKindPillOut = true;
        }
        return QStringLiteral("builtin");
    }
    if (s.startsWith(QStringLiteral("<function "), Qt::CaseInsensitive) && s.endsWith(QLatin1Char('>'))) {
        if (isKindPillOut) {
            *isKindPillOut = true;
        }
        return QStringLiteral("function");
    }
    if (s.startsWith(QStringLiteral("<method "), Qt::CaseInsensitive) && s.endsWith(QLatin1Char('>'))) {
        if (isKindPillOut) {
            *isKindPillOut = true;
        }
        return QStringLiteral("method");
    }

    if (isKnownKindTag(s)) {
        if (isKindPillOut) {
            *isKindPillOut = true;
        }
        return s.toLower();
    }

    return s;
}

QColor CompletionItemDelegate::kindPillColor(const QString &kindTag)
{
    const QString k = kindTag.toLower();
    if (k == QLatin1String("module") || k == QLatin1String("package") || k == QLatin1String("namespace")) {
        return QColor(QStringLiteral("#38bdf8"));
    }
    if (k == QLatin1String("class") || k == QLatin1String("struct") || k == QLatin1String("type")) {
        return QColor(QStringLiteral("#f59e0b"));
    }
    if (k == QLatin1String("function") || k == QLatin1String("method") || k == QLatin1String("builtin")) {
        return QColor(QStringLiteral("#a78bfa"));
    }
    if (k == QLatin1String("keyword") || k == QLatin1String("macro")) {
        return QColor(QStringLiteral("#f472b6"));
    }
    if (k == QLatin1String("variable") || k == QLatin1String("property") || k == QLatin1String("field") || k == QLatin1String("constant")) {
        return QColor(QStringLiteral("#34d399"));
    }
    return QColor(QStringLiteral("#94a3b8"));
}

int CompletionItemDelegate::paintDetailBadge(QPainter *painter,
                                             const QRect &rowRect,
                                             const QFont &baseFont,
                                             const QString &detail,
                                             bool isPill,
                                             bool selected,
                                             int maxWidth) const
{
    if (detail.isEmpty() || maxWidth < 18) {
        return 0;
    }

    QFont f = baseFont;
    f.setBold(false);
    if (f.pointSizeF() > 2.0) {
        f.setPointSizeF(std::max(7.8, f.pointSizeF() * (isPill ? 0.80 : 0.86)));
    }
    const QFontMetrics fm(f);

    if (isPill) {
        const QColor base = kindPillColor(detail);
        const int pw = std::min(maxWidth, fm.horizontalAdvance(detail) + 14);
        const int ph = std::min(rowRect.height() - 6, fm.height() + 4);
        if (pw < 16 || ph < 12) {
            return 0;
        }
        const QRectF pr(rowRect.right() - pw - 8, rowRect.top() + (rowRect.height() - ph) * 0.5, pw, ph);
        QColor pillBg = base;
        pillBg.setAlpha(m_isDark ? (selected ? 54 : 32) : (selected ? 40 : 24));
        QColor pillBorder = base;
        pillBorder.setAlpha(m_isDark ? 105 : 85);
        painter->setBrush(pillBg);
        painter->setPen(QPen(pillBorder, 1.0));
        painter->drawRoundedRect(pr, 4.0, 4.0);

        painter->setFont(f);
        painter->setPen(m_isDark ? base.lighter(138) : base.darker(145));
        painter->drawText(pr, Qt::AlignCenter, fm.elidedText(detail, Qt::ElideRight, static_cast<int>(pr.width()) - 6));
        return pw + 14;
    }

    const int dw = std::min(maxWidth, fm.horizontalAdvance(detail) + 4);
    const QRect tr(rowRect.right() - dw - 8, rowRect.top(), dw, rowRect.height());
    painter->setFont(f);
    QColor detailFg = m_fg;
    detailFg.setAlpha(selected ? 205 : 145);
    painter->setPen(detailFg);
    painter->drawText(tr, Qt::AlignRight | Qt::AlignVCenter, fm.elidedText(detail, Qt::ElideRight, tr.width()));
    return dw + 14;
}

QSize CompletionItemDelegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    const QFontMetrics fm(option.font);
    const int rowH = std::max(fm.height() + 7, 25);

    if (index.column() == 1) {
        const ParsedEntry parsed = parseDisplayText(index.data(Qt::DisplayRole).toString());
        int w = 6 + 16 + 7 + fm.horizontalAdvance(parsed.symbol) + 12;
        if (!parsed.args.isEmpty()) {
            w += std::min(160, fm.horizontalAdvance(parsed.args) + 4);
        }
        if (!parsed.detail.isEmpty()) {
            QFont df = option.font;
            if (df.pointSizeF() > 2.0) {
                df.setPointSizeF(std::max(7.8, df.pointSizeF() * (parsed.isKindPill ? 0.80 : 0.86)));
            }
            const QFontMetrics dfm(df);
            w += 18 + std::min(220, dfm.horizontalAdvance(parsed.detail) + (parsed.isKindPill ? 24 : 14));
        }
        return QSize(std::min(460, w), rowH);
    }

    if (index.column() == 2) {
        const ParsedEntry col1 = parseDisplayText(index.siblingAtColumn(1).data(Qt::DisplayRole).toString());
        const QString raw = index.data(Qt::DisplayRole).toString();
        bool isPill = false;
        const QString cleaned = cleanDetail(col1.symbol, raw, &isPill);
        if (cleaned.isEmpty()) {
            return QSize(4, rowH);
        }
        QFont detailFont = option.font;
        detailFont.setBold(false);
        if (detailFont.pointSizeF() > 2.0) {
            detailFont.setPointSizeF(std::max(8.0, detailFont.pointSizeF() * 0.86));
        }
        const QFontMetrics dfm(detailFont);
        const int w = std::min(260, dfm.horizontalAdvance(cleaned) + (isPill ? 28 : 22));
        return QSize(w, rowH);
    }

    QSize base = QStyledItemDelegate::sizeHint(option, index);
    return QSize(base.width() + 4, rowH);
}

void CompletionItemDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    if (!painter) {
        return;
    }

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);

    const QRect r = option.rect;
    const bool selected = option.state.testFlag(QStyle::State_Selected);
    const bool hovered = option.state.testFlag(QStyle::State_MouseOver);

    // 1. Clean uniform background + sleek selection / hover highlight
    painter->fillRect(r, m_panelBg);
    if (selected) {
        QColor sel = m_accent;
        sel.setAlpha(m_isDark ? 56 : 42);
        painter->fillRect(r, sel);
        if (r.left() <= 2 && r.width() >= 2) {
            painter->fillRect(QRect(r.left(), r.top() + 2, 2, r.height() - 4), m_accent);
        }
    } else if (hovered) {
        QColor hov = m_fg;
        hov.setAlpha(m_isDark ? 18 : 14);
        painter->fillRect(r, hov);
    }

    const int col = index.column();

    // 2. Column 0 (Prefix — e.g. C++ return type, usually empty in Python)
    if (col == 0) {
        const QString prefix = index.data(Qt::DisplayRole).toString().trimmed();
        if (!prefix.isEmpty()) {
            QFont f = option.font;
            f.setBold(false);
            if (f.pointSizeF() > 2.0) {
                f.setPointSizeF(std::max(8.0, f.pointSizeF() * 0.88));
            }
            painter->setFont(f);
            QColor colFg = m_fg;
            colFg.setAlpha(selected ? 215 : 145);
            painter->setPen(colFg);
            const QFontMetrics fm(f);
            const QRect textRect = r.adjusted(6, 0, -4, 0);
            painter->drawText(textRect, Qt::AlignRight | Qt::AlignVCenter, fm.elidedText(prefix, Qt::ElideRight, textRect.width()));
        }
        painter->restore();
        return;
    }

    // 3. Column 1 (Icon + Symbol Name + optional muted Args + right-aligned Cleaned Detail / Kind Pill)
    if (col == 1) {
        int x = r.left() + 8;
        const QVariant dec = index.data(Qt::DecorationRole);
        if (dec.canConvert<QIcon>()) {
            const QIcon ic = dec.value<QIcon>();
            if (!ic.isNull()) {
                constexpr int icSz = 16;
                const int iy = r.top() + (r.height() - icSz) / 2;
                ic.paint(painter, QRect(x, iy, icSz, icSz), Qt::AlignCenter, selected ? QIcon::Selected : QIcon::Normal);
                x += icSz + 7;
            }
        }

        const ParsedEntry parsed = parseDisplayText(index.data(Qt::DisplayRole).toString());

        int reservedRight = 8;
        if (!parsed.detail.isEmpty()) {
            const int maxBadgeW = std::max(0, std::min(220, (r.right() - x) / 2));
            reservedRight = std::max(reservedRight, paintDetailBadge(painter, r, option.font, parsed.detail, parsed.isKindPill, selected, maxBadgeW));
        }

        QFont f = option.font;
        f.setBold(selected);
        painter->setFont(f);
        painter->setPen(selected ? (m_isDark ? QColor(Qt::white) : m_fg) : m_fg);

        const QFontMetrics fm(f);
        const int avail = std::max(10, r.right() - x - reservedRight);
        const QString shownSym = fm.elidedText(parsed.symbol, Qt::ElideRight, avail);
        painter->drawText(QRect(x, r.top(), avail, r.height()), Qt::AlignLeft | Qt::AlignVCenter, shownSym);

        if (!parsed.args.isEmpty()) {
            const int symW = fm.horizontalAdvance(shownSym);
            const int argsLeft = x + symW + 2;
            const int argsAvail = r.right() - argsLeft - reservedRight;
            if (argsAvail > 18) {
                QFont af = option.font;
                af.setBold(false);
                painter->setFont(af);
                QColor argsCol = m_fg;
                argsCol.setAlpha(selected ? 185 : 130);
                painter->setPen(argsCol);
                const QFontMetrics afm(af);
                painter->drawText(QRect(argsLeft, r.top(), argsAvail, r.height()),
                                  Qt::AlignLeft | Qt::AlignVCenter,
                                  afm.elidedText(parsed.args, Qt::ElideRight, argsAvail));
            }
        }

        painter->restore();
        return;
    }

    // 4. Column 2 (Optional Postfix — cleaned right-aligned Detail / Kind Pill)
    if (col == 2) {
        const ParsedEntry col1 = parseDisplayText(index.siblingAtColumn(1).data(Qt::DisplayRole).toString());
        const QString rawDetail = index.data(Qt::DisplayRole).toString();
        bool isPill = false;
        const QString detail = cleanDetail(col1.symbol, rawDetail, &isPill);
        if (!detail.isEmpty()) {
            paintDetailBadge(painter, r, option.font, detail, isPill, selected, std::max(0, r.width() - 12));
        }
        painter->restore();
        return;
    }

    painter->restore();
    QStyledItemDelegate::paint(painter, option, index);
}

// ── CompletionStyler ─────────────────────────────────────────────────────────

CompletionStyler::CompletionStyler(KTextEditor::MainWindow *mainWindow, QObject *parent)
    : QObject(parent)
    , m_mainWindow(mainWindow)
    , m_hostWindow(mainWindow ? mainWindow->window() : nullptr)
{
    refreshPalette();
    if (qApp) {
        qApp->installEventFilter(this);
    }
    QTimer::singleShot(100, this, &CompletionStyler::scanExistingWidgets);
}

CompletionStyler::~CompletionStyler()
{
    if (qApp) {
        qApp->removeEventFilter(this);
    }
    restoreAll();
}

void CompletionStyler::setEnabled(bool enabled)
{
    if (m_enabled == enabled) {
        return;
    }
    m_enabled = enabled;
    if (m_enabled) {
        refreshPalette();
        scanExistingWidgets();
    } else {
        restoreAll();
    }
}

void CompletionStyler::refreshPalette()
{
    const QPalette pal = QApplication::palette();
    const QColor winBg = pal.color(QPalette::Window);
    const QColor baseBg = pal.color(QPalette::Base);
    const QColor midCol = pal.color(QPalette::Mid);
    const QColor txtCol = pal.color(QPalette::WindowText);
    const QColor hiCol = pal.color(QPalette::Highlight);

    m_isDark = winBg.lightness() < 128;
    m_panelCol = winBg.isValid() ? winBg : m_panelCol;
    m_bgCol = baseBg.isValid() ? baseBg : m_bgCol;
    m_fgCol = txtCol.isValid() ? txtCol : m_fgCol;
    m_borderCol = midCol.isValid() ? blendColors(m_panelCol, midCol, 0.78) : blendColors(m_panelCol, m_fgCol, 0.22);
    m_accentCol = hiCol.isValid() ? hiCol : m_accentCol;

    for (auto it = m_styledWidgets.begin(); it != m_styledWidgets.end(); ++it) {
        if (it.value().customDelegate) {
            it.value().customDelegate->setPaletteColors(m_fgCol, m_panelCol, m_borderCol, m_accentCol, m_isDark);
        }
        if (it.key()) {
            styleCompletionWidget(it.key());
        }
    }
    for (const QPointer<QWidget> &tip : std::as_const(m_styledDocTips)) {
        if (tip) {
            styleDocTip(tip);
        }
    }
}

void CompletionStyler::scanExistingWidgets()
{
    if (!m_enabled) {
        return;
    }
    const auto widgets = QApplication::allWidgets();
    for (QWidget *w : widgets) {
        if (!w) {
            continue;
        }
        if (isCompletionWidget(w)) {
            styleCompletionWidget(w);
        } else if (isDocTipWidget(w)) {
            styleDocTip(w);
        }
    }
}

bool CompletionStyler::eventFilter(QObject *watched, QEvent *event)
{
    if (!event) {
        return false;
    }

    if (event->type() == QEvent::ApplicationPaletteChange) {
        QTimer::singleShot(0, this, &CompletionStyler::refreshPalette);
        return false;
    }

    if (!m_enabled) {
        return false;
    }

    if (event->type() == QEvent::Show || event->type() == QEvent::Polish) {
        if (isCompletionWidget(watched)) {
            auto *w = static_cast<QWidget *>(watched);
            styleCompletionWidget(w);
        } else if (isDocTipWidget(watched)) {
            auto *w = static_cast<QWidget *>(watched);
            styleDocTip(w);
        }
    }

    return false;
}

void CompletionStyler::styleCompletionWidget(QWidget *cw)
{
    if (!cw || !m_enabled) {
        return;
    }

    const QString scrollThumb = m_isDark ? QStringLiteral("rgba(239,240,241,0.24)") : QStringLiteral("rgba(35,38,41,0.24)");
    const QString scrollHover = m_isDark ? QStringLiteral("rgba(239,240,241,0.42)") : QStringLiteral("rgba(35,38,41,0.42)");

    cw->setStyleSheet(QStringLiteral(
                          "QFrame, KateCompletionWidget { background-color: %1; border: 1px solid %2; border-radius: 6px; }"
                          "QTreeView { background-color: %1; color: %3; border: 0; outline: 0; padding: 3px 0px; }"
                          "QTreeView::item { border: 0; }"
                          "QScrollBar:vertical { background: transparent; width: 6px; margin: 3px 2px; }"
                          "QScrollBar::handle:vertical { background: %4; border-radius: 3px; min-height: 24px; }"
                          "QScrollBar::handle:vertical:hover { background: %5; }"
                          "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }"
                          "QScrollBar:horizontal { background: transparent; height: 6px; margin: 2px 3px; }"
                          "QScrollBar::handle:horizontal { background: %4; border-radius: 3px; min-width: 24px; }"
                          "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0px; }")
                          .arg(m_panelCol.name(), m_borderCol.name(), m_fgCol.name(), scrollThumb, scrollHover));

    if (m_styledWidgets.contains(cw)) {
        auto &entry = m_styledWidgets[cw];
        if (entry.tree) {
            entry.tree->setAlternatingRowColors(false);
            if (entry.customDelegate && entry.tree->itemDelegate() != entry.customDelegate) {
                entry.tree->setItemDelegate(entry.customDelegate);
            }
            entry.tree->viewport()->update();
        }
        if (QWidget *parentView = cw->parentWidget()) {
            const auto frames = parentView->findChildren<QFrame *>(QString(), Qt::FindDirectChildrenOnly);
            for (QFrame *f : frames) {
                if (isDocTipWidget(f)) {
                    styleDocTip(f);
                }
            }
        }
        return;
    }

    QTreeView *tv = cw->findChild<QTreeView *>();
    if (!tv) {
        return;
    }

    StyledTree st;
    st.tree = tv;
    st.originalDelegate = tv->itemDelegate();
    st.originalAltRows = tv->alternatingRowColors();

    auto *del = new CompletionItemDelegate(tv);
    del->setPaletteColors(m_fgCol, m_panelCol, m_borderCol, m_accentCol, m_isDark);
    st.customDelegate = del;

    tv->setAlternatingRowColors(false);
    tv->setFrameShape(QFrame::NoFrame);
    tv->setMouseTracking(true);
    tv->setItemDelegate(del);
    m_styledWidgets.insert(cw, st);

    if (QWidget *parentView = cw->parentWidget()) {
        const auto frames = parentView->findChildren<QFrame *>(QString(), Qt::FindDirectChildrenOnly);
        for (QFrame *f : frames) {
            if (isDocTipWidget(f)) {
                styleDocTip(f);
            }
        }
    }

    connect(cw, &QObject::destroyed, this, [this, cw]() {
        m_styledWidgets.remove(cw);
    });
}

void CompletionStyler::styleDocTip(QWidget *tip)
{
    if (!tip || !m_enabled) {
        return;
    }

    const QString scrollThumb = m_isDark ? QStringLiteral("rgba(239,240,241,0.24)") : QStringLiteral("rgba(35,38,41,0.24)");
    tip->setStyleSheet(QStringLiteral(
                           "DocTip, QFrame { background-color: %1; color: %2; border: 1px solid %3; border-radius: 6px; }"
                           "QLabel, QTextBrowser, QPlainTextEdit { background: transparent; color: %2; border: 0; padding: 8px 11px; }"
                           "QScrollBar:vertical { background: transparent; width: 6px; margin: 3px 2px; }"
                           "QScrollBar::handle:vertical { background: %4; border-radius: 3px; min-height: 20px; }"
                           "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }")
                           .arg(m_panelCol.name(), m_fgCol.name(), m_borderCol.name(), scrollThumb));

    if (!m_styledDocTips.contains(tip)) {
        m_styledDocTips.append(tip);
        connect(tip, &QObject::destroyed, this, [this, tip]() {
            m_styledDocTips.removeAll(tip);
        });
    }
}

void CompletionStyler::restoreAll()
{
    for (auto it = m_styledWidgets.begin(); it != m_styledWidgets.end(); ++it) {
        if (QWidget *cw = it.key()) {
            cw->setStyleSheet(QString());
        }
        const StyledTree &st = it.value();
        if (st.tree) {
            st.tree->setAlternatingRowColors(st.originalAltRows);
            if (st.originalDelegate) {
                st.tree->setItemDelegate(st.originalDelegate);
            }
            if (st.customDelegate) {
                st.customDelegate->deleteLater();
            }
        }
    }
    m_styledWidgets.clear();

    for (const QPointer<QWidget> &tip : std::as_const(m_styledDocTips)) {
        if (tip) {
            tip->setStyleSheet(QString());
        }
    }
    m_styledDocTips.clear();
}
