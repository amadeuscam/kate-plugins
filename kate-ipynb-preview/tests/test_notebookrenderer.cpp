/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "notebookansi.h"
#include "notebookkernel.h"
#include "notebooklsp.h"
#include "notebookrenderer.h"
#include "notebookwidget.h"

#include <KTextEditor/Document>
#include <KTextEditor/Editor>
#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/Theme>

#include <QAction>
#include <QAbstractItemView>
#include <QCompleter>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QPushButton>
#include <QScrollBar>
#include <QScopeGuard>
#include <QSet>
#include <QSignalSpy>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTextFrame>
#include <QTextTable>
#include <QTreeWidget>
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
    void vscodeCommentShortcutsAreOptInAndUndoable();
    void vscodeLineShortcutsEditCells();
    void savesNotebookCommentShortcut();
    void lspProvidesDiagnosticsAndCompletions();
    void formatsPythonCellsCleanly();
    void savesLocalNotebookWithoutDialog();
    void savesPendingEditThroughDocument();
    void preservesPendingEditWhenCellFinishes();
    void reportsReadOnlySaveFailure();
    void savesWithCompletionPopupOpen();
    void savesEditedCellsAndStructure();
    void opensAndSavesNotebookWithLongOutputLine();
    void keepsLongReadOnlyNotebookProtected();
    void streamsLiveOutputsAndSupportsInput();
    void inspectsVariablesAndDiscoversEnvironments();
    void routesExecutionByStableCellIdAcrossInsertions();
    void incrementalMutationsPreserveCellUndoAndSupportNotebookUndo();
    void formattingIsUndoableWithCtrlZ();
    void commandModeNavigationAndFindBarWork();
    void lineNumbersLatexOutputAndUnifiedAnsiWork();
    void richPopupsAndStyledCompletionsRenderCleanly();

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

void TestNotebookRenderer::vscodeCommentShortcutsAreOptInAndUndoable()
{
    CellCodeEditor editor;
    editor.setCommentMarkers(QStringLiteral("#"), QStringLiteral("\"\"\""), QStringLiteral("\"\"\""));
    editor.setPlainText(QStringLiteral("x = 1\n    y = 2\nz = 3"));
    editor.show();

    QTest::keyClick(&editor, Qt::Key_8, Qt::ControlModifier);
    QCOMPARE(editor.toPlainText(), QStringLiteral("x = 1\n    y = 2\nz = 3"));

    qApp->setProperty("kate-vscode-personal-keybindings", true);
    const auto resetProperty = qScopeGuard([] { qApp->setProperty("kate-vscode-personal-keybindings", QVariant()); });
    QTextCursor cursor = editor.textCursor();
    cursor.setPosition(0);
    cursor.setPosition(16, QTextCursor::KeepAnchor);
    editor.setTextCursor(cursor);
    QTest::keyClick(&editor, Qt::Key_8, Qt::ControlModifier);
    QCOMPARE(editor.toPlainText(), QStringLiteral("# x = 1\n    # y = 2\nz = 3"));
    QTest::keyClick(&editor, Qt::Key_8, Qt::ControlModifier);
    QCOMPARE(editor.toPlainText(), QStringLiteral("x = 1\n    y = 2\nz = 3"));
    editor.undo();
    QCOMPARE(editor.toPlainText(), QStringLiteral("# x = 1\n    # y = 2\nz = 3"));
    editor.undo();
    QCOMPARE(editor.toPlainText(), QStringLiteral("x = 1\n    y = 2\nz = 3"));

    cursor = editor.textCursor();
    cursor.clearSelection();
    cursor.setPosition(0);
    editor.setTextCursor(cursor);
    QTest::keyClick(&editor, Qt::Key_7, Qt::ControlModifier);
    QCOMPARE(editor.toPlainText(), QStringLiteral("\"\"\"x = 1\"\"\"\n    y = 2\nz = 3"));
    QTest::keyClick(&editor, Qt::Key_7, Qt::ControlModifier);
    QCOMPARE(editor.toPlainText(), QStringLiteral("x = 1\n    y = 2\nz = 3"));

    editor.setReadOnly(true);
    QTest::keyClick(&editor, Qt::Key_8, Qt::ControlModifier);
    QCOMPARE(editor.toPlainText(), QStringLiteral("x = 1\n    y = 2\nz = 3"));
}

