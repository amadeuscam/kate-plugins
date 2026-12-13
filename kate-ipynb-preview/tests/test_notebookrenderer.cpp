/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "notebookkernel.h"
#include "notebooklsp.h"
#include "notebookrenderer.h"
#include "notebookwidget.h"

#include <KTextEditor/Document>
#include <KTextEditor/Editor>
#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/Theme>

#include <QAction>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMainWindow>
#include <QScrollBar>
#include <QSet>
#include <QSignalSpy>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTextFrame>
#include <QTextTable>
#include <QtTest/QtTest>

using namespace KateNotebook;

class TestNotebookRenderer final : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void rendersCellsImagesTablesAndAnsi();
    void sanitizesHtmlAndHandlesInvalidJson();
    void togglesCodeAndOutputs();
    void executesCellsWithPersistentNamespaceAndErrors();
    void buildsInteractiveNotebookWidget();
    void keepsMultilineCodeEditorVisibleAndCompletesPython();
    void usesIpykernelWhenAvailableInVenv();
    void wideHtmlTableDoesNotClipBottomLine();
    void smartPythonIndentAndPairsWork();
    void lspProvidesDiagnosticsAndCompletions();
    void formatsPythonCellsCleanly();
    void savesLocalNotebookWithoutDialog();

private:
    KSyntaxHighlighting::Repository m_repo;
};

void TestNotebookRenderer::rendersCellsImagesTablesAndAnsi()
{
    // 1x1 PNG base64
    const QByteArray tinyPngB64 =
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+ip1sAAAAASUVORK5CYII=";

    QJsonObject mdCell{
        {QStringLiteral("cell_type"), QStringLiteral("markdown")},
        {QStringLiteral("metadata"), QJsonObject()},
        {QStringLiteral("source"), QJsonArray{QStringLiteral("# Demo Notebook\n"), QStringLiteral("Hello **Kate**!")}},
    };

    QJsonObject streamOut{
        {QStringLiteral("output_type"), QStringLiteral("stream")},
        {QStringLiteral("name"), QStringLiteral("stdout")},
        {QStringLiteral("text"), QJsonArray{QStringLiteral("\x1b[32mok\x1b[0m\n")}},
    };
    QJsonObject htmlOut{
        {QStringLiteral("output_type"), QStringLiteral("execute_result")},
        {QStringLiteral("execution_count"), 1},
        {QStringLiteral("data"), QJsonObject{
            {QStringLiteral("text/html"), QStringLiteral("<table><tr><th>A</th><th>B</th></tr><tr><td>1</td><td>2</td></tr></table>")},
            {QStringLiteral("text/plain"), QStringLiteral("fallback")},
        }},
    };
    QJsonObject imgOut{
        {QStringLiteral("output_type"), QStringLiteral("display_data")},
        {QStringLiteral("data"), QJsonObject{
            {QStringLiteral("image/png"), QString::fromLatin1(tinyPngB64)},
        }},
    };
    QJsonObject codeCell{
        {QStringLiteral("cell_type"), QStringLiteral("code")},
        {QStringLiteral("execution_count"), 1},
        {QStringLiteral("metadata"), QJsonObject()},
        {QStringLiteral("source"), QJsonArray{QStringLiteral("def greet(name):\n"), QStringLiteral("    return f'hi {name}'\n")}},
        {QStringLiteral("outputs"), QJsonArray{streamOut, htmlOut, imgOut}},
    };

    QJsonObject root{
        {QStringLiteral("nbformat"), 4},
        {QStringLiteral("nbformat_minor"), 5},
        {QStringLiteral("metadata"), QJsonObject{
            {QStringLiteral("kernelspec"), QJsonObject{{QStringLiteral("language"), QStringLiteral("python")}}},
        }},
        {QStringLiteral("cells"), QJsonArray{mdCell, codeCell}},
    };

    NotebookRenderer renderer(m_repo);
    NotebookRenderOptions opts;
    opts.theme = m_repo.defaultTheme(KSyntaxHighlighting::Repository::DarkTheme);

    QTextDocument doc;
    const NotebookRenderResult res = renderer.renderInto(&doc, QJsonDocument(root).toJson(), opts);

    QVERIFY(res.validJson);
    QCOMPARE(res.cellCount, 2);
    QCOMPARE(res.language, QStringLiteral("python"));

    const QString plain = doc.toPlainText();
    QVERIFY(plain.contains(QStringLiteral("Demo Notebook")));
    QVERIFY(plain.contains(QStringLiteral("In [1]:")));
    QVERIFY(plain.contains(QStringLiteral("Out[1]:")));
    QVERIFY(plain.contains(QStringLiteral("ok")));
    QVERIFY(!plain.contains(QStringLiteral("\x1b")));

    // Verify syntax highlighting colors in code block
    QSet<QRgb> codeColors;
    for (QTextBlock b = doc.begin(); b.isValid(); b = b.next()) {
        if (b.blockFormat().hasProperty(QTextFormat::BlockCodeFence)) {
            for (auto it = b.begin(); !it.atEnd(); ++it) {
                const QColor c = it.fragment().charFormat().foreground().color();
                if (c.isValid()) {
                    codeColors.insert(c.rgb());
                }
            }
        }
    }
    QVERIFY2(codeColors.size() >= 2, "Expected syntax-highlighted Python code cell");

    // Verify HTML table was parsed
    bool foundTable = false;
    for (QTextFrame *f : doc.rootFrame()->childFrames()) {
        if (auto *t = qobject_cast<QTextTable *>(f)) {
            foundTable = true;
            QCOMPARE(t->rows(), 2);
            QCOMPARE(t->columns(), 2);
        }
    }
    QVERIFY(foundTable);

    // Verify image resource registered
    QVERIFY(!doc.resource(QTextDocument::ImageResource, QUrl(QStringLiteral("notebook://image_1.png"))).isNull());
}

