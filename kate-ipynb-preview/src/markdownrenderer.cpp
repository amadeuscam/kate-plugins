/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "markdownrenderer.h"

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

namespace KateNotebook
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

bool isCodeBlock(const QTextBlock &block)
{
    const QTextBlockFormat bf = block.blockFormat();
    return bf.hasProperty(QTextFormat::BlockCodeFence)
        || bf.hasProperty(QTextFormat::BlockCodeLanguage)
        || bf.nonBreakableLines();
}

void styleTableFrameRecursive(QTextFrame *frame, const RenderPalette &pal)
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

            if (table->columns() >= 4) {
                QList<QTextLength> constraints;
                constraints.reserve(table->columns());
                for (int c = 0; c < table->columns(); ++c) {
                    int maxLen = 0;
                    for (int r = 1; r < table->rows(); ++r) {
                        const QTextTableCell cell = table->cellAt(r, c);
                        const QString cellText = cell.firstCursorPosition().block().text();
                        maxLen = qMax(maxLen, cellText.size());
                    }
                    if (maxLen > 28) {
                        constraints.append(QTextLength(QTextLength::FixedLength, 180.0));
                    } else {
                        constraints.append(QTextLength(QTextLength::VariableLength, 0));
                    }
                }
                tf.setColumnWidthConstraints(constraints);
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
        styleTableFrameRecursive(child, pal);
    }
}

} // namespace

CodeBlockHighlighter::CodeBlockHighlighter(QTextCursor &cursor, const QColor &defaultFg)
    : m_cursor(cursor)
    , m_defaultFg(defaultFg)
{
}

KSyntaxHighlighting::State CodeBlockHighlighter::highlightSegment(int blockPosition,
                                                                  int lineOffsetInBlock,
                                                                  QStringView lineText,
                                                                  const KSyntaxHighlighting::State &state)
{
    m_segmentAbsPos = blockPosition + lineOffsetInBlock;
    return highlightLine(lineText, state);
}

void CodeBlockHighlighter::applyFormat(int offset, int length, const KSyntaxHighlighting::Format &format)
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

MarkdownRenderer::MarkdownRenderer(KSyntaxHighlighting::Repository &repository)
    : m_repository(repository)
{
}

