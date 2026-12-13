/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "markdownrenderer.h"

#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/Theme>

#include <QPointer>
#include <QSet>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTextFrame>
#include <QTextTable>
#include <QtTest/QtTest>

using namespace KateMarkdown;

class TestMarkdownRenderer final : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void rendersGfmElementsAndTables();
    void highlightsFencedCodeBlocksWithTheme();
    void preservesMultilineStateInCodeBlocks();
    void adaptsToDarkAndLightThemes();
    void exportsHtmlCleanly();
    void swapsDocumentsInTextBrowserSafely();

private:
    KSyntaxHighlighting::Repository m_repo;
};

void TestMarkdownRenderer::rendersGfmElementsAndTables()
{
    MarkdownRenderer renderer(m_repo);
    RenderOptions opts;
    opts.theme = m_repo.defaultTheme(KSyntaxHighlighting::Repository::DarkTheme);
    opts.baseUrl = QUrl::fromLocalFile(QStringLiteral("/tmp/"));

    const QString md = QStringLiteral(
        "# Title\n\n"
        "> Quoted text\n\n"
        "- [x] Done\n"
        "- [ ] Todo\n\n"
        "Inline `code_here` and [link](https://example.com).\n\n"
        "| Col A | Col B |\n"
        "|-------|-------|\n"
        "| 1     | 2     |\n");

    QTextDocument doc;
    renderer.renderInto(&doc, md, opts);

    QVERIFY(doc.blockCount() >= 5);
    QCOMPARE(doc.firstBlock().blockFormat().headingLevel(), 1);
    QCOMPARE(doc.baseUrl(), opts.baseUrl);

    bool foundTable = false;
    for (QTextFrame *frame : doc.rootFrame()->childFrames()) {
        if (auto *table = qobject_cast<QTextTable *>(frame)) {
            foundTable = true;
            QCOMPARE(table->rows(), 2);
            QCOMPARE(table->columns(), 2);
            QCOMPARE(table->format().headerRowCount(), 1);
        }
    }
    QVERIFY(foundTable);

    bool foundInlineCodeBg = false;
    bool foundLink = false;
    for (QTextBlock b = doc.begin(); b.isValid(); b = b.next()) {
        for (auto it = b.begin(); !it.atEnd(); ++it) {
            const auto cf = it.fragment().charFormat();
            if (it.fragment().text().contains(QStringLiteral("code_here")) && cf.background().isOpaque()) {
                foundInlineCodeBg = true;
            }
            if (cf.isAnchor() && cf.anchorHref() == QStringLiteral("https://example.com")) {
                foundLink = true;
            }
        }
    }
    QVERIFY(foundInlineCodeBg);
    QVERIFY(foundLink);
}

void TestMarkdownRenderer::highlightsFencedCodeBlocksWithTheme()
{
    MarkdownRenderer renderer(m_repo);
    RenderOptions opts;
    opts.theme = m_repo.defaultTheme(KSyntaxHighlighting::Repository::DarkTheme);

    const QString md = QStringLiteral(
        "```rs\n"
        "fn main() {\n"
        "    let x = \"hello\";\n"
        "    println!(\"{}\", x);\n"
        "}\n"
        "```\n");

    QTextDocument doc;
    renderer.renderInto(&doc, md, opts);

    QSet<QRgb> distinctColors;
    for (QTextBlock b = doc.begin(); b.isValid(); b = b.next()) {
        if (b.blockFormat().hasProperty(QTextFormat::BlockCodeFence) || b.blockFormat().nonBreakableLines()) {
            QVERIFY(b.blockFormat().background().isOpaque());
            for (auto it = b.begin(); !it.atEnd(); ++it) {
                const QColor fg = it.fragment().charFormat().foreground().color();
                if (fg.isValid()) {
                    distinctColors.insert(fg.rgb());
                }
            }
        }
    }
    QVERIFY2(distinctColors.size() >= 2, "Expected syntax-highlighted Rust tokens to have multiple theme colors");
}