void TestNotebookRenderer::sanitizesHtmlAndHandlesInvalidJson()
{
    QJsonObject codeCell{
        {QStringLiteral("cell_type"), QStringLiteral("code")},
        {QStringLiteral("execution_count"), 1},
        {QStringLiteral("source"), QStringLiteral("x = 1")},
        {QStringLiteral("outputs"), QJsonArray{
            QJsonObject{
                {QStringLiteral("output_type"), QStringLiteral("display_data")},
                {QStringLiteral("data"), QJsonObject{
                    {QStringLiteral("text/html"), QStringLiteral("<p onclick='evil()'>Safe</p><script>alert(1)</script>")},
                }},
            },
        }},
    };
    QJsonObject root{
        {QStringLiteral("nbformat"), 4},
        {QStringLiteral("cells"), QJsonArray{codeCell}},
    };

    NotebookRenderer renderer(m_repo);
    NotebookRenderOptions opts;
    opts.interactiveLinks = false;

    const QString html = renderer.exportHtml(QJsonDocument(root).toJson(), opts);
    QVERIFY(html.contains(QStringLiteral("Safe")));
    QVERIFY(!html.contains(QStringLiteral("alert(1)")));
    QVERIFY(!html.contains(QStringLiteral("onclick")));

    QTextDocument invalidDoc;
    const NotebookRenderResult bad = renderer.renderInto(&invalidDoc, QByteArray("{not valid json"), opts);
    QVERIFY(!bad.validJson);
    QVERIFY(invalidDoc.toPlainText().contains(QStringLiteral("Invalid Jupyter Notebook JSON")));
}

void TestNotebookRenderer::togglesCodeAndOutputs()
{
    QJsonObject codeCell{
        {QStringLiteral("cell_type"), QStringLiteral("code")},
        {QStringLiteral("execution_count"), 2},
        {QStringLiteral("source"), QStringLiteral("secret_code_token = 99")},
        {QStringLiteral("outputs"), QJsonArray{
            QJsonObject{
                {QStringLiteral("output_type"), QStringLiteral("stream")},
                {QStringLiteral("name"), QStringLiteral("stdout")},
                {QStringLiteral("text"), QStringLiteral("visible_output_token")},
            },
        }},
    };
    QJsonObject root{
        {QStringLiteral("nbformat"), 4},
        {QStringLiteral("cells"), QJsonArray{codeCell}},
    };
    const QByteArray bytes = QJsonDocument(root).toJson();

    NotebookRenderer renderer(m_repo);
    NotebookRenderOptions opts;
    opts.showCode = false;
    opts.showOutputs = true;

    QTextDocument doc;
    renderer.renderInto(&doc, bytes, opts);
    QVERIFY(!doc.toPlainText().contains(QStringLiteral("secret_code_token")));
    QVERIFY(doc.toPlainText().contains(QStringLiteral("visible_output_token")));

    opts.showCode = true;
    opts.showOutputs = false;
    renderer.renderInto(&doc, bytes, opts);
    QVERIFY(doc.toPlainText().contains(QStringLiteral("secret_code_token")));
    QVERIFY(!doc.toPlainText().contains(QStringLiteral("visible_output_token")));
}