void TestNotebookRenderer::vscodeLineShortcutsEditCells()
{
    CellCodeEditor editor;
    editor.setPlainText(QStringLiteral("a\nb\nc"));
    editor.show();
    QTest::keyClick(&editor, Qt::Key_Down, Qt::AltModifier | Qt::ShiftModifier);
    QCOMPARE(editor.toPlainText(), QStringLiteral("a\nb\nc"));

    qApp->setProperty("kate-vscode-personal-keybindings", true);
    const auto resetProperty = qScopeGuard([] { qApp->setProperty("kate-vscode-personal-keybindings", QVariant()); });
    auto select = [&editor](int anchor, int position) {
        QTextCursor cursor = editor.textCursor();
        cursor.setPosition(anchor);
        cursor.setPosition(position, QTextCursor::KeepAnchor);
        editor.setTextCursor(cursor);
    };
    select(2, 2);
    QTest::keyClick(&editor, Qt::Key_Down, Qt::AltModifier | Qt::ShiftModifier);
    QCOMPARE(editor.toPlainText(), QStringLiteral("a\nb\nb\nc"));
    QCOMPARE(editor.textCursor().blockNumber(), 2);
    editor.undo();
    QCOMPARE(editor.toPlainText(), QStringLiteral("a\nb\nc"));
    select(2, 2);
    QTest::keyClick(&editor, Qt::Key_Up, Qt::AltModifier | Qt::ShiftModifier);
    QCOMPARE(editor.toPlainText(), QStringLiteral("a\nb\nb\nc"));
    QCOMPARE(editor.textCursor().blockNumber(), 1);
    editor.setPlainText(QStringLiteral("a\nb\nc"));

    select(2, 2);
    QTest::keyClick(&editor, Qt::Key_Down, Qt::AltModifier);
    QCOMPARE(editor.toPlainText(), QStringLiteral("a\nc\nb"));
    QCOMPARE(editor.textCursor().blockNumber(), 2);
    QTest::keyClick(&editor, Qt::Key_Down, Qt::AltModifier);
    QCOMPARE(editor.toPlainText(), QStringLiteral("a\nc\nb"));
    QTest::keyClick(&editor, Qt::Key_Up, Qt::AltModifier);
    QTest::keyClick(&editor, Qt::Key_Up, Qt::AltModifier);
    QCOMPARE(editor.toPlainText(), QStringLiteral("b\na\nc"));
    QCOMPARE(editor.textCursor().blockNumber(), 0);

    select(0, 3);
    QTest::keyClick(&editor, Qt::Key_Down, Qt::AltModifier);
    QCOMPARE(editor.toPlainText(), QStringLiteral("c\nb\na"));
    QCOMPARE(editor.textCursor().selectedText(), QStringLiteral("b\u2029a"));

    select(2, 2);
    QTest::keyClick(&editor, Qt::Key_K, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(editor.toPlainText(), QStringLiteral("c\na"));
    QTest::keyClick(&editor, Qt::Key_K, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(editor.toPlainText(), QStringLiteral("c"));
    QTest::keyClick(&editor, Qt::Key_K, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(editor.toPlainText(), QString());

    editor.setPlainText(QStringLiteral("a\nb\nc"));
    select(0, 0);
    QTest::keyClick(&editor, Qt::Key_L, Qt::ControlModifier);
    QCOMPARE(editor.textCursor().selectedText(), QStringLiteral("a\u2029"));
    QTest::keyClick(&editor, Qt::Key_L, Qt::ControlModifier);
    QCOMPARE(editor.textCursor().selectedText(), QStringLiteral("a\u2029b\u2029"));

    select(2, 2);
    QTest::keyClick(&editor, Qt::Key_BracketRight, Qt::ControlModifier);
    QCOMPARE(editor.toPlainText(), QStringLiteral("a\n    b\nc"));
    QTest::keyClick(&editor, Qt::Key_BracketLeft, Qt::ControlModifier);
    QCOMPARE(editor.toPlainText(), QStringLiteral("a\nb\nc"));

    editor.setReadOnly(true);
    QTest::keyClick(&editor, Qt::Key_Down, Qt::AltModifier);
    QCOMPARE(editor.toPlainText(), QStringLiteral("a\nb\nc"));
}

void TestNotebookRenderer::savesNotebookCommentShortcut()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString path = tmpDir.filePath(QStringLiteral("comment.ipynb"));
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write("{\"nbformat\":4,\"nbformat_minor\":5,\"metadata\":{\"custom\":\"keep\"},"
                           "\"cells\":[{\"cell_type\":\"code\",\"metadata\":{},\"execution_count\":1,"
                           "\"outputs\":[{\"output_type\":\"stream\",\"name\":\"stdout\",\"text\":[\"keep\"]}],"
                           "\"source\":[\"x = 1\\n\",\"y = 2\"]}]}") > 0);
    }

    qApp->setProperty("kate-vscode-personal-keybindings", true);
    const auto resetProperty = qScopeGuard([] { qApp->setProperty("kate-vscode-personal-keybindings", QVariant()); });
    auto *doc = KTextEditor::Editor::instance()->createDocument(nullptr);
    QVERIFY(doc->openUrl(QUrl::fromLocalFile(path)));
    auto *widget = new NotebookWidget(doc, m_repo);
    widget->show();
    auto *editor = widget->findChild<CellCodeEditor *>();
    QVERIFY(editor);
    editor->selectAll();
    QTest::keyClick(editor, Qt::Key_8, Qt::ControlModifier);
    QCOMPARE(editor->toPlainText(), QStringLiteral("# x = 1\n# y = 2"));
    QTest::keyClick(editor, Qt::Key_S, Qt::ControlModifier);
    QVERIFY(!doc->isModified());

    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    QCOMPARE(root.value(QStringLiteral("metadata")).toObject().value(QStringLiteral("custom")).toString(), QStringLiteral("keep"));
    const QJsonObject cell = root.value(QStringLiteral("cells")).toArray().at(0).toObject();
    QCOMPARE(cell.value(QStringLiteral("source")).toArray(), (QJsonArray{QStringLiteral("# x = 1\n"), QStringLiteral("# y = 2")}));
    QCOMPARE(cell.value(QStringLiteral("outputs")).toArray().size(), 1);
    delete widget;
    delete doc;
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

void TestNotebookRenderer::savesPendingEditThroughDocument()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString path = tmpDir.filePath(QStringLiteral("pending.ipynb"));
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write("{\"nbformat\":4,\"nbformat_minor\":5,\"metadata\":{},\"cells\":[{\"cell_type\":\"code\",\"metadata\":{},\"outputs\":[],\"source\":[\"before\"]}]}") > 0);
    }

    auto *doc = KTextEditor::Editor::instance()->createDocument(nullptr);
    QVERIFY(doc->openUrl(QUrl::fromLocalFile(path)));
    auto *widget = new NotebookWidget(doc, m_repo);
    auto *editor = widget->findChild<CellCodeEditor *>();
    QVERIFY(editor);
    editor->setPlainText(QStringLiteral("after"));
    QVERIFY(doc->isModified());
    QVERIFY(doc->save());

    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QJsonObject saved = QJsonDocument::fromJson(file.readAll()).object();
    QCOMPARE(saved.value(QStringLiteral("cells")).toArray().at(0).toObject()
                 .value(QStringLiteral("source")).toArray().at(0).toString(),
             QStringLiteral("after"));
    delete widget;
    delete doc;
}

