#include "completionstyler.h"
#include "lsp_bridge_core.h"
#include "signatureparser.h"

#include <KTextEditor/Document>
#include <KTextEditor/Editor>
#include <KTextEditor/View>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFrame>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QPluginLoader>
#include <QProcess>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QTreeView>
#include <QUrl>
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

    void testLspBridgeHelpers()
    {
        // 1. LspFramer fragmented + batched parsing
        LspBridge::LspFramer framer;
        const QByteArray m1 = LspBridge::LspFramer::encode("{\"id\":1,\"method\":\"ping\"}");
        const QByteArray m2 = LspBridge::LspFramer::encode("{\"id\":2,\"result\":\"pong\"}");
        const QByteArray combined = m1 + m2;
        framer.append(combined.left(12));
        QByteArray out;
        QVERIFY(!framer.takeMessage(out));
        framer.append(combined.mid(12));
        QVERIFY(framer.takeMessage(out));
        QCOMPARE(out, QByteArray("{\"id\":1,\"method\":\"ping\"}"));
        QVERIFY(framer.takeMessage(out));
        QCOMPARE(out, QByteArray("{\"id\":2,\"result\":\"pong\"}"));
        QVERIFY(!framer.takeMessage(out));

        // 2. CodeAction raw diagnostic restoration & quickfix narrowing
        const QJsonObject rawDiag = QJsonDocument::fromJson(
                                        "{\"range\":{\"start\":{\"line\":3,\"character\":0},\"end\":{\"line\":3,\"character\":12}},\"code\":\"F401\",\"source\":\"Ruff\",\"data\":{\"fix\":{}}}")
                                        .object();
        const QJsonObject origParams = QJsonDocument::fromJson(
                                           "{\"textDocument\":{\"uri\":\"file:///tmp/a.py\"},\"range\":{\"start\":{\"line\":3,\"character\":2},\"end\":{\"line\":3,\"character\":2}},\"context\":{\"diagnostics\":[]}}")
                                           .object();
        bool wantsSource = true;
        const QJsonObject enriched = LspBridge::enrichCodeActionParams(origParams, QJsonArray{rawDiag}, &wantsSource);
        QVERIFY(!wantsSource);
        const QJsonObject ctx = enriched.value(QStringLiteral("context")).toObject();
        QCOMPARE(ctx.value(QStringLiteral("diagnostics")).toArray().size(), 1);
        QCOMPARE(ctx.value(QStringLiteral("diagnostics")).toArray().first().toObject().value(QStringLiteral("code")).toString(), QStringLiteral("F401"));
        QCOMPARE(ctx.value(QStringLiteral("only")).toArray().first().toString(), QStringLiteral("quickfix"));

        const QJsonArray actions = QJsonDocument::fromJson(
                                       "[{\"title\":\"Remove unused import\",\"kind\":\"quickfix\"},{\"title\":\"Organize Imports\",\"kind\":\"source.organizeImports.ruff\"}]")
                                       .array();
        const QJsonArray filtered = LspBridge::filterNonSourceCodeActions(actions, false);
        QCOMPARE(filtered.size(), 1);
        QCOMPARE(filtered.first().toObject().value(QStringLiteral("title")).toString(), QStringLiteral("Remove unused import"));
        QCOMPARE(LspBridge::filterNonSourceCodeActions(actions, true).size(), 2);

        // 3. Capability merge (ty + ruff)
        const QJsonObject tyCaps = QJsonDocument::fromJson(
                                       "{\"textDocumentSync\":{\"openClose\":true,\"change\":2},\"completionProvider\":{\"triggerCharacters\":[\".\"]},\"codeActionProvider\":{\"codeActionKinds\":[\"quickfix\"]},\"executeCommandProvider\":{\"commands\":[\"ty.debug\"]}}")
                                       .object();
        const QJsonObject ruffCaps = QJsonDocument::fromJson(
                                         "{\"textDocumentSync\":{\"openClose\":true,\"change\":2},\"documentFormattingProvider\":true,\"codeActionProvider\":{\"codeActionKinds\":[\"quickfix\",\"source.fixAll.ruff\"],\"resolveProvider\":true},\"executeCommandProvider\":{\"commands\":[\"ruff.applyFormat\"]}}")
                                         .object();
        const QJsonObject merged = LspBridge::mergeCapabilities({tyCaps, ruffCaps});
        QVERIFY(merged.value(QStringLiteral("documentFormattingProvider")).toBool());
        QVERIFY(merged.value(QStringLiteral("completionProvider")).isObject());
        QVERIFY(merged.value(QStringLiteral("codeActionProvider")).toObject().value(QStringLiteral("resolveProvider")).toBool());
        QCOMPARE(merged.value(QStringLiteral("executeCommandProvider")).toObject().value(QStringLiteral("commands")).toArray().size(), 2);

        // 4. Hover merge
        const QJsonObject h1 = QJsonDocument::fromJson("{\"contents\":{\"kind\":\"markdown\",\"value\":\"`int`\"}}").object();
        const QJsonObject h2 = QJsonDocument::fromJson("{\"contents\":{\"kind\":\"markdown\",\"value\":\"Ruff rule F401\"}}").object();
        const QJsonObject mh = LspBridge::mergeHoverResponses({h1, h2}).toObject();
        QVERIFY(mh.value(QStringLiteral("contents")).toObject().value(QStringLiteral("value")).toString().contains(QStringLiteral("Ruff rule F401")));
    }

    void testNativeBridgeLiveTyRuff()
    {
        const QString tyExe = LspBridge::resolveExecutable(QStringLiteral("ty"));
        const QString ruffExe = LspBridge::resolveExecutable(QStringLiteral("ruff"));
        if (!QFileInfo(tyExe).isExecutable() || !QFileInfo(ruffExe).isExecutable()) {
            QSKIP("ty or ruff not installed on PATH; skipping live mux test");
        }

        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString pyFile = tmp.filePath(QStringLiteral("sample.py"));
        const QString pySrc = QStringLiteral("import os\n\ndef greet(name: str, times: int = 1) -> str:\n    \"\"\"Return greeting.\"\"\"\n    return name * times\n\ngreet(\n");
        {
            QFile f(pyFile);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write(pySrc.toUtf8());
        }
        const QString fileUri = QUrl::fromLocalFile(pyFile).toString();
        const QString rootUri = QUrl::fromLocalFile(tmp.path()).toString();

        QProcess bridge;
        bridge.start(QStringLiteral(BRIDGE_BIN_PATH), {QStringLiteral("--quiet-server"), QStringLiteral("--ty-ruff")});
        QVERIFY2(bridge.waitForStarted(3000), qPrintable(bridge.errorString()));

        LspBridge::LspFramer rx;
        auto waitResponse = [&](int expectedId, int timeoutMs = 6000) -> QJsonObject {
            QElapsedTimer t;
            t.start();
            while (t.elapsed() < timeoutMs) {
                QByteArray payload;
                while (rx.takeMessage(payload)) {
                    const QJsonObject obj = QJsonDocument::fromJson(payload).object();
                    if (!obj.contains(QStringLiteral("method")) && obj.value(QStringLiteral("id")).toInt(-999) == expectedId) {
                        return obj;
                    }
                }
                if (bridge.waitForReadyRead(100)) {
                    rx.append(bridge.readAllStandardOutput());
                }
            }
            return {};
        };

        // 1. initialize
        const QJsonObject initReq = QJsonDocument::fromJson(
                                        QStringLiteral(
                                            "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"processId\":null,\"rootUri\":\"%1\",\"capabilities\":{\"textDocument\":{\"semanticTokens\":{\"requests\":{\"full\":true},\"tokenTypes\":[],\"tokenModifiers\":[],\"formats\":[\"relative\"]}}}}}")
                                            .arg(rootUri)
                                            .toUtf8())
                                        .object();
        bridge.write(LspBridge::LspFramer::encodeJson(initReq));
        const QJsonObject initResp = waitResponse(1);
        QVERIFY2(!initResp.isEmpty(), "Did not receive initialize response from native kate-lsp-bridge");
        const QJsonObject caps = initResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("capabilities")).toObject();
        QVERIFY2(caps.value(QStringLiteral("documentFormattingProvider")).toBool(), "Merged caps must include ruff documentFormattingProvider");
        QVERIFY2(caps.value(QStringLiteral("completionProvider")).isObject(), "Merged caps must include ty completionProvider");
        QVERIFY2(caps.value(QStringLiteral("signatureHelpProvider")).isObject(), "Merged caps must include ty signatureHelpProvider");
        QVERIFY2(caps.value(QStringLiteral("semanticTokensProvider")).isObject(), "Merged caps must include ty semanticTokensProvider");

        // 2. initialized + didOpen
        bridge.write(LspBridge::LspFramer::encodeJson(QJsonDocument::fromJson("{\"jsonrpc\":\"2.0\",\"method\":\"initialized\",\"params\":{}}").object()));
        QJsonObject didOpen;
        didOpen.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
        didOpen.insert(QStringLiteral("method"), QStringLiteral("textDocument/didOpen"));
        QJsonObject td;
        td.insert(QStringLiteral("uri"), fileUri);
        td.insert(QStringLiteral("languageId"), QStringLiteral("python"));
        td.insert(QStringLiteral("version"), 1);
        td.insert(QStringLiteral("text"), pySrc);
        didOpen.insert(QStringLiteral("params"), QJsonObject{{QStringLiteral("textDocument"), td}});
        bridge.write(LspBridge::LspFramer::encodeJson(didOpen));
        bridge.waitForBytesWritten(1000);

        // 3. Query live signatureHelp & semanticTokens via Unix side-channel socket
        const QString sockPath = LspBridge::sigHelpSocketDir() + QStringLiteral("/%1.sock").arg(bridge.processId());
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(sockPath), 2000);

        auto querySocket = [&](const QJsonObject &reqObj) -> QJsonObject {
            QLocalSocket sock;
            sock.connectToServer(sockPath);
            if (!sock.waitForConnected(2000)) {
                return {};
            }
            QByteArray raw = QJsonDocument(reqObj).toJson(QJsonDocument::Compact);
            raw.append('\n');
            sock.write(raw);
            sock.flush();
            QByteArray respBuf;
            QElapsedTimer t;
            t.start();
            while (t.elapsed() < 4000 && !respBuf.contains('\n')) {
                if (sock.waitForReadyRead(100)) {
                    respBuf.append(sock.readAll());
                }
            }
            return QJsonDocument::fromJson(respBuf.left(respBuf.indexOf('\n'))).object();
        };

        // Wait briefly until didOpen is processed on the bridge
        QJsonObject sigResp;
        QElapsedTimer wt;
        wt.start();
        while (wt.elapsed() < 3000) {
            sigResp = querySocket(QJsonObject{
                {QStringLiteral("method"), QStringLiteral("signatureHelp")},
                {QStringLiteral("uri"), fileUri},
                {QStringLiteral("line"), 6},
                {QStringLiteral("character"), 6},
            });
            if (sigResp.value(QStringLiteral("matched")).toBool()) {
                break;
            }
            QTest::qWait(50);
        }
        QVERIFY2(sigResp.value(QStringLiteral("matched")).toBool(), "Unix socket side-channel did not match open document URI");
        QVERIFY2(!sigResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("signatures")).toArray().isEmpty(),
                 "Expected live ty signatureHelp result via native C++ bridge");

        const QJsonObject semResp = querySocket(QJsonObject{
            {QStringLiteral("method"), QStringLiteral("semanticTokens")},
            {QStringLiteral("uri"), fileUri},
        });
        QVERIFY(semResp.value(QStringLiteral("matched")).toBool());
        QVERIFY(semResp.value(QStringLiteral("supported")).toBool());
        QVERIFY(!semResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("data")).toArray().isEmpty());

        // 4. Clean shutdown removes Unix socket
        bridge.write(LspBridge::LspFramer::encodeJson(QJsonDocument::fromJson("{\"jsonrpc\":\"2.0\",\"id\":99,\"method\":\"shutdown\",\"params\":null}").object()));
        QVERIFY(!waitResponse(99).isEmpty());
        bridge.write(LspBridge::LspFramer::encodeJson(QJsonDocument::fromJson("{\"jsonrpc\":\"2.0\",\"method\":\"exit\",\"params\":null}").object()));
        bridge.closeWriteChannel();
        QVERIFY(bridge.waitForFinished(3000));
        QVERIFY(!QFileInfo::exists(sockPath));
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