void TestNotebookRenderer::executesCellsWithPersistentNamespaceAndErrors()
{
    NotebookKernel kernel;
    if (kernel.pythonExecutable().isEmpty()) {
        QSKIP("Python 3 not available");
    }

    QSignalSpy finishedSpy(&kernel, &NotebookKernel::cellFinished);

    // Cell 0: define variable + print stdout
    kernel.enqueueCell(0, QStringLiteral("x = 21\nprint('hello from kate')"));
    QVERIFY(finishedSpy.wait(5000));
    QCOMPARE(finishedSpy.count(), 1);
    QCOMPARE(finishedSpy.at(0).at(0).toInt(), 0);
    QCOMPARE(finishedSpy.at(0).at(3).toBool(), false);
    const QJsonArray out0 = finishedSpy.at(0).at(2).value<QJsonArray>();
    QCOMPARE(out0.size(), 1);
    QCOMPARE(out0.at(0).toObject().value(QStringLiteral("name")).toString(), QStringLiteral("stdout"));
    QVERIFY(out0.at(0).toObject().value(QStringLiteral("text")).toString().contains(QStringLiteral("hello from kate")));

    // Cell 1: reuse x from persistent namespace + evaluate final expression
    finishedSpy.clear();
    kernel.enqueueCell(1, QStringLiteral("y = x * 2\ny"));
    QVERIFY(finishedSpy.wait(5000));
    QCOMPARE(finishedSpy.count(), 1);
    QCOMPARE(finishedSpy.at(0).at(3).toBool(), false);
    const QJsonArray out1 = finishedSpy.at(0).at(2).value<QJsonArray>();
    QCOMPARE(out1.size(), 1);
    QCOMPARE(out1.at(0).toObject().value(QStringLiteral("output_type")).toString(), QStringLiteral("execute_result"));
    QCOMPARE(out1.at(0).toObject().value(QStringLiteral("data")).toObject().value(QStringLiteral("text/plain")).toString(),
             QStringLiteral("42"));

    // Cell 2: capture runtime error cleanly
    finishedSpy.clear();
    kernel.enqueueCell(2, QStringLiteral("1 / 0"));
    QVERIFY(finishedSpy.wait(5000));
    QCOMPARE(finishedSpy.count(), 1);
    QCOMPARE(finishedSpy.at(0).at(3).toBool(), true);
    const QJsonArray out2 = finishedSpy.at(0).at(2).value<QJsonArray>();
    QCOMPARE(out2.at(0).toObject().value(QStringLiteral("output_type")).toString(), QStringLiteral("error"));
    QCOMPARE(out2.at(0).toObject().value(QStringLiteral("ename")).toString(), QStringLiteral("ZeroDivisionError"));

    // Restart clears namespace
    kernel.restart();
    finishedSpy.clear();
    kernel.enqueueCell(3, QStringLiteral("x"));
    QVERIFY(finishedSpy.wait(5000));
    QCOMPARE(finishedSpy.at(0).at(3).toBool(), true);
    const QJsonArray out3 = finishedSpy.at(0).at(2).value<QJsonArray>();
    QCOMPARE(out3.at(0).toObject().value(QStringLiteral("ename")).toString(), QStringLiteral("NameError"));
}

void TestNotebookRenderer::buildsInteractiveNotebookWidget()
{
    auto *ed = KTextEditor::Editor::instance();
    QVERIFY(ed != nullptr);
    auto *doc = ed->createDocument(nullptr);
    QVERIFY(doc != nullptr);

    const QString nbJson = QStringLiteral(
        "{\"nbformat\":4,\"nbformat_minor\":5,"
        "\"metadata\":{\"kernelspec\":{\"language\":\"python\"}},"
        "\"cells\":[{\"cell_type\":\"markdown\",\"metadata\":{},\"source\":[\"# Visual\"]} ,"
        "{\"cell_type\":\"code\",\"execution_count\":null,\"metadata\":{},\"outputs\":[],\"source\":[\"1 + 1\"]}]}");
    doc->setText(nbJson);

    NotebookWidget widget(doc, m_repo);
    widget.resize(900, 700);
    widget.show();
    QCoreApplication::processEvents();

    const auto cards = widget.findChildren<CellCardWidget *>();
    QCOMPARE(cards.size(), 2);
    QCOMPARE(cards.at(0)->cellType(), QStringLiteral("markdown"));
    QCOMPARE(cards.at(1)->cellType(), QStringLiteral("code"));

    delete doc;
}

