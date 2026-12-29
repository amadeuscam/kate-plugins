#include "fallbacktokenizer.h"
#include "semantictokens.h"
#include "themepalette.h"

#include <KSyntaxHighlighting/Repository>
#include <QJsonArray>
#include <QJsonObject>
#include <QPluginLoader>
#include <QTemporaryFile>
#include <QtTest/QtTest>

class TestSemanticColors : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testLspDeltaDecoding()
    {
        QJsonObject legend;
        legend.insert(QStringLiteral("tokenTypes"),
            QJsonArray{
                QStringLiteral("namespace"),
                QStringLiteral("class"),
                QStringLiteral("parameter"),
                QStringLiteral("selfParameter"),
                QStringLiteral("variable"),
                QStringLiteral("property"),
                QStringLiteral("function"),
                QStringLiteral("method"),
                QStringLiteral("keyword"),
            });
        legend.insert(QStringLiteral("tokenModifiers"),
            QJsonArray{
                QStringLiteral("definition"),
                QStringLiteral("readonly"),
                QStringLiteral("async"),
            });

        // Token 0: line 0, col 6, len 9, class + definition (mask=1)
        // Token 1: line 1, col 4, len 3, keyword (should be filtered out)
        // Token 2: line 1, col 8, len 3, method + async (mask=4)
        // Token 3: line 1, col 12, len 4, selfParameter (mask=0)
        // Token 4: line 1, col 18, len 5, parameter (mask=0)
        QJsonObject result;
        result.insert(QStringLiteral("data"),
            QJsonArray{
                0, 6, 9, 1, 1,
                1, 4, 3, 8, 0,
                0, 4, 3, 7, 4,
                0, 4, 4, 3, 0,
                0, 6, 5, 2, 0,
            });

        const QVector<SemanticToken> toks = SemanticTokensDecoder::decode(legend, result);
        QCOMPARE(toks.size(), 4);

        QCOMPARE(toks[0].line, 0);
        QCOMPARE(toks[0].column, 6);
        QCOMPARE(toks[0].length, 9);
        QCOMPARE(toks[0].type, QStringLiteral("class"));
        QVERIFY(toks[0].modifiers.contains(QStringLiteral("definition")));

        QCOMPARE(toks[1].line, 1);
        QCOMPARE(toks[1].column, 8);
        QCOMPARE(toks[1].type, QStringLiteral("method"));
        QVERIFY(toks[1].modifiers.contains(QStringLiteral("async")));

        QCOMPARE(toks[2].column, 12);
        QCOMPARE(toks[2].type, QStringLiteral("selfParameter"));

        QCOMPARE(toks[3].column, 18);
        QCOMPARE(toks[3].type, QStringLiteral("parameter"));
    }

    void testFallbackPythonHighlighting()
    {
        const QStringList lines = {
            QStringLiteral("import os"),
            QStringLiteral("from pathlib import Path"),
            QStringLiteral("class MyService:"),
            QStringLiteral("    MAX_ITEMS = 10"),
            QStringLiteral("    @property"),
            QStringLiteral("    def run(self, count: int) -> bool:"),
            QStringLiteral("        # comment with fake_call()"),
            QStringLiteral("        msg = \"string with fake_call()\""),
            QStringLiteral("        val = self.name.upper()"),
            QStringLiteral("        return count > self.MAX_ITEMS"),
        };

        const QVector<SemanticToken> toks = FallbackTokenizer::tokenize(lines, FallbackTokenizer::Language::Python);

        auto findToken = [&](int line, const QString &expectedText) -> QString {
            for (const SemanticToken &t : toks) {
                if (t.line == line && lines[line].mid(t.column, t.length) == expectedText) {
                    return t.type;
                }
            }
            return {};
        };

        QCOMPARE(findToken(0, QStringLiteral("os")), QStringLiteral("namespace"));
        QCOMPARE(findToken(1, QStringLiteral("Path")), QStringLiteral("class"));
        QCOMPARE(findToken(2, QStringLiteral("MyService")), QStringLiteral("class"));
        QCOMPARE(findToken(3, QStringLiteral("MAX_ITEMS")), QStringLiteral("variable"));
        QCOMPARE(findToken(4, QStringLiteral("property")), QStringLiteral("decorator"));
        QCOMPARE(findToken(5, QStringLiteral("run")), QStringLiteral("function"));
        QCOMPARE(findToken(5, QStringLiteral("self")), QStringLiteral("selfParameter"));
        QCOMPARE(findToken(5, QStringLiteral("count")), QStringLiteral("parameter"));
        // Comments & strings must NOT be tokenized
        QCOMPARE(findToken(6, QStringLiteral("fake_call")), QString());
        QCOMPARE(findToken(7, QStringLiteral("fake_call")), QString());
        // Member chain: self.name.upper()
        QCOMPARE(findToken(8, QStringLiteral("self")), QStringLiteral("selfParameter"));
        QCOMPARE(findToken(8, QStringLiteral("name")), QStringLiteral("property"));
        QCOMPARE(findToken(8, QStringLiteral("upper")), QStringLiteral("method"));
        // Parameter reused inside function body
        QCOMPARE(findToken(9, QStringLiteral("count")), QStringLiteral("parameter"));
    }

    void testThemePaletteAndOverrides()
    {
        KSyntaxHighlighting::Repository repo;
        const KSyntaxHighlighting::Theme darkTheme = repo.defaultTheme(KSyntaxHighlighting::Repository::DarkTheme);

        QTemporaryFile cfg;
        QVERIFY(cfg.open());
        cfg.write("{\"rules\":{\"parameter\":{\"color\":\"#ff9900\",\"italic\":true}}}");
        cfg.flush();

        ThemePalette palette;
        palette.rebuild(darkTheme, cfg.fileName());
        QVERIFY(palette.isDark());

        auto paramAttr = palette.attributeFor(QStringLiteral("parameter"), {});
        QVERIFY(paramAttr);
        QCOMPARE(paramAttr->foreground().color(), QColor(QStringLiteral("#ff9900")));
        QVERIFY(paramAttr->fontItalic());

        auto depFuncAttr = palette.attributeFor(QStringLiteral("function"), {QStringLiteral("deprecated")});
        QVERIFY(depFuncAttr);
        QVERIFY(depFuncAttr->fontStrikeOut());

        auto selfAttr = palette.attributeFor(QStringLiteral("selfParameter"), {});
        QVERIFY(selfAttr);
        QVERIFY(selfAttr->fontItalic());
    }

    void testUtf8AndUtf32PositionConversionAndAlignment()
    {
        // Spanish accented characters (2 bytes in UTF-8, 1 UTF-16 code unit each)
        const QString line = QStringLiteral("msg = f\"Versión: {modelo_coche}\"");
        const int utf16Col = line.indexOf(QStringLiteral("modelo_coche"));
        const QByteArray prefixUtf8 = line.left(utf16Col).toUtf8();
        const int utf8Col = prefixUtf8.size();
        const int utf8Len = QByteArray("modelo_coche").size();

        // Confirm UTF-8 byte offset actually differs from UTF-16 column due to 'ó'
        QVERIFY(utf8Col > utf16Col);

        int outCol = -1;
        int outLen = -1;
        QVERIFY(SemanticTokensDecoder::convertColumnRange(line, utf8Col, utf8Len, QStringLiteral("utf-8"), outCol, outLen));
        QCOMPARE(outCol, utf16Col);
        QCOMPARE(outLen, 12);
        QCOMPARE(line.mid(outCol, outLen), QStringLiteral("modelo_coche"));
        QVERIFY(SemanticTokensDecoder::isAlignedWithIdentifierBoundaries(line, outCol, outLen));

        // Misaligned token (e.g., UTF-8 byte offset mistakenly applied directly to UTF-16 string) splits identifier
        QVERIFY(!SemanticTokensDecoder::isAlignedWithIdentifierBoundaries(line, utf8Col, utf8Len));

        // 4-byte emoji (2 UTF-16 code units, 4 UTF-8 bytes, 1 UTF-32 codepoint)
        const QString emojiLine = QStringLiteral("x = \"🚀\" + value");
        const int valUtf16 = emojiLine.indexOf(QStringLiteral("value"));
        const int valUtf8 = emojiLine.left(valUtf16).toUtf8().size();
        QVERIFY(SemanticTokensDecoder::convertColumnRange(emojiLine, valUtf8, 5, QStringLiteral("utf-8"), outCol, outLen));
        QCOMPARE(emojiLine.mid(outCol, outLen), QStringLiteral("value"));

        // UTF-32 codepoint count before "value": `x = "` (5) + `🚀` (1) + `" + ` (4) = 10
        QVERIFY(SemanticTokensDecoder::convertColumnRange(emojiLine, 10, 5, QStringLiteral("utf-32"), outCol, outLen));
        QCOMPARE(emojiLine.mid(outCol, outLen), QStringLiteral("value"));
    }

    void testPluginLoads()
    {
        QPluginLoader loader(QStringLiteral(PLUGIN_PATH));
        QVERIFY2(loader.load(), qPrintable(loader.errorString()));
        QVERIFY(loader.instance() != nullptr);
    }
};

QTEST_MAIN(TestSemanticColors)
#include "test_semantic_colors.moc"
