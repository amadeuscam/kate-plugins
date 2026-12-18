/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "notebookrenderer.h"
#include "notebookansi.h"

#include <KSyntaxHighlighting/Definition>
#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/State>

#include <QFontDatabase>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextDocumentFragment>
#include <QTextImageFormat>

namespace KateNotebook
{

namespace
{

bool insertImageFromMime(QTextDocument *doc,
                         QTextCursor &cursor,
                         const QString &mime,
                         const QJsonValue &val,
                         int maxImageWidth,
                         int &imageCounter)
{
    const QImage img = decodeMimeImage(mime, val);
    if (img.isNull()) {
        return false;
    }

    const QString ext = mime.section(QLatin1Char('/'), 1, 1).section(QLatin1Char('+'), 0, 0);
    const QString resourceName = QStringLiteral("notebook://image_%1.%2")
                                     .arg(++imageCounter)
                                     .arg(ext.isEmpty() ? QStringLiteral("png") : ext);
    doc->addResource(QTextDocument::ImageResource, QUrl(resourceName), img);

    QTextImageFormat imgFmt;
    imgFmt.setName(resourceName);
    if (maxImageWidth > 0 && img.width() > maxImageWidth) {
        const qreal ratio = static_cast<qreal>(maxImageWidth) / img.width();
        imgFmt.setWidth(maxImageWidth);
        imgFmt.setHeight(qRound(img.height() * ratio));
    }

    QTextBlockFormat bf;
    bf.setTopMargin(6.0);
    bf.setBottomMargin(6.0);
    cursor.insertBlock(bf);
    cursor.insertImage(imgFmt);
    return true;
}

QString detectCellLanguage(const QJsonObject &cell, const QString &source, const QString &notebookLang)
{
    const QString trimmed = source.trimmed();
    if (trimmed.startsWith(QStringLiteral("%%bash")) || trimmed.startsWith(QStringLiteral("%%sh"))) {
        return QStringLiteral("Bash");
    }
    if (trimmed.startsWith(QStringLiteral("%%html"))) {
        return QStringLiteral("HTML");
    }
    if (trimmed.startsWith(QStringLiteral("%%sql"))) {
        return QStringLiteral("SQL");
    }
    if (trimmed.startsWith(QStringLiteral("%%javascript")) || trimmed.startsWith(QStringLiteral("%%js"))) {
        return QStringLiteral("JavaScript");
    }
    const QJsonObject meta = cell.value(QStringLiteral("metadata")).toObject();
    const QString cellLang = meta.value(QStringLiteral("language")).toString();
    if (!cellLang.isEmpty()) {
        return cellLang;
    }
    return notebookLang.isEmpty() ? QStringLiteral("python") : notebookLang;
}

void insertHighlightedCodeCell(QTextCursor &cursor,
                               KSyntaxHighlighting::Repository &repo,
                               const KSyntaxHighlighting::Theme &theme,
                               const RenderPalette &pal,
                               const QFont &monoFont,
                               const QString &code,
                               const QString &lang)
{
    const QStringList lines = normalizeCarriageReturns(code).split(QLatin1Char('\n'));

    QTextCharFormat baseCodeFmt;
    baseCodeFmt.setFontFamilies({monoFont.family()});
    if (monoFont.pointSizeF() > 0) {
        baseCodeFmt.setFontPointSize(qMax(7.0, monoFont.pointSizeF() - 0.5));
    }
    baseCodeFmt.setForeground(pal.foreground);

    CodeBlockHighlighter highlighter(cursor, pal.foreground);
    if (theme.isValid()) {
        highlighter.setTheme(theme);
    } else {
        highlighter.setTheme(pal.isDark
                                 ? repo.defaultTheme(KSyntaxHighlighting::Repository::DarkTheme)
                                 : repo.defaultTheme(KSyntaxHighlighting::Repository::LightTheme));
    }
    const KSyntaxHighlighting::Definition def = MarkdownRenderer::resolveDefinition(repo, lang);
    highlighter.setDefinition(def);
    KSyntaxHighlighting::State hlState;

    for (int i = 0; i < lines.size(); ++i) {
        QTextBlockFormat bf;
        bf.setBackground(pal.codeBackground);
        bf.setLeftMargin(14.0);
        bf.setRightMargin(12.0);
        bf.setTopMargin(i == 0 ? 7.0 : 0.0);
        bf.setBottomMargin(i == lines.size() - 1 ? 8.0 : 0.0);
        bf.setProperty(QTextFormat::BlockCodeLanguage, lang);
        bf.setProperty(QTextFormat::BlockCodeFence, QStringLiteral("```"));

        cursor.insertBlock(bf, baseCodeFmt);
        const int linePos = cursor.block().position();
        const QString &line = lines.at(i);
        cursor.insertText(line, baseCodeFmt);

        if (def.isValid()) {
            hlState = highlighter.highlightSegment(linePos, 0, line, hlState);
            cursor.movePosition(QTextCursor::End);
        }
    }
}

void insertOutputTextBlock(QTextCursor &cursor,
                           const QString &text,
                           const QColor &bg,
                           const QColor &fg,
                           const QFont &monoFont,
                           const RenderPalette &pal,
                           bool parseAnsi)
{
    QTextBlockFormat bf;
    bf.setBackground(bg);
    bf.setLeftMargin(14.0);
    bf.setRightMargin(12.0);
    bf.setTopMargin(5.0);
    bf.setBottomMargin(6.0);

    QTextCharFormat cf;
    cf.setFontFamilies({monoFont.family()});
    if (monoFont.pointSizeF() > 0) {
        cf.setFontPointSize(qMax(7.0, monoFont.pointSizeF() - 1.0));
    }
    cf.setForeground(fg);

    cursor.insertBlock(bf, cf);
    if (parseAnsi) {
        insertAnsiText(cursor, text, cf, pal);
    } else {
        cursor.insertText(normalizeCarriageReturns(text), cf);
    }
}

void registerCellAttachments(QTextDocument *mainDoc,
                             QTextDocument *subDoc,
                             const QJsonObject &attachments)
{
    if (attachments.isEmpty()) {
        return;
    }
    for (auto it = attachments.begin(); it != attachments.end(); ++it) {
        const QJsonObject mimeObj = it.value().toObject();
        for (auto mit = mimeObj.begin(); mit != mimeObj.end(); ++mit) {
            if (!mit.key().startsWith(QStringLiteral("image/"))) {
                continue;
            }
            const QImage img = decodeMimeImage(mit.key(), mit.value());
            if (!img.isNull()) {
                const QUrl key(QStringLiteral("attachment:") + it.key());
                subDoc->addResource(QTextDocument::ImageResource, key, img);
                mainDoc->addResource(QTextDocument::ImageResource, key, img);
                break;
            }
        }
    }
}

} // namespace

NotebookRenderer::NotebookRenderer(KSyntaxHighlighting::Repository &repository)
    : m_repository(repository)
    , m_markdownRenderer(repository)
{
}

NotebookRenderResult NotebookRenderer::renderInto(QTextDocument *document,
                                                  const QByteArray &ipynbBytes,
                                                  const NotebookRenderOptions &options) const
{
    NotebookRenderResult result;
    if (!document) {
        return result;
    }

    const bool oldSignalsBlocked = document->signalsBlocked();
    document->blockSignals(true);

    const RenderPalette pal = MarkdownRenderer::buildPalette(options.theme, options.fallbackPalette);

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

    document->clear();
    if (options.baseUrl.isValid()) {
        document->setBaseUrl(options.baseUrl);
    }
    document->setDefaultFont(uiFont);
    document->setDocumentMargin(16.0);
    document->setDefaultStyleSheet(
        QStringLiteral("a { color: %1; text-decoration: underline; }")
            .arg(pal.linkColor.name(QColor::HexRgb)));

    QJsonParseError jsonErr;
    const QJsonDocument jsonDoc = QJsonDocument::fromJson(ipynbBytes, &jsonErr);
    if (jsonErr.error != QJsonParseError::NoError || !jsonDoc.isObject()) {
        result.validJson = false;
        result.parseError = jsonErr.errorString();

        QTextCursor cursor(document);
        QTextBlockFormat bf;
        bf.setBackground(pal.errorBackground);
        bf.setLeftMargin(12.0);
        bf.setRightMargin(12.0);
        bf.setTopMargin(8.0);
        bf.setBottomMargin(8.0);
        QTextCharFormat cf;
        cf.setForeground(pal.errorForeground);
        cf.setFontWeight(QFont::Bold);
        cursor.setBlockFormat(bf);
        cursor.insertText(
            QStringLiteral("Invalid Jupyter Notebook JSON (offset %1): %2")
                .arg(jsonErr.offset)
                .arg(jsonErr.errorString()),
            cf);

        document->blockSignals(oldSignalsBlocked);
        return result;
    }

    const QJsonObject root = jsonDoc.object();
    const QJsonObject metadata = root.value(QStringLiteral("metadata")).toObject();
    QString notebookLang = metadata.value(QStringLiteral("kernelspec")).toObject().value(QStringLiteral("language")).toString();
    if (notebookLang.isEmpty()) {
        notebookLang = metadata.value(QStringLiteral("language_info")).toObject().value(QStringLiteral("name")).toString();
    }
    if (notebookLang.isEmpty()) {
        notebookLang = QStringLiteral("python");
    }
    result.language = notebookLang;

    QJsonArray cells = root.value(QStringLiteral("cells")).toArray();
    if (cells.isEmpty() && root.contains(QStringLiteral("worksheets"))) {
        const QJsonArray worksheets = root.value(QStringLiteral("worksheets")).toArray();
        if (!worksheets.isEmpty()) {
            cells = worksheets.first().toObject().value(QStringLiteral("cells")).toArray();
        }
    }
    result.cellCount = cells.size();

    QTextCursor cursor(document);
    cursor.beginEditBlock();

    bool firstBlockUsed = false;
    int imageCounter = 0;

    auto ensureNewBlock = [&cursor, &firstBlockUsed](const QTextBlockFormat &bf, const QTextCharFormat &cf) {
        if (!firstBlockUsed) {
            firstBlockUsed = true;
            cursor.setBlockFormat(bf);
            cursor.setCharFormat(cf);
        } else {
            cursor.insertBlock(bf, cf);
        }
    };

    auto insertActionLink = [&cursor, &pal, &monoFont](const QString &label, const QString &href, const QColor &color) {
        QTextCharFormat linkCf;
        linkCf.setAnchor(true);
        linkCf.setAnchorHref(href);
        linkCf.setFontUnderline(false);
        linkCf.setForeground(color);
        linkCf.setFontFamilies({monoFont.family()});
        if (monoFont.pointSizeF() > 0) {
            linkCf.setFontPointSize(qMax(7.0, monoFont.pointSizeF() - 2.0));
        }
        cursor.insertText(QStringLiteral("  ") + label, linkCf);
    };

    for (int i = 0; i < cells.size(); ++i) {
        const QJsonObject cell = cells.at(i).toObject();
        const QString cellType = cell.value(QStringLiteral("cell_type")).toString();
        QString source = joinJsonText(cell.value(QStringLiteral("source")));
        if (source.isEmpty() && cell.contains(QStringLiteral("input"))) {
            source = joinJsonText(cell.value(QStringLiteral("input")));
        }

        if (cellType == QStringLiteral("markdown")) {
            if (options.interactiveLinks) {
                QTextBlockFormat hdrBf;
                hdrBf.setTopMargin(8.0);
                hdrBf.setBottomMargin(0.0);
                QTextCharFormat mutedCf;
                mutedCf.setForeground(pal.quoteText);
                mutedCf.setFontFamilies({monoFont.family()});
                if (monoFont.pointSizeF() > 0) {
                    mutedCf.setFontPointSize(qMax(7.0, monoFont.pointSizeF() - 2.0));
                }
                ensureNewBlock(hdrBf, mutedCf);
                cursor.insertText(QStringLiteral("Markdown"), mutedCf);
                insertActionLink(QStringLiteral("✎ Edit"), QStringLiteral("cell://edit/%1").arg(i), pal.linkColor);
                insertActionLink(QStringLiteral("+ Code"), QStringLiteral("cell://add-code/%1").arg(i), pal.quoteText);
                insertActionLink(QStringLiteral("+ MD"), QStringLiteral("cell://add-md/%1").arg(i), pal.quoteText);
                insertActionLink(QStringLiteral("×"), QStringLiteral("cell://delete/%1").arg(i), pal.errorForeground);
            }

            QTextDocument subDoc;
            registerCellAttachments(document, &subDoc, cell.value(QStringLiteral("attachments")).toObject());
            m_markdownRenderer.renderInto(&subDoc, source, options);

            QTextBlockFormat sepFmt;
            sepFmt.setTopMargin(2.0);
            sepFmt.setBottomMargin(2.0);
            ensureNewBlock(sepFmt, QTextCharFormat());
            cursor.insertFragment(QTextDocumentFragment(&subDoc));
            cursor.movePosition(QTextCursor::End);
            continue;
        }

        if (cellType == QStringLiteral("raw")) {
            QTextBlockFormat hdrFmt;
            hdrFmt.setTopMargin(8.0);
            hdrFmt.setBottomMargin(2.0);
            QTextCharFormat hdrChar;
            hdrChar.setForeground(pal.quoteText);
            hdrChar.setFontFamilies({monoFont.family()});
            hdrChar.setFontPointSize(qMax(7.0, uiFont.pointSizeF() - 1.5));
            ensureNewBlock(hdrFmt, hdrChar);
            cursor.insertText(QStringLiteral("Raw Cell"), hdrChar);
            if (options.interactiveLinks) {
                insertActionLink(QStringLiteral("✎ Edit"), QStringLiteral("cell://edit/%1").arg(i), pal.linkColor);
                insertActionLink(QStringLiteral("×"), QStringLiteral("cell://delete/%1").arg(i), pal.errorForeground);
            }

            insertOutputTextBlock(cursor, source, pal.quoteBackground, pal.foreground, monoFont, pal, false);
            continue;
        }

        if (cellType != QStringLiteral("code")) {
            continue;
        }

        const QJsonValue execVal = cell.value(QStringLiteral("execution_count")).isUndefined()
            ? cell.value(QStringLiteral("prompt_number"))
            : cell.value(QStringLiteral("execution_count"));
        const bool isRunningCell = (options.runningCellIndex == i);
        const QString execStr = isRunningCell
            ? QStringLiteral("*")
            : ((execVal.isDouble()) ? QString::number(execVal.toInt()) : QStringLiteral(" "));
        const QString cellLang = detectCellLanguage(cell, source, notebookLang);

        if (options.showCode) {
            QTextBlockFormat promptBf;
            promptBf.setTopMargin(10.0);
            promptBf.setBottomMargin(2.0);

            QTextCharFormat promptCf;
            promptCf.setForeground(isRunningCell ? pal.promptOutColor : pal.promptInColor);
            promptCf.setFontFamilies({monoFont.family()});
            if (monoFont.pointSizeF() > 0) {
                promptCf.setFontPointSize(qMax(7.0, monoFont.pointSizeF() - 1.5));
            }
            promptCf.setFontWeight(QFont::Bold);

            ensureNewBlock(promptBf, promptCf);
            cursor.insertText(QStringLiteral("In [%1]:").arg(execStr), promptCf);

            QTextCharFormat langCf = promptCf;
            langCf.setForeground(pal.quoteText);
            langCf.setFontWeight(QFont::Normal);
            cursor.insertText(isRunningCell ? QStringLiteral("  %1 (running...)").arg(cellLang) : QStringLiteral("  %1").arg(cellLang), langCf);

            if (options.interactiveLinks) {
                insertActionLink(QStringLiteral("▶ Run"), QStringLiteral("cell://run/%1").arg(i), pal.promptInColor);
                insertActionLink(QStringLiteral("✎ Edit"), QStringLiteral("cell://edit/%1").arg(i), pal.linkColor);
                insertActionLink(QStringLiteral("+ Code"), QStringLiteral("cell://add-code/%1").arg(i), pal.quoteText);
                insertActionLink(QStringLiteral("+ MD"), QStringLiteral("cell://add-md/%1").arg(i), pal.quoteText);
                insertActionLink(QStringLiteral("×"), QStringLiteral("cell://delete/%1").arg(i), pal.errorForeground);
            }

            insertHighlightedCodeCell(cursor, m_repository, options.theme, pal, monoFont, source, cellLang);
            firstBlockUsed = true;
        }

        if (!options.showOutputs) {
            continue;
        }

        const QJsonArray outputs = cell.value(QStringLiteral("outputs")).toArray();
        for (const QJsonValue &outVal : outputs) {
            const QJsonObject outObj = outVal.toObject();
            const QString outType = outObj.value(QStringLiteral("output_type")).toString();

            if (outType == QStringLiteral("stream")) {
                const QString streamName = outObj.value(QStringLiteral("name")).toString();
                const bool isStderr = (streamName == QStringLiteral("stderr"));
                const QString text = joinJsonText(outObj.value(QStringLiteral("text")));
                if (!firstBlockUsed) {
                    firstBlockUsed = true;
                }
                insertOutputTextBlock(
                    cursor,
                    text,
                    isStderr ? pal.stderrBackground : pal.quoteBackground,
                    isStderr ? pal.stderrForeground : pal.foreground,
                    monoFont,
                    pal,
                    true);
            } else if (outType == QStringLiteral("error")) {
                const QString ename = outObj.value(QStringLiteral("ename")).toString();
                const QString evalue = outObj.value(QStringLiteral("evalue")).toString();
                const QString tb = joinJsonText(outObj.value(QStringLiteral("traceback")), QStringLiteral("\n"));

                QString errText;
                if (!ename.isEmpty() || !evalue.isEmpty()) {
                    errText = QStringLiteral("%1: %2").arg(ename, evalue);
                }
                if (!tb.isEmpty()) {
                    if (!errText.isEmpty()) {
                        errText.append(QLatin1Char('\n'));
                    }
                    errText.append(tb);
                }

                if (!firstBlockUsed) {
                    firstBlockUsed = true;
                }
                insertOutputTextBlock(cursor, errText, pal.errorBackground, pal.errorForeground, monoFont, pal, true);
            } else if (outType == QStringLiteral("execute_result") || outType == QStringLiteral("display_data")) {
                if (outType == QStringLiteral("execute_result")) {
                    const QJsonValue outExec = outObj.value(QStringLiteral("execution_count"));
                    const QString outExecStr = outExec.isDouble() ? QString::number(outExec.toInt()) : execStr;
                    QTextBlockFormat outBf;
                    outBf.setTopMargin(4.0);
                    outBf.setBottomMargin(1.0);
                    QTextCharFormat outCf;
                    outCf.setForeground(pal.promptOutColor);
                    outCf.setFontFamilies({monoFont.family()});
                    if (monoFont.pointSizeF() > 0) {
                        outCf.setFontPointSize(qMax(7.0, monoFont.pointSizeF() - 1.5));
                    }
                    outCf.setFontWeight(QFont::Bold);
                    ensureNewBlock(outBf, outCf);
                    cursor.insertText(QStringLiteral("Out[%1]:").arg(outExecStr), outCf);
                } else if (!firstBlockUsed) {
                    firstBlockUsed = true;
                }

                const QJsonObject data = outObj.value(QStringLiteral("data")).toObject();
                bool rendered = false;

                static const QStringList imageMimes = {
                    QStringLiteral("image/png"),
                    QStringLiteral("image/jpeg"),
                    QStringLiteral("image/webp"),
                    QStringLiteral("image/gif"),
                    QStringLiteral("image/svg+xml"),
                };
                for (const QString &mime : imageMimes) {
                    if (data.contains(mime)) {
                        if (insertImageFromMime(document, cursor, mime, data.value(mime), options.maxImageWidth, imageCounter)) {
                            rendered = true;
                            break;
                        }
                    }
                }

                if (!rendered && data.contains(QStringLiteral("text/html"))) {
                    const QString html = joinJsonText(data.value(QStringLiteral("text/html")));
                    if (!html.trimmed().isEmpty()) {
                        cursor.insertBlock();
                        cursor.insertHtml(sanitizeOutputHtml(html, pal));
                        cursor.movePosition(QTextCursor::End);
                        rendered = true;
                    }
                }

                if (!rendered && data.contains(QStringLiteral("text/markdown"))) {
                    const QString md = joinJsonText(data.value(QStringLiteral("text/markdown")));
                    QTextDocument subDoc;
                    m_markdownRenderer.renderInto(&subDoc, md, options);
                    cursor.insertBlock();
                    cursor.insertFragment(QTextDocumentFragment(&subDoc));
                    cursor.movePosition(QTextCursor::End);
                    rendered = true;
                }

                if (!rendered && data.contains(QStringLiteral("text/latex"))) {
                    const QString tex = joinJsonText(data.value(QStringLiteral("text/latex")));
                    insertOutputTextBlock(cursor, tex, pal.quoteBackground, pal.headingAccent, monoFont, pal, false);
                    rendered = true;
                }

                if (!rendered && data.contains(QStringLiteral("text/plain"))) {
                    const QString plain = joinJsonText(data.value(QStringLiteral("text/plain")));
                    if (!plain.trimmed().isEmpty()) {
                        insertOutputTextBlock(cursor, plain, pal.quoteBackground, pal.foreground, monoFont, pal, true);
                    }
                }
            }
        }
    }

    MarkdownRenderer::styleTablesRecursive(document, pal);

    cursor.endEditBlock();
    document->blockSignals(oldSignalsBlocked);
    return result;
}

QString NotebookRenderer::exportHtml(const QByteArray &ipynbBytes, const NotebookRenderOptions &options) const
{
    NotebookRenderOptions htmlOpts = options;
    htmlOpts.interactiveLinks = false;
    QTextDocument doc;
    renderInto(&doc, ipynbBytes, htmlOpts);
    return doc.toHtml();
}

} // namespace KateNotebook