void TestNotebookRenderer::keepsMultilineCodeEditorVisibleAndCompletesPython()
{
    auto *ed = KTextEditor::Editor::instance();
    auto *doc = ed->createDocument(nullptr);
    const QString nbJson = QStringLiteral(
        "{\"nbformat\":4,\"nbformat_minor\":5,"
        "\"metadata\":{\"kernelspec\":{\"language\":\"python\"}},"
        "\"cells\":[{\"cell_type\":\"code\",\"execution_count\":null,\"metadata\":{},\"outputs\":[],"
        "\"source\":[\"line1 = 1\\n\",\"line2 = 2\\n\",\"line3 = 3\\n\",\"line4 = 4\"]}]}");
    doc->setText(nbJson);

    NotebookWidget widget(doc, m_repo);
    widget.resize(900, 700);
    widget.show();
    QCoreApplication::processEvents();

    auto *editor = widget.findChild<CellCodeEditor *>();
    QVERIFY(editor != nullptr);
    QCOMPARE(editor->verticalScrollBar()->value(), 0);
    QCOMPARE(editor->verticalScrollBar()->maximum(), 0);
    QVERIFY(editor->height() >= 4 * editor->fontMetrics().lineSpacing() + 18);

    delete doc;

    NotebookKernel kernel;
    if (kernel.pythonExecutable().isEmpty()) {
        QSKIP("Python 3 not available");
    }
    QSignalSpy finishSpy(&kernel, &NotebookKernel::cellFinished);
    QSignalSpy compSpy(&kernel, &NotebookKernel::completionsReady);

    kernel.enqueueCell(0, QStringLiteral("my_text = 'kate'"));
    QVERIFY(finishSpy.wait(5000));

    kernel.requestCompletions(0, QStringLiteral("my_text.up"), QString());
    QVERIFY(compSpy.wait(5000));
    QCOMPARE(compSpy.count(), 1);
    const QStringList attrItems = compSpy.at(0).at(2).toStringList();
    QVERIFY(attrItems.contains(QStringLiteral("upper")));

    compSpy.clear();
    kernel.requestCompletions(0, QStringLiteral("pri"), QString());
    QVERIFY(compSpy.wait(5000));
    QVERIFY(compSpy.at(0).at(2).toStringList().contains(QStringLiteral("print")));
}

void TestNotebookRenderer::usesIpykernelWhenAvailableInVenv()
{
    const QString dsDir = QStringLiteral("/home/lucian/Documents/repos/datascience");
    const QString venvPy = NotebookKernel::detectPython(dsDir);
    if (!venvPy.contains(QStringLiteral(".venv"))) {
        QSKIP("datascience .venv not present");
    }

    NotebookKernel kernel;
    kernel.setWorkingDirectory(dsDir);
    kernel.setPythonExecutable(venvPy);

    QSignalSpy stateSpy(&kernel, &NotebookKernel::kernelStateChanged);
    QSignalSpy finishSpy(&kernel, &NotebookKernel::cellFinished);
    QSignalSpy compSpy(&kernel, &NotebookKernel::completionsReady);

    // Run IPython line magic only supported by real ipykernel
    kernel.enqueueCell(0, QStringLiteral("%pwd\nimport pandas as pd\ndf = pd.DataFrame({'col_alpha': [1, 2]})"));
    QVERIFY(finishSpy.wait(15000));
    QCOMPARE(finishSpy.count(), 1);
    QCOMPARE(finishSpy.at(0).at(3).toBool(), false);

    bool sawIpykernel = false;
    for (const QList<QVariant> &args : stateSpy) {
        if (args.at(2).toString().contains(QStringLiteral("ipykernel"))) {
            sawIpykernel = true;
            break;
        }
    }
    QVERIFY2(sawIpykernel, "Expected NotebookKernel to select ipykernel backend in .venv");

    kernel.requestCompletions(0, QStringLiteral("df.col_"), QString());
    QVERIFY(compSpy.wait(5000));
    QVERIFY(compSpy.at(0).at(2).toStringList().contains(QStringLiteral("col_alpha")));
}

