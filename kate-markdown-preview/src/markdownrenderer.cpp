/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "markdownrenderer.h"

#include <KSyntaxHighlighting/AbstractHighlighter>
#include <KSyntaxHighlighting/Definition>
#include <KSyntaxHighlighting/Format>
#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/State>

#include <QFontDatabase>
#include <QHash>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFrame>
#include <QTextTable>
#include <QTextTableCell>
#include <QTextTableCellFormat>
#include <QTextTableFormat>

namespace KateMarkdown
{

namespace
{

QColor blendColor(const QColor &a, const QColor &b, qreal bWeight)
{
    const qreal aWeight = 1.0 - bWeight;
    return QColor::fromRgbF(
        a.redF() * aWeight + b.redF() * bWeight,
        a.greenF() * aWeight + b.greenF() * bWeight,
        a.blueF() * aWeight + b.blueF() * bWeight,
        1.0);
}

QColor themeEditorColor(const KSyntaxHighlighting::Theme &theme,
                        KSyntaxHighlighting::Theme::EditorColorRole role,
                        const QColor &fallback)
{
    if (!theme.isValid()) {
        return fallback;
    }
    const QRgb rgba = theme.editorColor(role);
    const QColor c = QColor::fromRgba(rgba);
    return (rgba != 0 && c.isValid()) ? c : fallback;
}

QColor themeTextColor(const KSyntaxHighlighting::Theme &theme,
                      KSyntaxHighlighting::Theme::TextStyle style,
                      const QColor &fallback)
{
    if (!theme.isValid()) {
        return fallback;
    }
    const QRgb rgba = theme.textColor(style);
    const QColor c = QColor::fromRgba(rgba);
    return (rgba != 0 && c.isValid()) ? c : fallback;
}

KSyntaxHighlighting::Definition resolveDefinition(KSyntaxHighlighting::Repository &repo, const QString &rawLang)
{
    const QString lang = rawLang.trimmed().toLower();
    if (lang.isEmpty()) {
        return {};
    }

    if (auto def = repo.definitionForName(lang); def.isValid()) {
        return def;
    }

    static const QHash<QString, QString> aliases = {
        {QStringLiteral("rs"), QStringLiteral("Rust")},
        {QStringLiteral("py"), QStringLiteral("Python")},
        {QStringLiteral("js"), QStringLiteral("JavaScript")},
        {QStringLiteral("mjs"), QStringLiteral("JavaScript")},
        {QStringLiteral("cjs"), QStringLiteral("JavaScript")},
        {QStringLiteral("ts"), QStringLiteral("TypeScript")},
        {QStringLiteral("tsx"), QStringLiteral("TypeScript React (TSX)")},
        {QStringLiteral("jsx"), QStringLiteral("JavaScript React (JSX)")},
        {QStringLiteral("sh"), QStringLiteral("Bash")},
        {QStringLiteral("shell"), QStringLiteral("Bash")},
        {QStringLiteral("zsh"), QStringLiteral("Zsh")},
        {QStringLiteral("yml"), QStringLiteral("YAML")},
        {QStringLiteral("md"), QStringLiteral("Markdown")},
        {QStringLiteral("cs"), QStringLiteral("C#")},
        {QStringLiteral("csharp"), QStringLiteral("C#")},
        {QStringLiteral("cpp"), QStringLiteral("C++")},
        {QStringLiteral("cxx"), QStringLiteral("C++")},
        {QStringLiteral("hpp"), QStringLiteral("C++")},
        {QStringLiteral("rb"), QStringLiteral("Ruby")},
        {QStringLiteral("kt"), QStringLiteral("Kotlin")},
        {QStringLiteral("dockerfile"), QStringLiteral("Dockerfile")},
        {QStringLiteral("tex"), QStringLiteral("LaTeX")},
    };

    if (const auto it = aliases.constFind(lang); it != aliases.constEnd()) {
        if (auto def = repo.definitionForName(it.value()); def.isValid()) {
            return def;
        }
    }

    return repo.definitionForFileName(QStringLiteral("file.") + lang);
}

class CodeBlockHighlighter final : public KSyntaxHighlighting::AbstractHighlighter
{
public:
    CodeBlockHighlighter(QTextCursor &cursor, const QColor &defaultFg)
        : m_cursor(cursor)
        , m_defaultFg(defaultFg)
    {
    }