void TestNotebookRenderer::preservesPendingEditWhenCellFinishes()
{
    auto *doc = KTextEditor::Editor::instance()->createDocument(nullptr);
    QVERIFY(doc->setText(QStringLiteral("{\"nbformat\":4,\"nbformat_minor\":5,\"metadata\":{},\"cells\":[{\"cell_type\":\"code\",\"metadata\":{},\"outputs\":[],\"source\":[\"before\"]}]}")));
    auto *widget = new NotebookWidget(doc, m_repo);
    auto *editor = widget->findChild<CellCodeEditor *>();
    auto *kernel = widget->findChild<NotebookKernel *>();
    QVERIFY(editor);
    QVERIFY(kernel);
    editor->setPlainText(QStringLiteral("after"));
    QVERIFY(QMetaObject::invokeMethod(kernel, "cellFinished", Qt::DirectConnection,
                                      Q_ARG(int, 0), Q_ARG(int, 1),
                                      Q_ARG(QJsonArray, QJsonArray()), Q_ARG(bool, false)));
    const QJsonObject cell = QJsonDocument::fromJson(doc->text().toUtf8()).object()
                                 .value(QStringLiteral("cells")).toArray().at(0).toObject();
    QCOMPARE(cell.value(QStringLiteral("source")).toArray().at(0).toString(), QStringLiteral("after"));
    QCOMPARE(cell.value(QStringLiteral("execution_count")).toInt(), 1);
    delete widget;
    delete doc;
}

void TestNotebookRenderer::reportsReadOnlySaveFailure()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString path = tmpDir.filePath(QStringLiteral("readonly.ipynb"));
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write("{\"nbformat\":4,\"nbformat_minor\":5,\"metadata\":{},\"cells\":[{\"cell_type\":\"code\",\"metadata\":{},\"outputs\":[],\"source\":[\"before\"]}]}") > 0);
    }

    auto *doc = KTextEditor::Editor::instance()->createDocument(nullptr);
    QVERIFY(doc->openUrl(QUrl::fromLocalFile(path)));
    auto *widget = new NotebookWidget(doc, m_repo);
    auto *editor = widget->findChild<CellCodeEditor *>();
    QVERIFY(editor);
    doc->setReadWrite(false);
    QVERIFY(editor->isReadOnly());
    widget->show();
    QSignalSpy jsonSpy(widget, &NotebookWidget::viewJsonRequested);
    QPushButton *jsonButton = nullptr;
    for (QPushButton *button : widget->findChildren<QPushButton *>()) {
        if (button->toolTip() == QStringLiteral("View raw .ipynb JSON in Kate")) {
            jsonButton = button;
            break;
        }
    }
    QVERIFY(jsonButton);
    jsonButton->click();
    QCOMPARE(jsonSpy.count(), 1);
    editor->setFocus();
    QTest::keyClicks(editor, QStringLiteral("unwanted"));
    QTest::keyClick(editor, Qt::Key_Return);
    QTest::keyClick(editor, Qt::Key_Tab);
    QTest::keyClick(editor, Qt::Key_Backspace);
    QTest::keyClicks(editor, QStringLiteral("("));
    QCOMPARE(editor->toPlainText(), QStringLiteral("before"));
    editor->setPlainText(QStringLiteral("after"));
    jsonButton->click();
    QCOMPARE(jsonSpy.count(), 1);
    QTest::keyClick(editor, Qt::Key_S, Qt::ControlModifier);
    bool errorShown = false;
    for (const QLabel *label : widget->findChildren<QLabel *>()) {
        errorShown |= label->isVisible() && label->text().contains(QStringLiteral("not been saved"));
    }
    QVERIFY(errorShown);
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QVERIFY(!file.readAll().contains("after"));
    file.close();
    doc->setReadWrite(true);
    QVERIFY(!editor->isReadOnly());
    QTest::keyClick(editor, Qt::Key_S, Qt::ControlModifier);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QVERIFY(file.readAll().contains("after"));
    delete widget;
    delete doc;
}