void TestMarkdownRenderer::preservesMultilineStateInCodeBlocks()
{
    MarkdownRenderer renderer(m_repo);
    RenderOptions opts;
    opts.theme = m_repo.defaultTheme(KSyntaxHighlighting::Repository::LightTheme);
    const QColor commentColor = QColor::fromRgba(opts.theme.textColor(KSyntaxHighlighting::Theme::Comment));

    const QString md = QStringLiteral(
        "```cpp\n"
        "/* start comment\n"
        "still inside comment */\n"
        "int after = 42;\n"
        "```\n");

    QTextDocument doc;
    renderer.renderInto(&doc, md, opts);

    bool secondCommentLineHasCommentColor = false;
    for (QTextBlock b = doc.begin(); b.isValid(); b = b.next()) {
        if (b.text().contains(QStringLiteral("still inside comment"))) {
            for (auto it = b.begin(); !it.atEnd(); ++it) {
                if (it.fragment().text().contains(QStringLiteral("still inside comment"))) {
                    if (it.fragment().charFormat().foreground().color().rgb() == commentColor.rgb()) {
                        secondCommentLineHasCommentColor = true;
                    }
                }
            }
        }
    }
    QVERIFY(secondCommentLineHasCommentColor);
}

void TestMarkdownRenderer::adaptsToDarkAndLightThemes()
{
    const auto darkTheme = m_repo.defaultTheme(KSyntaxHighlighting::Repository::DarkTheme);
    const auto lightTheme = m_repo.defaultTheme(KSyntaxHighlighting::Repository::LightTheme);

    const RenderPalette darkPal = MarkdownRenderer::buildPalette(darkTheme, QPalette());
    const RenderPalette lightPal = MarkdownRenderer::buildPalette(lightTheme, QPalette());

    QVERIFY(darkPal.isDark);
    QVERIFY(!lightPal.isDark);
    QVERIFY(darkPal.background.lightnessF() < 0.4);
    QVERIFY(lightPal.background.lightnessF() > 0.6);
    QVERIFY(darkPal.foreground.lightnessF() > darkPal.background.lightnessF());
    QVERIFY(lightPal.foreground.lightnessF() < lightPal.background.lightnessF());
}

void TestMarkdownRenderer::exportsHtmlCleanly()
{
    MarkdownRenderer renderer(m_repo);
    RenderOptions opts;
    opts.theme = m_repo.defaultTheme(KSyntaxHighlighting::Repository::DarkTheme);

    const QString html = renderer.exportHtml(QStringLiteral("# Hello\n\n**World**"), opts);
    QVERIFY(html.contains(QStringLiteral("Hello")));
    QVERIFY(html.contains(QStringLiteral("World")));
    QVERIFY(html.contains(QStringLiteral("<html")));
}

void TestMarkdownRenderer::swapsDocumentsInTextBrowserSafely()
{
    MarkdownRenderer renderer(m_repo);
    RenderOptions opts;
    opts.theme = m_repo.defaultTheme(KSyntaxHighlighting::Repository::DarkTheme);

    QTextBrowser browser;
    browser.show();

    QPointer<QTextDocument> owned;
    for (int i = 0; i < 4; ++i) {
        auto *nextDoc = new QTextDocument(&browser);
        renderer.renderInto(nextDoc, QStringLiteral("# Pass %1\n\n```rust\nlet v = %1;\n```").arg(i), opts);
        QPointer<QTextDocument> prev = owned;
        owned = nextDoc;
        browser.setDocument(nextDoc);
        if (prev) {
            prev->deleteLater();
        }
        QCoreApplication::processEvents();
    }

    QVERIFY(owned != nullptr);
    QVERIFY(browser.toPlainText().contains(QStringLiteral("Pass 3")));
}

QTEST_MAIN(TestMarkdownRenderer)
#include "test_markdownrenderer.moc"
