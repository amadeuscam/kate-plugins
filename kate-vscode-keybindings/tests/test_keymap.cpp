/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/
#include "keymap.h"

#include <KActionCollection>
#include <KPluginFactory>
#include <KPluginMetaData>
#include <KTextEditor/Document>
#include <KTextEditor/Editor>
#include <KTextEditor/Plugin>
#include <KTextEditor/View>
#include <KXMLGUIFactory>
#include <KXmlGuiWindow>

#include <QAction>
#include <QKeyEvent>
#include <QSignalSpy>
#include <QtTest>

namespace Konsole
{
class TerminalDisplay final : public QWidget
{
    Q_OBJECT
public:
    using QWidget::QWidget;
    int interrupts = 0;
protected:
    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() == Qt::Key_C && event->modifiers() == Qt::ControlModifier) {
            ++interrupts;
        }
    }
};
}

class TestKeymap final : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void kateEditorActions();
    void terminalCopiesOnlyWithSelection();
    void loadsPluginAndRestoresOptIn();
};

void TestKeymap::kateEditorActions()
{
    KXmlGuiWindow window;
    auto *doc = KTextEditor::Editor::instance()->createDocument(&window);
    auto *view = doc->createView(&window);
    window.setCentralWidget(view);
    window.guiFactory()->addClient(view);
    doc->setHighlightingMode(QStringLiteral("Python"));
    doc->setText(QStringLiteral("alpha alpha"));
    view->setCursorPosition({0, 0});
    window.show();
    view->setFocus();
    QCoreApplication::processEvents();
    QWidget *target = QApplication::focusWidget();
    QVERIFY(target);
    QVERIFY(target->inherits("KateViewInternal"));

    QAction restart(&window);
    QSignalSpy restartSpy(&restart, &QAction::triggered);
    QAction palette(&window);
    KeymapFilter filter(&window, [&](const QString &name) -> QAction * {
        if (name == QLatin1String("lspclient_restart_server")) {
            return &restart;
        }
        return name == QLatin1String("open_kcommand_bar") ? &palette : nullptr;
    });
    auto *next = view->actionCollection()->action(QStringLiteral("edit_find_multicursor_next_occurrence"));
    auto *comment = view->actionCollection()->action(QStringLiteral("tools_toggle_comment"));
    QVERIFY(next);
    QVERIFY(comment);
    QSignalSpy nextSpy(next, &QAction::triggered);
    QSignalSpy commentSpy(comment, &QAction::triggered);
    QTest::keyClick(target, Qt::Key_J, Qt::ControlModifier);
    QCOMPARE(nextSpy.count(), 1);
    QTest::keyClick(target, Qt::Key_J, Qt::ControlModifier);
    QCOMPARE(nextSpy.count(), 2);
    QTest::keyClicks(target, QStringLiteral("Z"));
    QCOMPARE(doc->text(), QStringLiteral("Z Z"));
    QTest::keyClick(target, Qt::Key_Z, Qt::ControlModifier);
    QCOMPARE(doc->text(), QStringLiteral("alpha alpha"));
    QTest::keyClick(target, Qt::Key_8, Qt::ControlModifier);
    QCOMPARE(commentSpy.count(), 1);
    doc->setText(QStringLiteral("alpha alpha"));
    view->setCursorPosition({0, 0});
    QTest::keyClick(target, Qt::Key_7, Qt::ControlModifier);
    QCOMPARE(doc->text(), QStringLiteral("\"\"\"alpha alpha\"\"\""));
    QTest::keyClick(target, Qt::Key_7, Qt::ControlModifier);
    QCOMPARE(doc->text(), QStringLiteral("alpha alpha"));
    QTest::keyClick(target, Qt::Key_R, Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier);
    QCOMPARE(restartSpy.count(), 0);
    QVERIFY(doc->setHighlightingMode(QStringLiteral("TypeScript")));
    QCOMPARE(doc->highlightingMode(), QStringLiteral("TypeScript"));
    QTest::keyClick(target, Qt::Key_R, Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier);
    QCOMPARE(restartSpy.count(), 1);

    QSignalSpy paletteSpy(&palette, &QAction::triggered);
    QTest::keyClick(target, Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(paletteSpy.count(), 1);

    doc->setHighlightingMode(QStringLiteral("Python"));
    doc->setText(QStringLiteral("a\nb\nc"));
    view->setCursorPosition({1, 0});
    QTest::keyClick(target, Qt::Key_Down, Qt::ShiftModifier | Qt::AltModifier);
    QCOMPARE(doc->text(), QStringLiteral("a\nb\nb\nc"));
    QCOMPARE(view->cursorPosition().line(), 2);
    QTest::keyClick(target, Qt::Key_Z, Qt::ControlModifier);
    QCOMPARE(doc->text(), QStringLiteral("a\nb\nc"));
    view->setCursorPosition({1, 0});
    QTest::keyClick(target, Qt::Key_Up, Qt::ShiftModifier | Qt::AltModifier);
    QCOMPARE(doc->text(), QStringLiteral("a\nb\nb\nc"));
    QTest::keyClick(target, Qt::Key_Z, Qt::ControlModifier);
    QTest::keyClick(target, Qt::Key_Down, Qt::AltModifier);
    QCOMPARE(doc->text(), QStringLiteral("a\nc\nb"));
    QTest::keyClick(target, Qt::Key_Up, Qt::AltModifier);
    QCOMPARE(doc->text(), QStringLiteral("a\nb\nc"));
    QTest::keyClick(target, Qt::Key_K, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(doc->text(), QStringLiteral("a\nc"));
    QTest::keyClick(target, Qt::Key_BracketRight, Qt::ControlModifier);
    QVERIFY(doc->line(0).startsWith(QLatin1Char(' ')) || doc->line(1).startsWith(QLatin1Char(' ')));
    QTest::keyClick(target, Qt::Key_BracketLeft, Qt::ControlModifier);
    QCOMPARE(doc->text(), QStringLiteral("a\nc"));
    view->setCursorPosition({0, 0});
    QTest::keyClick(target, Qt::Key_L, Qt::ControlModifier);
    QCOMPARE(view->selectionText(), QStringLiteral("a\n"));
    QTest::keyClick(target, Qt::Key_L, Qt::ControlModifier);
    QCOMPARE(view->selectionText(), QStringLiteral("a\nc"));
    view->removeSelection();
    view->setCursorPosition({0, 0});
    QTest::keyClick(target, Qt::Key_Return, Qt::ControlModifier);
    QCOMPARE(doc->text(), QStringLiteral("a\n\nc"));
    QCOMPARE(view->cursorPosition().line(), 1);
    QTest::keyClick(target, Qt::Key_Return, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(doc->text(), QStringLiteral("a\n\n\nc"));
    QCOMPARE(view->cursorPosition().line(), 1);
    window.guiFactory()->removeClient(view);
}

void TestKeymap::terminalCopiesOnlyWithSelection()
{
    QWidget window;
    auto *terminal = new Konsole::TerminalDisplay(&window);
    terminal->setFocusPolicy(Qt::StrongFocus);
    auto *copy = new QAction(terminal);
    copy->setObjectName(QStringLiteral("edit_copy"));
    copy->setEnabled(false);
    terminal->addAction(copy);
    auto *paste = new QAction(terminal);
    paste->setObjectName(QStringLiteral("edit_paste"));
    terminal->addAction(paste);
    QSignalSpy copySpy(copy, &QAction::triggered);
    QSignalSpy pasteSpy(paste, &QAction::triggered);
    window.show();
    terminal->setFocus();
    KeymapFilter filter(&window);
    QKeyEvent overrideEvent(QEvent::ShortcutOverride, Qt::Key_C, Qt::ControlModifier);
    QCoreApplication::sendEvent(terminal, &overrideEvent);
    QVERIFY(overrideEvent.isAccepted());
    QTest::keyClick(terminal, Qt::Key_C, Qt::ControlModifier);
    QCOMPARE(copySpy.count(), 0);
    QCOMPARE(terminal->interrupts, 1);
    copy->setEnabled(true);
    QTest::keyClick(terminal, Qt::Key_C, Qt::ControlModifier);
    QCOMPARE(copySpy.count(), 1);
    QCOMPARE(terminal->interrupts, 1);
    QTest::keyClick(terminal, Qt::Key_V, Qt::ControlModifier);
    QCOMPARE(pasteSpy.count(), 1);
}

void TestKeymap::loadsPluginAndRestoresOptIn()
{
    const QString file = QCoreApplication::applicationDirPath() + QStringLiteral("/kf6/ktexteditor/katevscodekeybindings.so");
    const KPluginMetaData metadata(file);
    QVERIFY(metadata.isValid());
    QVERIFY(!metadata.isEnabledByDefault());
    const auto result = KPluginFactory::instantiatePlugin<KTextEditor::Plugin>(metadata, this);
    QVERIFY2(result.plugin, qPrintable(result.errorString));
    QVERIFY(qApp->property("kate-vscode-personal-keybindings").toBool());
    delete result.plugin;
    QVERIFY(!qApp->property("kate-vscode-personal-keybindings").toBool());
}

QTEST_MAIN(TestKeymap)
#include "test_keymap.moc"
