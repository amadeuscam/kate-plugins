#include "diagnosticmodel.h"

#include <KPluginFactory>
#include <KPluginMetaData>
#include <KTextEditor/Cursor>
#include <KTextEditor/Document>
#include <KTextEditor/Editor>
#include <KTextEditor/InlineNoteProvider>
#include <KTextEditor/MainWindow>
#include <KTextEditor/Plugin>
#include <KTextEditor/Range>
#include <KTextEditor/View>

#include <QFile>
#include <QFrame>
#include <QLabel>
#include <QProcess>
#include <QScrollBar>
#include <QSortFilterProxyModel>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QTreeView>
#include <QtTest>

enum class DiagnosticSeverity { Error = 1, Warning = 2, Information = 3 };
Q_DECLARE_METATYPE(DiagnosticSeverity)

class Host : public QObject
{
    Q_OBJECT
public:
    QWidget *mainWidget = nullptr;
    QList<KTextEditor::View *> openViews;
    Q_INVOKABLE QWidget *window() { return mainWidget; }
    Q_INVOKABLE QList<KTextEditor::View *> views() { return openViews; }
};

static QStandardItem *addDiagnostic(QStandardItem *file, int line, DiagnosticSeverity severity, const QString &message)
{
    auto *item = new QStandardItem(message);
    item->setData(QVariant::fromValue(KTextEditor::Range(line, 0, line, 1)), Qt::UserRole + 2);
    item->setData(QVariant::fromValue(severity), Qt::UserRole + 3);
    file->appendRow(item);
    return item;
}

class PluginTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void modelMapping()
    {
        QStandardItemModel model;
        const QUrl url = QUrl::fromLocalFile(QStringLiteral("/tmp/ejemplo.rs"));
        auto *file = new QStandardItem(QStringLiteral("ejemplo.rs"));
        file->setData(url, Qt::UserRole);
        model.appendRow(file);
        auto *warning = addDiagnostic(file, 0, DiagnosticSeverity::Warning, QStringLiteral("un aviso"));
        warning->appendRow(new QStandardItem(QStringLiteral("detalle del aviso")));
        auto *error = addDiagnostic(file, 0, DiagnosticSeverity::Error, QStringLiteral("un error"));
        error->appendRow(new QStandardItem(QStringLiteral("detalle del error")));
        addDiagnostic(file, 1, DiagnosticSeverity::Information, QStringLiteral("informacion"));
        auto *disabled = addDiagnostic(file, 2, DiagnosticSeverity::Error, QStringLiteral("suprimido"));
        disabled->setEnabled(false);

        const auto diagnostics = readDiagnostics(&model, url);
        QCOMPARE(diagnostics.size(), 1);
        QCOMPARE(diagnostics[0].severity, 1);
        QCOMPARE(diagnostics[0].message, QStringLiteral("un error"));
        QCOMPARE(diagnostics[0].count, 2);
        QCOMPARE(diagnostics[0].details.size(), 2);
        QCOMPARE(diagnostics[0].details[0].message, QStringLiteral("un error\ndetalle del error"));
        QCOMPARE(diagnostics[0].details[1].message, QStringLiteral("un aviso\ndetalle del aviso"));
        QVERIFY(readDiagnostics(&model, QUrl::fromLocalFile(QStringLiteral("/tmp/otro.rs"))).isEmpty());
    }

    void blameInteroperability_data()
    {
        QTest::addColumn<bool>("blameFirst");
        QTest::addColumn<bool>("proportionalFont");
        QTest::newRow("blame-first") << true << false;
        QTest::newRow("diagnostics-first") << false << false;
        QTest::newRow("proportional-blame-first") << true << true;
        QTest::newRow("proportional-diagnostics-first") << false << true;
    }

    void blameInteroperability()
    {
#ifndef BLAME_PLUGIN_PATH
        QSKIP("Git Blame plugin build not available");
#else
        QStandardPaths::setTestModeEnabled(true);
        QFETCH(bool, blameFirst);
        QFETCH(bool, proportionalFont);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto git = [&](const QStringList &args) {
            QProcess process;
            process.setWorkingDirectory(dir.path());
            process.start(QStringLiteral("git"), args);
            return process.waitForFinished() && process.exitCode() == 0;
        };
        QVERIFY(git({QStringLiteral("init"), QStringLiteral("-q")}));
        QFile file(dir.filePath(QStringLiteral("test.rs")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("una\ndos\n"), 8);
        file.close();
        QVERIFY(git({QStringLiteral("add"), QStringLiteral("test.rs")}));
        QVERIFY(git({QStringLiteral("-c"), QStringLiteral("user.name=Autora Ejemplo"),
                     QStringLiteral("-c"), QStringLiteral("user.email=autora@example.invalid"),
                     QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("Cambio")}));

        QObject owner;
        auto *doc = KTextEditor::Editor::instance()->createDocument(&owner);
        QVERIFY(doc->openUrl(QUrl::fromLocalFile(file.fileName())));
        auto *view = doc->createView(nullptr);
        if (proportionalFont) {
            view->setConfigValue(QStringLiteral("font"), QFont(QStringLiteral("DejaVu Sans"), 14));
        }
        view->resize(1400, 600);
        view->show();

        QStandardItemModel model;
        auto *fileItem = new QStandardItem(QStringLiteral("test.rs"));
        fileItem->setData(doc->url(), Qt::UserRole);
        model.appendRow(fileItem);
        addDiagnostic(fileItem, 0, DiagnosticSeverity::Error, QStringLiteral("Diagnostico de prueba"));
        QWidget diagnosticsView;
        QTreeView tree(&diagnosticsView);
        tree.setModel(&model);
        Host host;
        QWidget mainWindow;
        host.mainWidget = &mainWindow;
        host.openViews = {view};
        KTextEditor::MainWindow window(&host);
        window.setProperty("diagnosticsView", QVariant::fromValue(static_cast<QObject *>(&diagnosticsView)));

        auto diagnostics = KPluginFactory::instantiatePlugin<KTextEditor::Plugin>(KPluginMetaData(QStringLiteral(PLUGIN_PATH)), &owner);
        auto blame = KPluginFactory::instantiatePlugin<KTextEditor::Plugin>(KPluginMetaData(QStringLiteral(BLAME_PLUGIN_PATH)), &owner);
        QVERIFY2(diagnostics.plugin, qPrintable(diagnostics.errorText));
        QVERIFY2(blame.plugin, qPrintable(blame.errorText));
        QObject *diagnosticsViewPlugin = nullptr;
        QObject *blameViewPlugin = nullptr;
        if (blameFirst) {
            blameViewPlugin = blame.plugin->createView(&window);
            diagnosticsViewPlugin = diagnostics.plugin->createView(&window);
        } else {
            diagnosticsViewPlugin = diagnostics.plugin->createView(&window);
            blameViewPlugin = blame.plugin->createView(&window);
        }
        QVERIFY(diagnosticsViewPlugin);
        QVERIFY(blameViewPlugin);
        auto *notes = diagnosticsViewPlugin->findChild<KTextEditor::InlineNoteProvider *>();
        auto *blameNotes = blameViewPlugin->findChild<KTextEditor::InlineNoteProvider *>();
        QVERIFY(notes);
        QVERIFY(blameNotes);
        QTRY_COMPARE_WITH_TIMEOUT(blameNotes->inlineNotes(0).size(), 1, 5000);
        const QVariantMap published = view->property("_kateLineBlameInline").toMap();
        QCOMPARE(published.value(QStringLiteral("line")).toInt(), 0);
        const QFontMetrics metrics(view->configValue(QStringLiteral("font")).value<QFont>());
        const int space = metrics.horizontalAdvance(QLatin1Char(' '));
        QVERIFY(space > 0);
        const int blameColumn = blameNotes->inlineNotes(0).first();
        const int diagnosticColumn = notes->inlineNotes(0).first();
        QVERIFY((diagnosticColumn - blameColumn) * space
                > metrics.horizontalAdvance(published.value(QStringLiteral("text")).toString()) + 8);

        const QPoint lineEnd = view->cursorToCoordinate(KTextEditor::Cursor(0, doc->lineLength(0)));
        const auto moveTo = [&](const QPoint &position) {
            QWidget *target = view->childAt(position);
            if (!target) {
                return false;
            }
            QTest::mouseMove(target, target->mapFrom(view, position));
            return true;
        };
        QVERIFY(moveTo(lineEnd + QPoint((blameColumn - doc->lineLength(0)) * space + 8, 5)));
        QTRY_VERIFY(view->findChild<QFrame *>(QStringLiteral("blameDetailsCard"))
                    && view->findChild<QFrame *>(QStringLiteral("blameDetailsCard"))->isVisible());
        int hoverX = -1;
        for (int x = lineEnd.x(); x < view->width() - 50; x += 4) {
            QVERIFY(moveTo(QPoint(x, lineEnd.y() + 5)));
            QTest::qWait(2);
            auto *card = view->findChild<QFrame *>(QStringLiteral("diagnosticDetailsCard"));
            if (card && card->isVisible()) {
                hoverX = x;
                break;
            }
        }
        const int expectedX = lineEnd.x() + (diagnosticColumn - doc->lineLength(0)) * space;
        QVERIFY(hoverX >= expectedX - 20 && hoverX <= expectedX + 30);
        QVERIFY2(view->findChild<QFrame *>(QStringLiteral("diagnosticDetailsCard"))
                     && view->findChild<QFrame *>(QStringLiteral("diagnosticDetailsCard"))->isVisible(),
                 qPrintable(QStringLiteral("line end %1, blame col %2, diagnostic col %3, space %4")
                                .arg(lineEnd.x()).arg(blameColumn).arg(diagnosticColumn).arg(space)));
        auto *details = view->findChild<QTextBrowser *>(QStringLiteral("diagnosticDetails"));
        QVERIFY(details && details->toPlainText().contains(QStringLiteral("Diagnostico de prueba")));
        auto *blameCard = view->findChild<QFrame *>(QStringLiteral("blameDetailsCard"));
        QTRY_VERIFY_WITH_TIMEOUT(!blameCard->isVisible(), 1500);
        for (int x = hoverX - 4; x > lineEnd.x() && !blameCard->isVisible(); x -= 4) {
            QVERIFY(moveTo(QPoint(x, lineEnd.y() + 5)));
            QTest::qWait(2);
        }
        QVERIFY(blameCard->isVisible());
        QVERIFY(!view->findChild<QFrame *>(QStringLiteral("diagnosticDetailsCard"))->isVisible());

        QVERIFY(view->setCursorPosition(KTextEditor::Cursor(1, 0)));
        QTRY_COMPARE(notes->inlineNotes(0).first(), doc->lineLength(0) + 2);
        QVERIFY(view->setCursorPosition(KTextEditor::Cursor(0, 0)));
        QTRY_COMPARE(notes->inlineNotes(0).first(), diagnosticColumn);

        // Copilot ghost text (single-line and multiline) must cleanly suppress both blame and diagnostics
        // on the covered lines, close hover cards, and restore exact non-overlapping positions afterward.
        addDiagnostic(fileItem, 1, DiagnosticSeverity::Warning, QStringLiteral("Aviso en linea 1"));
        QTRY_COMPARE_WITH_TIMEOUT(notes->inlineNotes(1).size(), 1, 2000);
        view->setProperty("_kateInlineHoverOwner", QStringLiteral("copilot"));
        view->setProperty("_kateCopilotGhostInline", QVariantMap{
            {QStringLiteral("line"), 0},
            {QStringLiteral("column"), doc->lineLength(0)},
            {QStringLiteral("endLine"), 0},
        });
        QVERIFY(blameNotes->inlineNotes(0).isEmpty());
        QVERIFY(view->property("_kateLineBlameInline").isNull());
        QVERIFY(notes->inlineNotes(0).isEmpty());
        QCOMPARE(notes->inlineNotes(1).size(), 1);
        QVERIFY(!blameCard->isVisible());

        // Multiline ghost preview covering lines 0..1 hides diagnostics on line 1 too.
        view->setProperty("_kateCopilotGhostInline", QVariantMap{
            {QStringLiteral("line"), 0},
            {QStringLiteral("column"), doc->lineLength(0)},
            {QStringLiteral("endLine"), 1},
        });
        QVERIFY(notes->inlineNotes(0).isEmpty());
        QVERIFY(notes->inlineNotes(1).isEmpty());

        // Clearing Copilot ghost text restores blame + non-overlapping diagnostics immediately.
        view->setProperty("_kateCopilotGhostInline", QVariant());
        QCOMPARE(blameNotes->inlineNotes(0).size(), 1);
        QCOMPARE(view->property("_kateLineBlameInline").toMap().value(QStringLiteral("line")).toInt(), 0);
        QCOMPARE(notes->inlineNotes(0).first(), diagnosticColumn);
        QCOMPARE(notes->inlineNotes(1).size(), 1);

        delete blameViewPlugin;
        QCOMPARE(notes->inlineNotes(0).first(), doc->lineLength(0) + 2);
        delete diagnosticsViewPlugin;
        delete view;
#endif
    }

    void loadsAndUpdates()
    {
        QStandardPaths::setTestModeEnabled(true);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile file(dir.filePath(QStringLiteral("test.rs")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("una\ndos\n"), 8);
        file.close();

        QObject owner;
        auto *doc = KTextEditor::Editor::instance()->createDocument(&owner);
        QVERIFY(doc);
        QVERIFY(doc->openUrl(QUrl::fromLocalFile(file.fileName())));
        auto *view = doc->createView(nullptr);
        QVERIFY(view);
        view->resize(1400, 600);
        view->show();

        QStandardItemModel model;
        auto *fileItem = new QStandardItem(QStringLiteral("test.rs"));
        fileItem->setData(doc->url(), Qt::UserRole);
        model.appendRow(fileItem);
        const QString longMessage = QStringLiteral("Error extenso ") + QStringLiteral("palabra ").repeated(600) + QStringLiteral("FINAL COMPLETO");
        auto *initial = addDiagnostic(fileItem, 0, DiagnosticSeverity::Error, longMessage);
        initial->appendRow(new QStandardItem(QStringLiteral("Detalle adicional <literal> & informacion")));
        addDiagnostic(fileItem, 0, DiagnosticSeverity::Warning, QStringLiteral("Segundo aviso"));
        QSortFilterProxyModel proxy;
        proxy.setSourceModel(&model);
        QWidget diagnosticsView;
        QTreeView tree(&diagnosticsView);
        tree.setModel(&proxy);

        Host host;
        QWidget mainWindow;
        host.mainWidget = &mainWindow;
        host.openViews = {view};
        KTextEditor::MainWindow window(&host);
        window.setProperty("diagnosticsView", QVariant::fromValue(static_cast<QObject *>(&diagnosticsView)));
        KPluginMetaData metadata(QStringLiteral(PLUGIN_PATH));
        auto result = KPluginFactory::instantiatePlugin<KTextEditor::Plugin>(metadata, &owner);
        QVERIFY2(result.plugin, qPrintable(result.errorText));
        QObject *pluginView = result.plugin->createView(&window);
        QVERIFY(pluginView);
        auto providers = pluginView->findChildren<KTextEditor::InlineNoteProvider *>();
        QCOMPARE(providers.size(), 1);
        auto *notes = providers.first();
        QCOMPARE(notes->inlineNotes(0).size(), 1);
        QVERIFY(notes->inlineNotes(1).isEmpty());

        const QPoint lineEnd = view->cursorToCoordinate(KTextEditor::Cursor(0, doc->lineLength(0)));
        QVERIFY(lineEnd.x() >= 0);
        const QImage rendered = view->grab().toImage();
        bool coloredBeyondOldLimit = false;
        const int sampleY = lineEnd.y() + 5;
        for (int x = lineEnd.x() + 650; x < lineEnd.x() + 750 && x < rendered.width(); ++x) {
            const QColor pixel = rendered.pixelColor(x, sampleY);
            if (pixel.red() > pixel.green() + 5 && pixel.red() > pixel.blue() + 5) {
                coloredBeyondOldLimit = true;
                break;
            }
        }
        QVERIFY(coloredBeyondOldLimit);

        QFrame *card = nullptr;
        const auto openCard = [&] {
            for (int offset = 8; offset < 200 && (!card || !card->isVisible()); offset += 8) {
                const QPoint position = lineEnd + QPoint(offset, 5);
                QWidget *target = view->childAt(position);
                if (!target) {
                    return false;
                }
                QTest::mouseMove(target, target->mapFrom(view, position));
                QTest::qWait(10);
                card = view->findChild<QFrame *>(QStringLiteral("diagnosticDetailsCard"));
            }
            return card && card->isVisible();
        };
        QVERIFY(openCard());
        auto *details = card->findChild<QTextBrowser *>(QStringLiteral("diagnosticDetails"));
        QVERIFY(details);
        const QString detailText = details->toPlainText();
        QVERIFY(detailText.contains(QStringLiteral("FINAL COMPLETO")));
        QVERIFY(detailText.contains(QStringLiteral("Detalle adicional <literal> & informacion")));
        QVERIFY(detailText.contains(QStringLiteral("Segundo aviso")));
        QTRY_VERIFY(details->verticalScrollBar()->maximum() > 0);
        QTest::qWait(1800);
        QVERIFY(card->isVisible());
        Q_EMIT model.dataChanged(initial->index(), initial->index());
        QTest::qWait(150);
        QVERIFY(card->isVisible());
        QTest::mouseMove(card, card->rect().center());
        QTest::qWait(400);
        QVERIFY(card->isVisible());
        const QPoint away(1200, 500);
        QWidget *awayTarget = view->childAt(away);
        QVERIFY(awayTarget);
        QTest::mouseMove(awayTarget, awayTarget->mapFrom(view, away));
        QTRY_VERIFY_WITH_TIMEOUT(!card->isVisible(), 1500);

        QVERIFY(openCard());
        initial->setText(QStringLiteral("error actualizado"));
        QTRY_VERIFY_WITH_TIMEOUT(!card->isVisible(), 1500);
        QTest::mouseMove(awayTarget, awayTarget->mapFrom(view, away));
        QVERIFY(openCard());
        QVERIFY(doc->insertText(KTextEditor::Cursor(0, 0), QStringLiteral("x")));
        QVERIFY(!card->isVisible());
        QVERIFY(notes->inlineNotes(0).isEmpty());
        QVERIFY(notes->inlineNotes(1).isEmpty());

        addDiagnostic(fileItem, 1, DiagnosticSeverity::Warning, QStringLiteral("aviso nuevo"));
        QTRY_COMPARE_WITH_TIMEOUT(notes->inlineNotes(1).size(), 1, 2000);
        fileItem->removeRows(0, fileItem->rowCount());
        addDiagnostic(fileItem, 1, DiagnosticSeverity::Error, QStringLiteral("error actualizado"));
        QTRY_COMPARE_WITH_TIMEOUT(notes->inlineNotes(1).size(), 1, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(notes->inlineNotes(0).isEmpty(), 2000);
        model.clear();
        QTRY_VERIFY_WITH_TIMEOUT(notes->inlineNotes(1).isEmpty(), 2000);
        delete pluginView;
        delete view;
    }
};

QTEST_MAIN(PluginTest)
#include "test_plugin.moc"