void TestNotebookRenderer::savesWithCompletionPopupOpen()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString path = tmpDir.filePath(QStringLiteral("completion.ipynb"));
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write("{\"nbformat\":4,\"nbformat_minor\":5,\"metadata\":{},\"cells\":[{\"cell_type\":\"code\",\"metadata\":{},\"outputs\":[],\"source\":[\"\"]}]}") > 0);
    }

    auto *doc = KTextEditor::Editor::instance()->createDocument(nullptr);
    QVERIFY(doc->openUrl(QUrl::fromLocalFile(path)));
    QMainWindow win;
    int globalSaveCalled = 0;
    auto *globalSave = new QAction(QStringLiteral("Global Save"), &win);
    globalSave->setShortcut(QKeySequence::Save);
    connect(globalSave, &QAction::triggered, &win, [&]() { ++globalSaveCalled; });
    win.addAction(globalSave);
    auto *widget = new NotebookWidget(doc, m_repo, &win);
    win.setCentralWidget(widget);
    win.show();
    win.activateWindow();
    auto *editor = widget->findChild<CellCodeEditor *>();
    QVERIFY(editor);
    editor->setFocus();
    QCoreApplication::processEvents();
    QVERIFY(editor->hasFocus());
    QTest::keyClicks(editor, QStringLiteral("sav"));
    editor->showCompletions(QStringLiteral("sav"), {QStringLiteral("saved_item"), QStringLiteral("saver")});
    auto *completer = editor->findChild<QCompleter *>();
    QVERIFY(completer);
    auto *popup = completer->popup();
    QVERIFY(popup->isVisible());
    QTest::keyClick(popup, Qt::Key_S, Qt::ControlModifier);
    QCOMPARE(globalSaveCalled, 0);
    QVERIFY(!doc->isModified());
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QVERIFY(file.readAll().contains("sav"));
    delete widget;
    delete doc;
}

void TestNotebookRenderer::savesEditedCellsAndStructure()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString path = tmpDir.filePath(QStringLiteral("structured.ipynb"));
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write("{\"nbformat\":4,\"nbformat_minor\":5,\"metadata\":{\"custom\":\"keep\"},"
                           "\"cells\":[{\"cell_type\":\"code\",\"metadata\":{\"tag\":\"keep\"},"
                           "\"execution_count\":1,\"outputs\":[{\"output_type\":\"stream\",\"name\":\"stdout\",\"text\":[\"hello\"]}],"
                           "\"source\":[\"before\"]}]}") > 0);
    }

    auto *doc = KTextEditor::Editor::instance()->createDocument(nullptr);
    QVERIFY(doc->openUrl(QUrl::fromLocalFile(path)));
    auto *widget = new NotebookWidget(doc, m_repo);
    widget->show();
    auto *editor = widget->findChild<CellCodeEditor *>();
    QVERIFY(editor);
    editor->setPlainText(QStringLiteral("first\nsecond"));
    QPushButton *add = nullptr;
    for (QPushButton *button : widget->findChildren<QPushButton *>()) {
        if (button->toolTip() == QStringLiteral("Add Markdown cell")) {
            add = button;
        }
        QVERIFY(button->toolTip() != QStringLiteral("Save notebook (Ctrl+S)"));
    }
    QVERIFY(add);
    add->click();
    QTest::keyClick(widget, Qt::Key_S, Qt::ControlModifier);
    QVERIFY(!doc->isModified());

    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    QCOMPARE(root.value(QStringLiteral("metadata")).toObject().value(QStringLiteral("custom")).toString(), QStringLiteral("keep"));
    const QJsonArray cells = root.value(QStringLiteral("cells")).toArray();
    QCOMPARE(cells.size(), 2);
    const QJsonObject code = cells.at(0).toObject();
    QCOMPARE(code.value(QStringLiteral("metadata")).toObject().value(QStringLiteral("tag")).toString(), QStringLiteral("keep"));
    QCOMPARE(code.value(QStringLiteral("source")).toArray(), (QJsonArray{QStringLiteral("first\n"), QStringLiteral("second")}));
    QCOMPARE(code.value(QStringLiteral("outputs")).toArray().size(), 1);
    QCOMPARE(cells.at(1).toObject().value(QStringLiteral("cell_type")).toString(), QStringLiteral("markdown"));
    delete widget;
    delete doc;
}