void TestNotebookRenderer::wideHtmlTableDoesNotClipBottomLine()
{
    QString html = QStringLiteral("<div><table><thead><tr>");
    for (int c = 0; c < 25; ++c) {
        html += QStringLiteral("<th>column_%1_header</th>").arg(c);
    }
    html += QStringLiteral("</tr></thead><tbody><tr>");
    for (int c = 0; c < 25; ++c) {
        html += QStringLiteral("<td>value_%1_long</td>").arg(c);
    }
    html += QStringLiteral("</tr></tbody></table><p>5 rows x 25 columns</p></div>");

    QJsonObject out{
        {QStringLiteral("output_type"), QStringLiteral("execute_result")},
        {QStringLiteral("execution_count"), 1},
        {QStringLiteral("data"), QJsonObject{{QStringLiteral("text/html"), html}}},
    };
    QJsonObject cell{
        {QStringLiteral("cell_type"), QStringLiteral("code")},
        {QStringLiteral("execution_count"), 1},
        {QStringLiteral("metadata"), QJsonObject()},
        {QStringLiteral("source"), QStringLiteral("df.head()")},
        {QStringLiteral("outputs"), QJsonArray{out}},
    };
    QJsonObject root{
        {QStringLiteral("nbformat"), 4},
        {QStringLiteral("nbformat_minor"), 5},
        {QStringLiteral("cells"), QJsonArray{cell}},
    };

    auto *ed = KTextEditor::Editor::instance();
    auto *doc = ed->createDocument(nullptr);
    doc->setText(QString::fromUtf8(QJsonDocument(root).toJson()));

    NotebookWidget widget(doc, m_repo);
    widget.resize(700, 600);
    widget.show();
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();

    auto *tb = widget.findChild<QTextBrowser *>();
    QVERIFY(tb != nullptr);
    QVERIFY(tb->horizontalScrollBar()->maximum() > 0);
    QCOMPARE(tb->verticalScrollBar()->value(), 0);
    QCOMPARE(tb->verticalScrollBar()->maximum(), 0);
    QVERIFY(tb->viewport()->height() >= tb->document()->size().height());

    delete doc;
}

void TestNotebookRenderer::smartPythonIndentAndPairsWork()
{
    CellCodeEditor editor;
    editor.setSmartPythonEnabled(true);
    editor.show();

    QTest::keyClicks(&editor, QStringLiteral("def f(x"));
    QCOMPARE(editor.toPlainText(), QStringLiteral("def f(x)"));
    QTest::keyClick(&editor, Qt::Key_Right);
    QTest::keyClicks(&editor, QStringLiteral(":"));
    QTest::keyClick(&editor, Qt::Key_Return);
    QTest::keyClicks(&editor, QStringLiteral("return x"));
    QTest::keyClick(&editor, Qt::Key_Return);
    QTest::keyClicks(&editor, QStringLiteral("y = 1"));

    const QStringList lines = editor.toPlainText().split(QLatin1Char('\n'));
    QCOMPARE(lines.size(), 3);
    QCOMPARE(lines.at(0), QStringLiteral("def f(x):"));
    QCOMPARE(lines.at(1), QStringLiteral("    return x"));
    QCOMPARE(lines.at(2), QStringLiteral("y = 1"));
}

