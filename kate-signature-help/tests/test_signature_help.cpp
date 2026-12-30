#include "completionstyler.h"
#include "signatureparser.h"

#include <KTextEditor/Document>
#include <KTextEditor/Editor>
#include <KTextEditor/View>

#include <QFrame>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPluginLoader>
#include <QStackedWidget>
#include <QTextBrowser>
#include <QTreeView>
#include <QtTest>
#include <memory>

class TestSignatureHelp : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testParseGoogleDocstringAndOffsetParams()
    {
        QJsonObject p0;
        p0.insert(QStringLiteral("label"), QJsonArray{1, 14});
        QJsonObject p1;
        p1.insert(QStringLiteral("label"), QJsonArray{16, 49});
        QJsonObject p2;
        p2.insert(QStringLiteral("label"), QJsonArray{51, 64});

        QJsonObject sigObj;
        sigObj.insert(QStringLiteral("label"),
                      QStringLiteral("(template: str, template_format: str = \"f-string\", **kwargs: Any) -> SystemMessagePromptTemplate"));
        sigObj.insert(QStringLiteral("documentation"),
                      QStringLiteral("Create a class from a string template.\n\nArgs:\n    template: a template.\n    template_format: format for the template.\n\nReturns:\n    A SystemMessagePromptTemplate."));
        sigObj.insert(QStringLiteral("parameters"), QJsonArray{p0, p1, p2});

        QJsonObject obj;
        obj.insert(QStringLiteral("activeSignature"), 0);
        obj.insert(QStringLiteral("activeParameter"), 0);
        obj.insert(QStringLiteral("signatures"), QJsonArray{sigObj});
        const auto data = SignatureParser::parseJson(obj);

        QCOMPARE(data.signatures.size(), 1);
        const auto &sig = data.signatures.first();
        QCOMPARE(sig.params.size(), 3);
        QCOMPARE(sig.params.at(0).name, QStringLiteral("template"));
        QCOMPARE(sig.params.at(0).doc, QStringLiteral("a template."));
        QCOMPARE(sig.params.at(1).name, QStringLiteral("template_format"));
        QCOMPARE(sig.params.at(1).doc, QStringLiteral("format for the template."));
        QCOMPARE(sig.summaryDoc, QStringLiteral("Create a class from a string template."));

        const QString html = SignatureParser::renderSignatureHtml(sig, 0, true);
        QVERIFY(html.contains(QStringLiteral("#4fc1ff")));
        QVERIFY(html.contains(QStringLiteral("template: str")));
    }

    void testIsInsideFunctionCall()
    {
        QVERIFY(SignatureParser::isInsideFunctionCall(QStringLiteral("json.loads(")));
        QVERIFY(SignatureParser::isInsideFunctionCall(QStringLiteral("SystemMessagePromptTemplate.from_template(\"\" \\\n\"")));
        QVERIFY(SignatureParser::isInsideFunctionCall(QStringLiteral("foo(bar(1, 2), ")));
        QVERIFY(!SignatureParser::isInsideFunctionCall(QStringLiteral("json.loads(x)")));
        QVERIFY(!SignatureParser::isInsideFunctionCall(QStringLiteral("def my_func(")));
        QVERIFY(!SignatureParser::isInsideFunctionCall(QStringLiteral("class Foo(")));
        QVERIFY(!SignatureParser::isInsideFunctionCall(QStringLiteral("from json import (")));
        QVERIFY(!SignatureParser::isInsideFunctionCall(QStringLiteral("if (x > 1")));
    }

    void testPythonMultiImportTrigger()
    {
        QVERIFY(SignatureParser::shouldTriggerPythonMultiImport(
            QStringLiteral("from langchain_core.prompts import ChatPromptTemplate,"),
            QStringLiteral("from langchain_core.prompts import ChatPromptTemplate,"),
            QStringLiteral(",")));

        QVERIFY(SignatureParser::shouldTriggerPythonMultiImport(
            QStringLiteral("from langchain_core.prompts import ChatPromptTemplate, "),
            QStringLiteral("from langchain_core.prompts import ChatPromptTemplate, "),
            QStringLiteral(" ")));

        QVERIFY(SignatureParser::shouldTriggerPythonMultiImport(
            QStringLiteral("from json import "),
            QStringLiteral("from json import "),
            QStringLiteral(" ")));

        QVERIFY(SignatureParser::shouldTriggerPythonMultiImport(
            QStringLiteral("    "),
            QStringLiteral("from json import (\n    loads,\n    "),
            QStringLiteral("\n    ")));

        // Must NOT trigger on commas inside function calls or lists
        QVERIFY(!SignatureParser::shouldTriggerPythonMultiImport(
            QStringLiteral("foo(a, "),
            QStringLiteral("foo(a, "),
            QStringLiteral(" ")));
        QVERIFY(!SignatureParser::shouldTriggerPythonMultiImport(
            QStringLiteral("items = [1,"),
            QStringLiteral("items = [1,"),
            QStringLiteral(",")));
    }

    void testJsDocAndMultiLangImports()
    {
        QString summary;
        QMap<QString, QString> params;
        SignatureParser::parsePythonDocstring(
            QStringLiteral("Fetch a user.\n@param {string} id - User identifier.\n@param {boolean} [verbose] Include details.\n@returns User object"),
            &summary,
            &params);
        QCOMPARE(summary, QStringLiteral("Fetch a user."));
        QCOMPARE(params.value(QStringLiteral("id")), QStringLiteral("User identifier."));
        QCOMPARE(params.value(QStringLiteral("verbose")), QStringLiteral("Include details."));

        // TypeScript multi-import
        QVERIFY(SignatureParser::shouldTriggerMultiImport(
            QStringLiteral("TypeScript"),
            QStringLiteral("app.ts"),
            QStringLiteral("import { useState, "),
            QStringLiteral("import { useState, "),
            QStringLiteral(" ")));
        // Rust multi-import
        QVERIFY(SignatureParser::shouldTriggerMultiImport(
            QStringLiteral("Rust"),
            QStringLiteral("main.rs"),
            QStringLiteral("use std::collections::{HashMap, "),
            QStringLiteral("use std::collections::{HashMap, "),
            QStringLiteral(" ")));
        // Non-import brace in Rust must not trigger
        QVERIFY(!SignatureParser::shouldTriggerMultiImport(
            QStringLiteral("Rust"),
            QStringLiteral("main.rs"),
            QStringLiteral("let p = Point { x: 1, "),
            QStringLiteral("let p = Point { x: 1, "),
            QStringLiteral(" ")));
    }

    void testCompletionDetailCleaner()
    {
        bool isPill = false;
        QCOMPARE(CompletionItemDelegate::cleanDetail(
                     QStringLiteral("langchain_community"),
                     QStringLiteral("[<module 'langchain_community'>]"),
                     &isPill),
                 QStringLiteral("module"));
        QVERIFY(isPill);

        QCOMPARE(CompletionItemDelegate::cleanDetail(
                     QStringLiteral("chains"),
                     QStringLiteral("[<module 'langchain.chains'>]"),
                     &isPill),
                 QStringLiteral("module"));
        QVERIFY(isPill);

        QCOMPARE(CompletionItemDelegate::cleanDetail(
                     QStringLiteral("foo"),
                     QStringLiteral("[<module 'other.pkg'>]"),
                     &isPill),
                 QStringLiteral("module · other.pkg"));
        QVERIFY(!isPill);

        QCOMPARE(CompletionItemDelegate::cleanDetail(
                     QStringLiteral("Chroma"),
                     QStringLiteral("[class Chroma]"),
                     &isPill),
                 QStringLiteral("class"));
        QVERIFY(isPill);

        QCOMPARE(CompletionItemDelegate::cleanDetail(
                     QStringLiteral("embed_query"),
                     QStringLiteral("[(text: str) -> list[float]]"),
                     &isPill),
                 QStringLiteral("(text: str) -> list[float]"));
        QVERIFY(!isPill);

        // Merged Column-1 text produced by KateCompletionModel (Name + Arguments)
        const auto p1 = CompletionItemDelegate::parseDisplayText(QStringLiteral("langchain [<module 'langchain'>]"));
        QCOMPARE(p1.symbol, QStringLiteral("langchain"));
        QCOMPARE(p1.args, QString());
        QCOMPARE(p1.detail, QStringLiteral("module"));
        QVERIFY(p1.isKindPill);

        const auto p2 = CompletionItemDelegate::parseDisplayText(QStringLiteral("invoke(input, config=None) [(input: str) -> list[str]]"));
        QCOMPARE(p2.symbol, QStringLiteral("invoke"));
        QCOMPARE(p2.args, QStringLiteral("(input, config=None)"));
        QCOMPARE(p2.detail, QStringLiteral("(input: str) -> list[str]"));
        QVERIFY(!p2.isKindPill);

        const auto p3 = CompletionItemDelegate::parseDisplayText(QStringLiteral("langchain_community"));
        QCOMPARE(p3.symbol, QStringLiteral("langchain_community"));
        QCOMPARE(p3.detail, QString());
        QVERIFY(!p3.isKindPill);
    }

    void testCompletionStylerHooksRealView()
    {
        auto *ed = KTextEditor::Editor::instance();
        QVERIFY(ed != nullptr);
        std::unique_ptr<KTextEditor::Document> doc(ed->createDocument(nullptr));
        std::unique_ptr<KTextEditor::View> view(doc->createView(nullptr));
        QVERIFY(view != nullptr);

        CompletionStyler styler(nullptr);
        styler.scanExistingWidgets();

        QTreeView *compTree = nullptr;
        QFrame *docTip = nullptr;
        for (QObject *child : view->children()) {
            if (child && qstrcmp(child->metaObject()->className(), "KateCompletionWidget") == 0) {
                compTree = child->findChild<QTreeView *>();
            } else if (auto *f = qobject_cast<QFrame *>(child)) {
                if (f->findChild<QStackedWidget *>() && f->findChild<QTextBrowser *>()) {
                    docTip = f;
                }
            }
        }
        QVERIFY2(compTree != nullptr, "Expected KateCompletionWidget QTreeView on real KTextEditor::View");
        QVERIFY2(qobject_cast<CompletionItemDelegate *>(compTree->itemDelegate()) != nullptr,
                 "CompletionStyler must install CompletionItemDelegate on KateCompletionWidget's QTreeView");
        QVERIFY2(docTip != nullptr, "Expected DocTip QFrame on real KTextEditor::View");
        QVERIFY2(!docTip->styleSheet().isEmpty(), "CompletionStyler must style Kate's DocTip frame");
    }

    void testPluginBinaryLoads()
    {
        QPluginLoader loader(QStringLiteral(PLUGIN_PATH));
        QVERIFY2(loader.metaData().value(QStringLiteral("MetaData")).isObject(), qPrintable(loader.errorString()));
        const auto kplugin = loader.metaData().value(QStringLiteral("MetaData")).toObject().value(QStringLiteral("KPlugin")).toObject();
        QCOMPARE(kplugin.value(QStringLiteral("Name")).toString(), QStringLiteral("Signature Help & Multi-Import"));
    }
};

QTEST_MAIN(TestSignatureHelp)
#include "test_signature_help.moc"