void TestNotebookRenderer::opensAndSavesNotebookWithLongOutputLine()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString path = tmpDir.filePath(QStringLiteral("long-output.ipynb"));
    const QString imageData(27000, QLatin1Char('A'));
    const QJsonObject output{
        {QStringLiteral("output_type"), QStringLiteral("display_data")},
        {QStringLiteral("metadata"), QJsonObject()},
        {QStringLiteral("data"), QJsonObject{{QStringLiteral("image/png"), imageData}}},
    };
    const QJsonObject cell{
        {QStringLiteral("cell_type"), QStringLiteral("code")},
        {QStringLiteral("metadata"), QJsonObject()},
        {QStringLiteral("execution_count"), 1},
        {QStringLiteral("outputs"), QJsonArray{output}},
        {QStringLiteral("source"), QJsonArray{QStringLiteral("before")}},
    };
    const QJsonObject root{
        {QStringLiteral("nbformat"), 4},
        {QStringLiteral("nbformat_minor"), 5},
        {QStringLiteral("metadata"), QJsonObject()},
        {QStringLiteral("cells"), QJsonArray{cell}},
    };
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write(QJsonDocument(root).toJson()) > 0);
    }

    auto *doc = KTextEditor::Editor::instance()->createDocument(nullptr);
    QVERIFY(doc->openUrl(QUrl::fromLocalFile(path)));
    QVERIFY(doc->openingError());
    QVERIFY(!doc->isReadWrite());
    auto *widget = new NotebookWidget(doc, m_repo);
    QVERIFY(!doc->openingError());
    QVERIFY(doc->isReadWrite());
    auto *editor = widget->findChild<CellCodeEditor *>();
    QVERIFY(editor);
    QVERIFY(!editor->isReadOnly());
    editor->setPlainText(QStringLiteral("after"));
    widget->show();
    QTest::keyClick(editor, Qt::Key_S, Qt::ControlModifier);
    QVERIFY(!doc->isModified());

    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QJsonObject saved = QJsonDocument::fromJson(file.readAll()).object();
    const QJsonObject savedCell = saved.value(QStringLiteral("cells")).toArray().at(0).toObject();
    QCOMPARE(savedCell.value(QStringLiteral("source")).toArray().at(0).toString(), QStringLiteral("after"));
    QCOMPARE(savedCell.value(QStringLiteral("outputs")).toArray().at(0).toObject()
                 .value(QStringLiteral("data")).toObject().value(QStringLiteral("image/png")).toString(), imageData);
    delete widget;
    delete doc;
}

void TestNotebookRenderer::keepsLongReadOnlyNotebookProtected()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString path = tmpDir.filePath(QStringLiteral("readonly-long.ipynb"));
    const QByteArray original = QByteArray("{\"nbformat\":4,\"nbformat_minor\":5,\"metadata\":{\"large\":\"")
        + QByteArray(27000, 'A') + "\"},\"cells\":[]}";
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(original), original.size());
    }
    QVERIFY(QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::ReadGroup | QFileDevice::ReadOther));
    auto *doc = KTextEditor::Editor::instance()->createDocument(nullptr);
    QVERIFY(doc->openUrl(QUrl::fromLocalFile(path)));
    QVERIFY(doc->openingError());
    auto *widget = new NotebookWidget(doc, m_repo);
    QVERIFY(doc->openingError());
    QVERIFY(!doc->isReadWrite());
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), original);
    delete widget;
    delete doc;
}

void TestNotebookRenderer::streamsLiveOutputsAndSupportsInput()
{
    NotebookKernel kernel;
    if (kernel.pythonExecutable().isEmpty()) {
        QSKIP("Python 3 not available");
    }

    QSignalSpy updateSpy(&kernel, &NotebookKernel::cellOutputUpdatedById);
    QSignalSpy finishSpy(&kernel, &NotebookKernel::cellFinishedById);

    kernel.enqueueCellById(
        QStringLiteral("stream-cell"),
        QStringLiteral("import time\nprint('chunk1', flush=True)\ntime.sleep(0.1)\nprint('chunk2', flush=True)"));
    QVERIFY(finishSpy.wait(8000));
    QCOMPARE(finishSpy.count(), 1);
    QCOMPARE(finishSpy.at(0).at(0).toString(), QStringLiteral("stream-cell"));
    QVERIFY2(updateSpy.count() >= 1, "Expected at least one live streaming output update before completion");

    // Test interactive stdin input() support
    finishSpy.clear();
    QString seenPrompt;
    connect(&kernel, &NotebookKernel::inputRequested, &kernel, [&](const QString &, const QString &prompt, bool) {
        seenPrompt = prompt;
        kernel.sendInputReply(QStringLiteral("KateUser"));
    });

    kernel.enqueueCellById(
        QStringLiteral("input-cell"),
        QStringLiteral("val = input('Your name? ')\nprint('Hello ' + val)"));
    QVERIFY(finishSpy.wait(8000));
    QCOMPARE(finishSpy.count(), 1);
    QCOMPARE(finishSpy.at(0).at(3).toBool(), false);
    QVERIFY(seenPrompt.contains(QStringLiteral("Your name?")));
    const QJsonArray outs = finishSpy.at(0).at(2).value<QJsonArray>();
    QString combined;
    for (const QJsonValue &v : outs) {
        combined.append(v.toObject().value(QStringLiteral("text")).toString());
    }
    QVERIFY2(combined.contains(QStringLiteral("Hello KateUser")), qPrintable(combined));
}