void TestNotebookRenderer::lspProvidesDiagnosticsAndCompletions()
{
    const QString workDir = QStringLiteral("/home/lucian/Documents/repos/datascience/lang");
    if (NotebookLspClient::detectServer(workDir).isEmpty()) {
        QSKIP("Python LSP server (ty/pyright/pylsp) not available");
    }

    NotebookLspClient lsp;
    QSignalSpy readySpy(&lsp, &NotebookLspClient::serverStateChanged);
    QSignalSpy diagSpy(&lsp, &NotebookLspClient::diagnosticsReceived);
    QSignalSpy compSpy(&lsp, &NotebookLspClient::completionReceived);

    lsp.configure(workDir, QUrl::fromLocalFile(workDir + QStringLiteral("/._kate_test.py")).toString());
    QVERIFY(readySpy.wait(5000));
    QVERIFY(lsp.isReady());

    lsp.updateDocument(QStringLiteral(
        "from langgraph.graph import StateGraph\n"
        "g = StateGraph(dict)\n"
        "g.add_\n"
        "unknown_symbol_xyz\n"));

    lsp.requestCompletion(2, 6, 0, QStringLiteral("g.add_"));
    QVERIFY(compSpy.wait(5000));
    const QStringList items = compSpy.at(0).at(2).toStringList();
    QVERIFY2(items.contains(QStringLiteral("add_node")), qPrintable(items.join(QLatin1Char(','))));

    if (diagSpy.isEmpty()) {
        QVERIFY(diagSpy.wait(5000));
    }
    const auto diags = diagSpy.last().at(0).value<QList<LspDiagnostic>>();
    QVERIFY(!diags.isEmpty());
}

void TestNotebookRenderer::formatsPythonCellsCleanly()
{
    NotebookKernel kernel;
    if (kernel.pythonExecutable().isEmpty()) {
        QSKIP("Python 3 not available");
    }
    kernel.warmUp();
    QSignalSpy readySpy(&kernel, &NotebookKernel::kernelStateChanged);
    QVERIFY(readySpy.wait(5000));

    QSignalSpy fmtSpy(&kernel, &NotebookKernel::formatReady);
    const QString messy = QStringLiteral(
        "from typing import Dict,TypedDict\n"
        "def thrid_node(state:AgentState)-> AgentState:\n"
        "    state[\"final\"]+=  f\"You are {state['age']} years old!\"\n"
        "    graph.add_edge(\"first_node\",\"second_node\")\n"
        "    return state");
    kernel.requestFormat(0, messy);
    QVERIFY(fmtSpy.wait(5000));
    QCOMPARE(fmtSpy.count(), 1);
    const QString out = fmtSpy.at(0).at(1).toString();
    QVERIFY(out.contains(QStringLiteral("from typing import Dict, TypedDict")));
    QVERIFY(out.contains(QStringLiteral("def thrid_node(state: AgentState) -> AgentState:")));
    QVERIFY(out.contains(QStringLiteral("state[\"final\"] += f\"You are {state['age']} years old!\"")));
    QVERIFY(out.contains(QStringLiteral("graph.add_edge(\"first_node\", \"second_node\")")));
}

void TestNotebookRenderer::savesLocalNotebookWithoutDialog()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString path = tmpDir.filePath(QStringLiteral("sample.ipynb"));
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("{\"nbformat\":4,\"nbformat_minor\":5,\"metadata\":{},\"cells\":[{\"cell_type\":\"code\",\"execution_count\":null,\"metadata\":{},\"outputs\":[],\"source\":[\"x = 1\"]}]}");
    }

    auto *ed = KTextEditor::Editor::instance();
    auto *doc = ed->createDocument(nullptr);
    QVERIFY(doc->openUrl(QUrl::fromLocalFile(path)));

    QMainWindow win;
    int globalSaveCalled = 0;
    auto *globalSaveAct = new QAction(QStringLiteral("Global Save"), &win);
    globalSaveAct->setShortcut(QKeySequence::Save);
    connect(globalSaveAct, &QAction::triggered, &win, [&]() { ++globalSaveCalled; });
    win.addAction(globalSaveAct);

    auto *widget = new NotebookWidget(doc, m_repo, &win);
    win.setCentralWidget(widget);
    win.show();
    QCoreApplication::processEvents();

    auto *editor = widget->findChild<CellCodeEditor *>();
    QVERIFY(editor != nullptr);
    editor->setFocus();
    QTest::keyClick(editor, Qt::Key_Return);
    QTest::keyClicks(editor, QStringLiteral("y = 2"));
    QTest::qWait(160);
    QVERIFY(doc->isModified());

    QTest::keyClick(editor, Qt::Key_S, Qt::ControlModifier);
    QCoreApplication::processEvents();
    QCOMPARE(globalSaveCalled, 0);
    QVERIFY(!doc->isModified());

    QFile saved(path);
    QVERIFY(saved.open(QIODevice::ReadOnly));
    QVERIFY(saved.readAll().contains("y = 2"));

    delete widget;
    delete doc;
}

QTEST_MAIN(TestNotebookRenderer)
#include "test_notebookrenderer.moc"