    KSyntaxHighlighting::State highlightSegment(int blockPosition,
                                                  int lineOffsetInBlock,
                                                  QStringView lineText,
                                                  const KSyntaxHighlighting::State &state)
    {
        m_segmentAbsPos = blockPosition + lineOffsetInBlock;
        return highlightLine(lineText, state);
    }

protected:
    void applyFormat(int offset, int length, const KSyntaxHighlighting::Format &format) override
    {
        if (length <= 0) {
            return;
        }
        const KSyntaxHighlighting::Theme activeTheme = theme();
        if (!format.isValid() || format.isDefaultTextStyle(activeTheme)) {
            return;
        }

        QTextCharFormat cf;
        bool hasChange = false;

        if (format.hasTextColor(activeTheme)) {
            cf.setForeground(format.textColor(activeTheme));
            hasChange = true;
        } else if (m_defaultFg.isValid()) {
            cf.setForeground(m_defaultFg);
            hasChange = true;
        }

        if (format.hasBackgroundColor(activeTheme)) {
            cf.setBackground(format.backgroundColor(activeTheme));
            hasChange = true;
        }
        if (format.isBold(activeTheme)) {
            cf.setFontWeight(QFont::Bold);
            hasChange = true;
        }
        if (format.isItalic(activeTheme)) {
            cf.setFontItalic(true);
            hasChange = true;
        }
        if (format.isUnderline(activeTheme)) {
            cf.setFontUnderline(true);
            hasChange = true;
        }
        if (format.isStrikeThrough(activeTheme)) {
            cf.setFontStrikeOut(true);
            hasChange = true;
        }

        if (!hasChange) {
            return;
        }

        m_cursor.setPosition(m_segmentAbsPos + offset);
        m_cursor.setPosition(m_segmentAbsPos + offset + length, QTextCursor::KeepAnchor);
        m_cursor.mergeCharFormat(cf);
    }

private:
    QTextCursor &m_cursor;
    QColor m_defaultFg;
    int m_segmentAbsPos = 0;
};

bool isCodeBlock(const QTextBlock &block)
{
    const QTextBlockFormat bf = block.blockFormat();
    return bf.hasProperty(QTextFormat::BlockCodeFence)
        || bf.hasProperty(QTextFormat::BlockCodeLanguage)
        || bf.nonBreakableLines();
}

void styleTableRecursive(QTextFrame *frame, const RenderPalette &pal)
{
    if (!frame) {
        return;
    }
    const auto children = frame->childFrames();
    for (QTextFrame *child : children) {
        if (auto *table = qobject_cast<QTextTable *>(child)) {
            QTextTableFormat tf = table->format();
            tf.setBorder(0.0);
            tf.setBorderStyle(QTextFrameFormat::BorderStyle_None);
            tf.setBorderCollapse(true);
            tf.setCellPadding(0.0);
            tf.setCellSpacing(0.0);
            tf.setTopMargin(10.0);
            tf.setBottomMargin(10.0);
            if (table->rows() > 0) {
                tf.setHeaderRowCount(1);
            }
            table->setFormat(tf);

            const QColor headerBg = pal.isDark ? pal.background.darker(135) : pal.tableHeaderBackground;
            const QColor altRowBg = pal.isDark ? pal.background.lighter(118) : pal.tableAltRowBackground;
            QColor subtleBorder = pal.borderColor;
            subtleBorder.setAlpha(70);

            for (int r = 0; r < table->rows(); ++r) {
                for (int c = 0; c < table->columns(); ++c) {
                    QTextTableCell cell = table->cellAt(r, c);
                    QTextTableCellFormat cellFmt = cell.format().toTableCellFormat();
                    cellFmt.setTopPadding(r == 0 ? 12.0 : 16.0);
                    cellFmt.setBottomPadding(r == 0 ? 12.0 : 16.0);
                    cellFmt.setLeftPadding(16.0);
                    cellFmt.setRightPadding(16.0);
                    cellFmt.setVerticalAlignment(QTextCharFormat::AlignMiddle);
                    cellFmt.setTopBorder(0.0);
                    cellFmt.setTopBorderStyle(QTextFrameFormat::BorderStyle_None);
                    cellFmt.setLeftBorder(0.0);
                    cellFmt.setLeftBorderStyle(QTextFrameFormat::BorderStyle_None);
                    cellFmt.setRightBorder(0.0);
                    cellFmt.setRightBorderStyle(QTextFrameFormat::BorderStyle_None);
                    cellFmt.setBottomBorder(r == 0 ? 1.5 : 0.7);
                    cellFmt.setBottomBorderBrush(r == 0 ? pal.borderColor : subtleBorder);
                    cellFmt.setBottomBorderStyle(QTextFrameFormat::BorderStyle_Solid);
                    if (r == 0) {
                        cellFmt.setBackground(headerBg);
                        cellFmt.setFontWeight(QFont::Bold);
                    } else if (r % 2 == 1) {
                        cellFmt.setBackground(altRowBg);
                    } else {
                        cellFmt.setBackground(pal.background);
                    }
                    cell.setFormat(cellFmt);
                }
            }
        }
        styleTableRecursive(child, pal);
    }
}

} // namespace

MarkdownRenderer::MarkdownRenderer(KSyntaxHighlighting::Repository &repository)
    : m_repository(repository)
{
}

RenderPalette MarkdownRenderer::buildPalette(const KSyntaxHighlighting::Theme &theme, const QPalette &fallback)
{
    RenderPalette pal;
    pal.background = themeEditorColor(theme, KSyntaxHighlighting::Theme::BackgroundColor, fallback.color(QPalette::Base));
    pal.foreground = themeTextColor(theme, KSyntaxHighlighting::Theme::Normal, fallback.color(QPalette::Text));
    pal.isDark = pal.background.lightnessF() < 0.5;

    const QColor rawKeyword = themeTextColor(theme, KSyntaxHighlighting::Theme::Keyword, pal.foreground);
    const QColor rawFunc = themeTextColor(theme, KSyntaxHighlighting::Theme::Function, fallback.color(QPalette::Link));
    const QColor rawComment = themeTextColor(theme, KSyntaxHighlighting::Theme::Comment, pal.foreground);

    pal.headingAccent = theme.isValid() ? blendColor(pal.foreground, rawFunc, 0.55) : pal.foreground;
    pal.linkColor = theme.isValid() ? rawFunc : fallback.color(QPalette::Link);
    pal.quoteText = blendColor(pal.foreground, rawComment, 0.45);
    pal.codeBackground = pal.isDark ? pal.background.lighter(126) : pal.background.darker(106);
    pal.inlineCodeBackground = pal.isDark ? pal.background.lighter(134) : pal.background.darker(108);
    pal.quoteBackground = pal.isDark ? pal.background.lighter(114) : pal.background.darker(103);
    pal.tableHeaderBackground = pal.isDark ? pal.background.lighter(136) : pal.background.darker(109);
    pal.tableAltRowBackground = pal.isDark ? pal.background.lighter(111) : pal.background.darker(102);
    pal.borderColor = pal.isDark ? pal.background.lighter(175) : pal.background.darker(126);
    Q_UNUSED(rawKeyword);
    return pal;
}

void MarkdownRenderer::renderInto(QTextDocument *document, const QString &markdown, const RenderOptions &options) const
{
    if (!document) {
        return;
    }

    const bool oldSignalsBlocked = document->signalsBlocked();
    document->blockSignals(true);

    const RenderPalette pal = buildPalette(options.theme, options.fallbackPalette);

    QFont uiFont = options.uiFont;
    if (uiFont.family().isEmpty()) {
        uiFont = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
    }
    if (uiFont.pointSizeF() > 0) {
        uiFont.setPointSizeF(qMax(7.0, uiFont.pointSizeF() + options.zoomOffset));
    }

    QFont monoFont = options.monoFont;
    if (monoFont.family().isEmpty()) {
        monoFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    }
    if (monoFont.pointSizeF() > 0) {
        monoFont.setPointSizeF(qMax(7.0, monoFont.pointSizeF() + options.zoomOffset));
    }
    monoFont.setFixedPitch(true);

    if (options.baseUrl.isValid()) {
        document->setBaseUrl(options.baseUrl);
    } else {
        document->setBaseUrl(QUrl());
    }
    document->setDefaultFont(uiFont);
    document->setDocumentMargin(18.0);
    document->setDefaultStyleSheet(
        QStringLiteral("a { color: %1; text-decoration: underline; }")
            .arg(pal.linkColor.name(QColor::HexRgb)));

    document->setMarkdown(markdown, QTextDocument::MarkdownDialectGitHub);

    QTextCursor cursor(document);
    cursor.beginEditBlock();

    CodeBlockHighlighter highlighter(cursor, pal.foreground);
    if (options.theme.isValid()) {
        highlighter.setTheme(options.theme);
    } else {
        highlighter.setTheme(pal.isDark
                                 ? m_repository.defaultTheme(KSyntaxHighlighting::Repository::DarkTheme)
                                 : m_repository.defaultTheme(KSyntaxHighlighting::Repository::LightTheme));
    }

    bool inCodeSequence = false;
    QString activeCodeLang;
    KSyntaxHighlighting::State hlState;
    KSyntaxHighlighting::Definition activeDef;

    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        const QTextBlockFormat bf = block.blockFormat();

        if (isCodeBlock(block)) {
            const QString blockLang = bf.stringProperty(QTextFormat::BlockCodeLanguage);
            if (!inCodeSequence || blockLang != activeCodeLang) {
                inCodeSequence = true;
                activeCodeLang = blockLang;
                activeDef = resolveDefinition(m_repository, activeCodeLang);
                highlighter.setDefinition(activeDef);
                hlState = KSyntaxHighlighting::State();
            }

            QTextBlockFormat codeBlockFmt = bf;
            codeBlockFmt.setBackground(pal.codeBackground);
            codeBlockFmt.setLeftMargin(12.0);
            codeBlockFmt.setRightMargin(12.0);
            if (!block.previous().isValid() || !isCodeBlock(block.previous())) {
                codeBlockFmt.setTopMargin(8.0);
            } else {
                codeBlockFmt.setTopMargin(0.0);
            }
            if (!block.next().isValid() || !isCodeBlock(block.next())) {
                codeBlockFmt.setBottomMargin(10.0);
            } else {
                codeBlockFmt.setBottomMargin(0.0);
            }

            cursor.setPosition(block.position());
            cursor.setBlockFormat(codeBlockFmt);

            QTextCharFormat baseCodeCharFmt;
            baseCodeCharFmt.setFontFamilies({monoFont.family()});
            if (monoFont.pointSizeF() > 0) {
                baseCodeCharFmt.setFontPointSize(qMax(7.0, monoFont.pointSizeF() - 0.5));
            }
            baseCodeCharFmt.setForeground(pal.foreground);
            cursor.setPosition(block.position());
            cursor.setPosition(block.position() + block.length() - 1, QTextCursor::KeepAnchor);
            cursor.mergeCharFormat(baseCodeCharFmt);

            if (activeDef.isValid()) {
                const QString blockText = block.text();
                int lineStart = 0;
                while (lineStart <= blockText.size()) {
                    const int sep = blockText.indexOf(QChar::LineSeparator, lineStart);
                    const int lineEnd = (sep < 0) ? blockText.size() : sep;
                    const int lineLen = lineEnd - lineStart;
                    hlState = highlighter.highlightSegment(
                        block.position(),
                        lineStart,
                        QStringView(blockText).sliced(lineStart, lineLen),
                        hlState);
                    if (sep < 0) {
                        break;
                    }
                    lineStart = sep + 1;
                }
            }
            continue;
        }

        inCodeSequence = false;
        activeCodeLang.clear();
        activeDef = KSyntaxHighlighting::Definition();
        hlState = KSyntaxHighlighting::State();

        const int headingLevel = bf.headingLevel();
        const int quoteLevel = bf.intProperty(QTextFormat::BlockQuoteLevel);

        if (headingLevel > 0) {
            QTextBlockFormat hf = bf;
            hf.setTopMargin(headingLevel == 1 ? 14.0 : (headingLevel == 2 ? 12.0 : 9.0));
            hf.setBottomMargin(headingLevel <= 2 ? 6.0 : 4.0);
            cursor.setPosition(block.position());
            cursor.setBlockFormat(hf);

            if (block.length() > 1) {
                QTextCharFormat hcf;
                hcf.setForeground(headingLevel <= 2 ? pal.headingAccent : pal.foreground);
                cursor.setPosition(block.position());
                cursor.setPosition(block.position() + block.length() - 1, QTextCursor::KeepAnchor);
                cursor.mergeCharFormat(hcf);
            }
        } else if (quoteLevel > 0) {
            QTextBlockFormat qf = bf;
            qf.setBackground(pal.quoteBackground);
            qf.setLeftMargin(16.0 * quoteLevel);
            qf.setRightMargin(8.0);
            qf.setTopMargin(4.0);
            qf.setBottomMargin(4.0);
            cursor.setPosition(block.position());
            cursor.setBlockFormat(qf);

            if (block.length() > 1) {
                QTextCharFormat qcf;
                qcf.setForeground(pal.quoteText);
                cursor.setPosition(block.position());
                cursor.setPosition(block.position() + block.length() - 1, QTextCursor::KeepAnchor);
                cursor.mergeCharFormat(qcf);
            }
        } else {
            QTextBlockFormat pf = bf;
            if (pf.topMargin() < 3.0) {
                pf.setTopMargin(3.0);
            }
            if (pf.bottomMargin() < 4.0) {
                pf.setBottomMargin(4.0);
            }
            cursor.setPosition(block.position());
            cursor.setBlockFormat(pf);
        }

        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment frag = it.fragment();
            if (!frag.isValid()) {
                continue;
            }
            const QTextCharFormat cf = frag.charFormat();
            if (cf.isAnchor() && !cf.anchorHref().isEmpty()) {
                QTextCharFormat linkFmt;
                linkFmt.setForeground(pal.linkColor);
                linkFmt.setFontUnderline(true);
                cursor.setPosition(frag.position());
                cursor.setPosition(frag.position() + frag.length(), QTextCursor::KeepAnchor);
                cursor.mergeCharFormat(linkFmt);
            } else if (cf.fontFixedPitch()) {
                QTextCharFormat inlineCodeFmt;
                inlineCodeFmt.setFontFamilies({monoFont.family()});
                inlineCodeFmt.setBackground(pal.inlineCodeBackground);
                if (headingLevel == 0 && quoteLevel == 0) {
                    inlineCodeFmt.setForeground(pal.foreground);
                }
                cursor.setPosition(frag.position());
                cursor.setPosition(frag.position() + frag.length(), QTextCursor::KeepAnchor);
                cursor.mergeCharFormat(inlineCodeFmt);
            } else if (headingLevel == 0 && quoteLevel == 0 && !cf.foreground().isOpaque()) {
                QTextCharFormat normalFmt;
                normalFmt.setForeground(pal.foreground);
                cursor.setPosition(frag.position());
                cursor.setPosition(frag.position() + frag.length(), QTextCursor::KeepAnchor);
                cursor.mergeCharFormat(normalFmt);
            }
        }
    }

    styleTableRecursive(document->rootFrame(), pal);

    cursor.endEditBlock();
    document->blockSignals(oldSignalsBlocked);
}

QString MarkdownRenderer::exportHtml(const QString &markdown, const RenderOptions &options) const
{
    QTextDocument doc;
    renderInto(&doc, markdown, options);
    return doc.toHtml();
}

} // namespace KateMarkdown