void TestNotebookRenderer::inspectsVariablesAndDiscoversEnvironments()
{
    const auto envs = NotebookKernel::discoverEnvironments(QDir::currentPath());
    QVERIFY(!envs.isEmpty());
    QVERIFY(!envs.first().label.isEmpty());
    QVERIFY(QFileInfo::exists(envs.first().pythonPath));

    NotebookKernel kernel;
    if (kernel.pythonExecutable().isEmpty()) {
        QSKIP("Python 3 not available");
    }
    QSignalSpy finishSpy(&kernel, &NotebookKernel::cellFinishedById);
    QSignalSpy varsSpy(&kernel, &NotebookKernel::variablesReady);

    kernel.enqueueCellById(QStringLiteral("v1"), QStringLiteral("nums = [10, 20, 30]\nmsg = 'hello'"));
    QVERIFY(finishSpy.wait(8000));
    QCOMPARE(finishSpy.at(0).at(3).toBool(), false);

    kernel.requestVariables();
    QVERIFY(varsSpy.wait(5000));
    const auto vars = varsSpy.at(0).at(0).value<QList<KernelVariable>>();
    bool foundNums = false;
    bool foundMsg = false;
    for (const KernelVariable &v : vars) {
        if (v.name == QStringLiteral("nums") && v.typeName == QStringLiteral("list") && v.sizeOrShape == QStringLiteral("len=3")) {
            foundNums = true;
        }
        if (v.name == QStringLiteral("msg") && v.typeName == QStringLiteral("str")) {
            foundMsg = true;
        }
    }
    QVERIFY(foundNums);
    QVERIFY(foundMsg);
}

void TestNotebookRenderer::routesExecutionByStableCellIdAcrossInsertions()
{
    auto *doc = KTextEditor::Editor::instance()->createDocument(nullptr);
    QVERIFY(doc->setText(QStringLiteral(
        "{\"nbformat\":4,\"nbformat_minor\":5,\"metadata\":{},\"cells\":["
        "{\"id\":\"target-id\",\"cell_type\":\"code\",\"metadata\":{},\"execution_count\":null,\"outputs\":[],\"source\":[\"x = 1\"]}]}")));

    auto *widget = new NotebookWidget(doc, m_repo);
    widget->show();
    QCoreApplication::processEvents();

    // Enter command mode and press 'a' to insert a new cell ABOVE target-id
    widget->setFocus();
    QTest::keyClick(widget, Qt::Key_A);
    QCoreApplication::processEvents();

    const auto cards = widget->findChildren<CellCardWidget *>();
    QCOMPARE(cards.size(), 2);
    // Find which card has target-id (should now be index 1)
    CellCardWidget *targetCard = nullptr;
    for (CellCardWidget *c : cards) {
        if (c->cellId() == QStringLiteral("target-id")) {
            targetCard = c;
            break;
        }
    }
    QVERIFY(targetCard != nullptr);
    QCOMPARE(targetCard->index(), 1);

    auto *kernel = widget->findChild<NotebookKernel *>();
    QVERIFY(kernel != nullptr);
    const QJsonArray outArr{QJsonObject{
        {QStringLiteral("output_type"), QStringLiteral("stream")},
        {QStringLiteral("name"), QStringLiteral("stdout")},
        {QStringLiteral("text"), QStringLiteral("routed-ok")},
    }};
    QVERIFY(QMetaObject::invokeMethod(kernel, "cellFinishedById", Qt::DirectConnection,
                                      Q_ARG(QString, QStringLiteral("target-id")),
                                      Q_ARG(int, 9),
                                      Q_ARG(QJsonArray, outArr),
                                      Q_ARG(bool, false)));

    const QJsonArray savedCells = QJsonDocument::fromJson(doc->text().toUtf8()).object().value(QStringLiteral("cells")).toArray();
    QCOMPARE(savedCells.size(), 2);
    QVERIFY(savedCells.at(0).toObject().value(QStringLiteral("outputs")).toArray().isEmpty());
    QCOMPARE(savedCells.at(1).toObject().value(QStringLiteral("execution_count")).toInt(), 9);
    QCOMPARE(savedCells.at(1).toObject().value(QStringLiteral("outputs")).toArray().size(), 1);

    delete widget;
    delete doc;
}