KSyntaxHighlighting::Definition MarkdownRenderer::resolveDefinition(KSyntaxHighlighting::Repository &repo, const QString &rawLang)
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
        {QStringLiteral("python3"), QStringLiteral("Python")},
        {QStringLiteral("ipython"), QStringLiteral("Python")},
        {QStringLiteral("js"), QStringLiteral("JavaScript")},
        {QStringLiteral("ts"), QStringLiteral("TypeScript")},
        {QStringLiteral("sh"), QStringLiteral("Bash")},
        {QStringLiteral("shell"), QStringLiteral("Bash")},
        {QStringLiteral("zsh"), QStringLiteral("Zsh")},
        {QStringLiteral("yml"), QStringLiteral("YAML")},
        {QStringLiteral("md"), QStringLiteral("Markdown")},
        {QStringLiteral("cpp"), QStringLiteral("C++")},
        {QStringLiteral("rb"), QStringLiteral("Ruby")},
        {QStringLiteral("jl"), QStringLiteral("Julia")},
        {QStringLiteral("r"), QStringLiteral("R Script")},
    };

    if (const auto it = aliases.constFind(lang); it != aliases.constEnd()) {
        if (auto def = repo.definitionForName(it.value()); def.isValid()) {
            return def;
        }
    }

    return repo.definitionForFileName(QStringLiteral("file.") + lang);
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
    const QColor rawError = themeTextColor(theme, KSyntaxHighlighting::Theme::Error, QColor(pal.isDark ? QStringLiteral("#F44542") : QStringLiteral("#C92A2A")));
    const QColor rawWarning = themeTextColor(theme, KSyntaxHighlighting::Theme::Warning, QColor(pal.isDark ? QStringLiteral("#FFC600") : QStringLiteral("#B86E00")));
    const QColor rawString = themeTextColor(theme, KSyntaxHighlighting::Theme::String, QColor(pal.isDark ? QStringLiteral("#3AD900") : QStringLiteral("#2B8A3E")));
    const QColor rawDataType = themeTextColor(theme, KSyntaxHighlighting::Theme::DataType, QColor(pal.isDark ? QStringLiteral("#78DCE8") : QStringLiteral("#0B7285")));
    const QColor rawConstant = themeTextColor(theme, KSyntaxHighlighting::Theme::Constant, QColor(pal.isDark ? QStringLiteral("#AB9DF2") : QStringLiteral("#862E9C")));
    const QColor rawInfo = themeTextColor(theme, KSyntaxHighlighting::Theme::Information, rawDataType);
    const QColor rawExt = themeTextColor(theme, KSyntaxHighlighting::Theme::Extension, rawString);

    pal.headingAccent = theme.isValid() ? blendColor(pal.foreground, rawFunc, 0.55) : pal.foreground;
    pal.linkColor = theme.isValid() ? rawFunc : fallback.color(QPalette::Link);
    pal.quoteText = blendColor(pal.foreground, rawComment, 0.45);
    pal.codeBackground = pal.isDark ? pal.background.lighter(126) : pal.background.darker(106);
    pal.inlineCodeBackground = pal.isDark ? pal.background.lighter(134) : pal.background.darker(108);
    pal.quoteBackground = pal.isDark ? pal.background.lighter(114) : pal.background.darker(103);
    pal.tableHeaderBackground = pal.isDark ? pal.background.lighter(136) : pal.background.darker(109);
    pal.tableAltRowBackground = pal.isDark ? pal.background.lighter(111) : pal.background.darker(102);
    pal.borderColor = pal.isDark ? pal.background.lighter(175) : pal.background.darker(126);
    pal.promptInColor = theme.isValid() ? rawFunc : pal.linkColor;
    pal.promptOutColor = theme.isValid() ? rawKeyword : pal.linkColor;
    pal.successColor = theme.isValid()
        ? (rawExt.greenF() >= rawExt.redF() ? rawExt : QColor(pal.isDark ? QStringLiteral("#A9DC76") : QStringLiteral("#2B8A3E")))
        : QColor(pal.isDark ? QStringLiteral("#A9DC76") : QStringLiteral("#2B8A3E"));
    pal.warningColor = theme.isValid() ? rawWarning : QColor(pal.isDark ? QStringLiteral("#FFD866") : QStringLiteral("#B86E00"));
    pal.infoColor = theme.isValid() ? rawInfo : QColor(pal.isDark ? QStringLiteral("#78DCE8") : QStringLiteral("#1864AB"));
    pal.errorForeground = rawError;
    pal.errorBackground = blendColor(pal.background, rawError, pal.isDark ? 0.22 : 0.12);
    pal.stderrForeground = blendColor(pal.foreground, rawError, 0.65);
    pal.stderrBackground = blendColor(pal.background, rawError, pal.isDark ? 0.14 : 0.08);

    // Derive ANSI 16-color palette from active theme so terminal output matches the editor theme
    pal.ansiColors[0] = pal.isDark ? blendColor(pal.background, pal.foreground, 0.35) : blendColor(pal.foreground, pal.background, 0.15);
    pal.ansiColors[1] = rawError;
    pal.ansiColors[2] = pal.successColor;
    pal.ansiColors[3] = pal.warningColor;
    pal.ansiColors[4] = pal.infoColor;
    pal.ansiColors[5] = rawConstant;
    pal.ansiColors[6] = rawDataType;
    pal.ansiColors[7] = pal.foreground;

    for (int i = 0; i < 8; ++i) {
        pal.ansiBrightColors[i] = pal.isDark ? pal.ansiColors[i].lighter(115) : pal.ansiColors[i].darker(115);
    }
    pal.ansiBrightColors[0] = pal.quoteText;
    return pal;
}

void MarkdownRenderer::styleTablesRecursive(QTextDocument *document, const RenderPalette &pal)
{
    if (document) {
        styleTableFrameRecursive(document->rootFrame(), pal);
    }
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
    document->setDocumentMargin(16.0);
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
            codeBlockFmt.setTopMargin(!block.previous().isValid() || !isCodeBlock(block.previous()) ? 8.0 : 0.0);
            codeBlockFmt.setBottomMargin(!block.next().isValid() || !isCodeBlock(block.next()) ? 10.0 : 0.0);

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
            hf.setTopMargin(headingLevel == 1 ? 12.0 : (headingLevel == 2 ? 10.0 : 8.0));
            hf.setBottomMargin(headingLevel <= 2 ? 5.0 : 4.0);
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

    styleTableFrameRecursive(document->rootFrame(), pal);

    cursor.endEditBlock();
    document->blockSignals(oldSignalsBlocked);
}

} // namespace KateNotebook