void TestNotebookRenderer::incrementalMutationsPreserveCellUndoAndSupportNotebookUndo()
{
    auto *doc = KTextEditor::Editor::instance()->createDocument(nullptr);
    QVERIFY(doc->setText(QStringLiteral(
        "{\"nbformat\":4,\"nbformat_minor\":5,\"metadata\":{},\"cells\":["
        "{\"id\":\"c0\",\"cell_type\":\"code\",\"metadata\":{},\"execution_count\":null,\"outputs\":[],\"source\":[\"orig\"]}]}")));

    auto *widget = new NotebookWidget(doc, m_repo);
    widget->show();
    QCoreApplication::processEvents();

    CellCardWidget *firstCard = widget->findChildren<CellCardWidget *>().at(0);
    CellCodeEditor *firstEditor = firstCard->editor();
    QVERIFY(firstEditor != nullptr);

    // Edit cell 0 via cursor so undo stack has an entry
    firstEditor->setFocus();
    QTextCursor tc = firstEditor->textCursor();
    tc.movePosition(QTextCursor::End);
    firstEditor->setTextCursor(tc);
    QTest::keyClicks(firstEditor, QStringLiteral("_edited"));
    QCOMPARE(firstEditor->toPlainText(), QStringLiteral("orig_edited"));

    // Add a cell below via toolbar button (must be incremental, NOT destroy firstCard/firstEditor!)
    QPushButton *addMd = nullptr;
    for (QPushButton *b : widget->findChildren<QPushButton *>()) {
        if (b->toolTip() == QStringLiteral("Add Markdown cell")) {
            addMd = b;
            break;
        }
    }
    QVERIFY(addMd != nullptr);
    addMd->click();
    QCoreApplication::processEvents();

    QCOMPARE(widget->findChildren<CellCardWidget *>().size(), 2);
    // Undo inside cell 0 MUST still work because cell 0 was never destroyed!
    firstEditor->undo();
    QCOMPARE(firstEditor->toPlainText(), QStringLiteral("orig"));

    // Undo adding the cell at notebook level
    QVERIFY(widget->undoStack()->canUndo());
    widget->undoStack()->undo();
    QCoreApplication::processEvents();
    QCOMPARE(widget->findChildren<CellCardWidget *>().size(), 1);

    // Redo restores it
    widget->undoStack()->redo();
    QCoreApplication::processEvents();
    QCOMPARE(widget->findChildren<CellCardWidget *>().size(), 2);

    delete widget;
    delete doc;
}

void TestNotebookRenderer::formattingIsUndoableWithCtrlZ()
{
    CellCodeEditor editor;
    editor.setPlainText(QStringLiteral("x=1+2"));
    editor.applyFormattedTextUndoable(QStringLiteral("x = 1 + 2"));
    QCOMPARE(editor.toPlainText(), QStringLiteral("x = 1 + 2"));

    editor.undo();
    QCOMPARE(editor.toPlainText(), QStringLiteral("x=1+2"));
}

void TestNotebookRenderer::commandModeNavigationAndFindBarWork()
{
    auto *doc = KTextEditor::Editor::instance()->createDocument(nullptr);
    QVERIFY(doc->setText(QStringLiteral(
        "{\"nbformat\":4,\"nbformat_minor\":5,\"metadata\":{},\"cells\":["
        "{\"id\":\"c0\",\"cell_type\":\"code\",\"metadata\":{},\"execution_count\":null,\"outputs\":[],\"source\":[\"alpha_token = 1\"]},"
        "{\"id\":\"c1\",\"cell_type\":\"code\",\"metadata\":{},\"execution_count\":null,\"outputs\":[],\"source\":[\"beta = alpha_token + 2\"]}]}")));

    auto *widget = new NotebookWidget(doc, m_repo);
    widget->resize(900, 700);
    widget->show();
    QCoreApplication::processEvents();

    // Command-mode: focus widget, move down with 'j', convert cell 1 to markdown with 'm', undo back to code
    widget->setFocus();
    QTest::keyClick(widget, Qt::Key_J);
    QTest::keyClick(widget, Qt::Key_M);
    QCoreApplication::processEvents();

    bool foundMd = false;
    for (CellCardWidget *c : widget->findChildren<CellCardWidget *>()) {
        if (c->index() == 1 && c->cellType() == QStringLiteral("markdown")) {
            foundMd = true;
        }
    }
    QVERIFY(foundMd);

    widget->undoStack()->undo();
    QCoreApplication::processEvents();

    // Integrated Find Bar across cells
    widget->openFindBar();
    auto *findInput = widget->findChild<QLineEdit *>();
    QVERIFY(findInput != nullptr);
    QVERIFY(findInput->isVisible());
    findInput->setText(QStringLiteral("alpha_token"));
    QCoreApplication::processEvents();

    bool sawTwoMatches = false;
    for (const QLabel *lbl : widget->findChildren<QLabel *>()) {
        if (lbl->text().contains(QStringLiteral("/ 2"))) {
            sawTwoMatches = true;
            break;
        }
    }
    QVERIFY(sawTwoMatches);

    widget->closeFindBar();
    QVERIFY(!findInput->isVisible());

    delete widget;
    delete doc;
}

void TestNotebookRenderer::lineNumbersLatexOutputAndUnifiedAnsiWork()
{
    auto *doc = KTextEditor::Editor::instance()->createDocument(nullptr);
    QVERIFY(doc->setText(QStringLiteral(
        "{\"nbformat\":4,\"nbformat_minor\":5,\"metadata\":{},\"cells\":["
        "{\"id\":\"c0\",\"cell_type\":\"code\",\"metadata\":{},\"execution_count\":1,"
        "\"outputs\":[{\"output_type\":\"display_data\",\"metadata\":{},\"data\":{\"text/latex\":\"\\\\frac{a}{b}\"}}],"
        "\"source\":[\"x = 1\\ny = 2\"]}]}")));

    auto *widget = new NotebookWidget(doc, m_repo);
    widget->resize(800, 600);
    widget->show();
    QCoreApplication::processEvents();

    auto *editor = widget->findChild<CellCodeEditor *>();
    QVERIFY(editor != nullptr);
    QCOMPARE(editor->lineNumberAreaWidth(), 0);
    widget->setLineNumbersVisible(true);
    QVERIFY(editor->lineNumberAreaWidth() > 0);

    bool foundLatex = false;
    for (const QTextBrowser *tb : widget->findChildren<QTextBrowser *>()) {
        if (tb->toPlainText().contains(QStringLiteral("\\frac{a}{b}"))) {
            foundLatex = true;
            break;
        }
    }
    QVERIFY(foundLatex);

    // Unified ANSI helper with 256-color, TrueColor, bold, italic, underline
    const RenderPalette pal = MarkdownRenderer::buildPalette(m_repo.defaultTheme(KSyntaxHighlighting::Repository::DarkTheme), QApplication::palette());
    const QString html = ansiToHtml(
        QStringLiteral("\x1b[1;3;4;38;2;10;20;30mrgb\x1b[0m \x1b[38;5;196m256\x1b[0m"),
        pal.foreground,
        pal);
    QVERIFY(html.contains(QStringLiteral("#0a141e")));
    QVERIFY(html.contains(QStringLiteral("font-weight:bold")));
    QVERIFY(html.contains(QStringLiteral("font-style:italic")));
    QVERIFY(html.contains(QStringLiteral("text-decoration:underline")));
    QVERIFY(html.contains(QStringLiteral("256")));

    delete widget;
    delete doc;
}

void TestNotebookRenderer::richPopupsAndStyledCompletionsRenderCleanly()
{
    CellCodeEditor editor;
    const KSyntaxHighlighting::Theme darkTheme = m_repo.defaultTheme(KSyntaxHighlighting::Repository::DarkTheme);
    const RenderPalette pal = MarkdownRenderer::buildPalette(darkTheme, QApplication::palette());
    editor.setAutocompleteEnabled(true);
    editor.setPopupAppearance(pal, darkTheme, QApplication::font(), QFontDatabase::systemFont(QFontDatabase::FixedFont), &m_repo);
    editor.resize(500, 120);
    editor.show();
    editor.setFocus();
    QCoreApplication::processEvents();

    // Rich completion popup with delegate + companion doc card
    QTest::keyClicks(&editor, QStringLiteral("Sta"));
    const QList<LspCompletionItem> items = {
        {QStringLiteral("StateGraph"), QStringLiteral("StateGraph"), QStringLiteral("<class 'StateGraph'>"), QStringLiteral("Build a stateful LangGraph workflow."), 7},
        {QStringLiteral("stack_data"), QStringLiteral("stack_data"), QStringLiteral("import stack_data"), QString(), 9},
    };
    editor.showRichCompletions(QStringLiteral("Sta"), items);
    QCoreApplication::processEvents();

    auto *completer = editor.findChild<QCompleter *>();
    QVERIFY(completer != nullptr);
    QVERIFY(completer->popup()->isVisible());
    QVERIFY(qobject_cast<CompletionItemDelegate *>(completer->popup()->itemDelegate()) != nullptr);

    // Rich hover card & diagnostic card
    RichInfoPopup *popup = editor.infoPopup();
    QVERIFY(popup != nullptr);
    popup->showMarkdown(RichInfoPopup::Kind::Hover,
                        QStringLiteral("Symbol Info"),
                        QStringLiteral("```python\ndef add_node(name: str, action: Callable) -> StateGraph\n```\n\nAdds a node to the graph."),
                        editor.mapToGlobal(QPoint(20, 20)));
    QVERIFY(popup->isVisible());
    auto *tb = popup->findChild<QTextBrowser *>();
    QVERIFY(tb != nullptr);
    QVERIFY(tb->toPlainText().contains(QStringLiteral("add_node")));

    const QList<LspDiagnostic> diags = {
        {0, 0, 3, 1, QStringLiteral("Unresolved reference `Sta`"), QStringLiteral("ty")},
    };
    popup->showDiagnostics(diags, editor.mapToGlobal(QPoint(20, 20)));
    QVERIFY(popup->isVisible());
    QVERIFY(tb->toPlainText().contains(QStringLiteral("Unresolved reference")));

    editor.hidePopups();
    QVERIFY(!popup->isVisible());
}

QTEST_MAIN(TestNotebookRenderer)
#include "test_notebookrenderer.moc"
