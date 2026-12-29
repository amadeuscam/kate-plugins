#include <KPluginFactory>
#include <KPluginMetaData>
#include <KTextEditor/Cursor>
#include <KTextEditor/Document>
#include <KTextEditor/Editor>
#include <KTextEditor/InlineNoteProvider>
#include <KTextEditor/MainWindow>
#include <KTextEditor/Plugin>
#include <KTextEditor/View>

#include <QFile>
#include <QFrame>
#include <QIcon>
#include <QLabel>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

class Host : public QObject
{
    Q_OBJECT
public:
    QList<KTextEditor::View *> openViews;
    Q_INVOKABLE QList<KTextEditor::View *> views() { return openViews; }
};

class PluginTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void installedDiscovery()
    {
        if (!qEnvironmentVariableIsSet("CHECK_INSTALLED_PLUGIN")) {
            QSKIP("Installed plugin discovery not requested");
        }
        const auto plugins = KPluginMetaData::findPlugins(QStringLiteral("kf6/ktexteditor"));
        bool found = false;
        for (const auto &plugin : plugins) {
            if (QFileInfo(plugin.fileName()).fileName() == QStringLiteral("katelineblameplugin.so")) {
                found = true;
                break;
            }
        }
        QVERIFY(found);
    }

    void loadsAndUpdates()
    {
        QStandardPaths::setTestModeEnabled(true);
        QIcon::setThemeName(QStringLiteral("breeze"));
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        auto run = [&](const QStringList &args) {
            QProcess process;
            process.setWorkingDirectory(dir.path());
            process.start(QStringLiteral("git"), args);
            return process.waitForFinished() && process.exitCode() == 0;
        };
        QVERIFY(run({QStringLiteral("init"), QStringLiteral("-q")}));
        QFile file(dir.filePath(QStringLiteral("sample.txt")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("one\ntwo\n"), 8);
        file.close();
        QVERIFY(run({QStringLiteral("add"), QStringLiteral("sample.txt")}));
        const QString authorName = QStringLiteral("Example Author with a fairly long name to verify that line wrapping adjusts properly");
        const QString authorEmail = QStringLiteral("long.email.address.to.verify.that.it.does.not.get.clipped.or.truncated@example.invalid");
        QVERIFY(run({QStringLiteral("-c"), QStringLiteral("user.name=") + authorName,
                     QStringLiteral("-c"), QStringLiteral("user.email=") + authorEmail,
                     QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("Test commit")}));

        QObject owner;
        auto *doc = KTextEditor::Editor::instance()->createDocument(&owner);
        QVERIFY(doc);
        QVERIFY(doc->openUrl(QUrl::fromLocalFile(file.fileName())));
        auto *view = doc->createView(nullptr);
        QVERIFY(view);
        view->resize(900, 400);
        view->show();

        KPluginMetaData metadata(QStringLiteral(PLUGIN_PATH));
        QVERIFY(metadata.isValid());
        auto result = KPluginFactory::instantiatePlugin<KTextEditor::Plugin>(metadata, &owner);
        QVERIFY2(result.plugin, qPrintable(result.errorText));
        Host host;
        host.openViews = {view};
        KTextEditor::MainWindow window(&host);
        QObject *pluginView = result.plugin->createView(&window);
        QVERIFY(pluginView);
        auto providers = pluginView->findChildren<KTextEditor::InlineNoteProvider *>();
        QCOMPARE(providers.size(), 1);
        auto *provider = providers.first();
        QTRY_COMPARE_WITH_TIMEOUT(provider->inlineNotes(0).size(), 1, 5000);
        QVERIFY(provider->inlineNotes(1).isEmpty());
        const QPoint clickPosition = view->cursorToCoordinate(KTextEditor::Cursor(1, 0)) + QPoint(2, 5);
        QWidget *clickTarget = view->childAt(clickPosition);
        QVERIFY(clickTarget);
        QTest::mouseClick(clickTarget, Qt::LeftButton, Qt::NoModifier, clickTarget->mapFrom(view, clickPosition));
        QCOMPARE(view->cursorPosition().line(), 1);
        QVERIFY(provider->inlineNotes(0).isEmpty());
        QCOMPARE(provider->inlineNotes(1).size(), 1);
        const QPoint lineEnd = view->cursorToCoordinate(KTextEditor::Cursor(1, doc->lineLength(1)));
        QVERIFY(lineEnd.x() >= 0);
        QFrame *card = nullptr;
        for (int offset = 8; offset < 200 && (!card || !card->isVisible()); offset += 8) {
            const QPoint position = lineEnd + QPoint(offset, 5);
            QWidget *target = view->childAt(position);
            QVERIFY(target);
            QTest::mouseMove(target, target->mapFrom(view, position));
            QTest::qWait(10);
            card = view->findChild<QFrame *>(QStringLiteral("blameDetailsCard"));
        }
        QVERIFY(card);
        QVERIFY(card->isVisible());
        QCOMPARE(card->findChild<QLabel *>(QStringLiteral("blameSummary"))->text(), QStringLiteral("Test commit"));
        auto *author = card->findChild<QLabel *>(QStringLiteral("blameAuthor"));
        auto *email = card->findChild<QLabel *>(QStringLiteral("blameEmail"));
        auto *avatar = card->findChild<QLabel *>(QStringLiteral("blameAvatar"));
        QVERIFY(author);
        QVERIFY(email);
        QVERIFY(avatar);
        QCOMPARE(author->text(), authorName);
        QCOMPARE(email->text(), authorEmail);
        QVERIFY(!avatar->pixmap().isNull());
        QTRY_VERIFY(author->height() >= author->heightForWidth(author->width()));
        QTRY_VERIFY(email->height() >= email->heightForWidth(email->width()));
        QVERIFY(author->height() > author->fontMetrics().height());
        QVERIFY(email->height() > email->fontMetrics().height());
        QVERIFY(card->rect().contains(QRect(author->mapTo(card, QPoint()), author->size())));
        QVERIFY(card->rect().contains(QRect(email->mapTo(card, QPoint()), email->size())));
        QVERIFY(author->mapTo(card, QPoint(0, author->height())).y() <= email->mapTo(card, QPoint()).y());
        if (QIcon::hasThemeIcon(QStringLiteral("git")) || QIcon::hasThemeIcon(QStringLiteral("preferences-git"))) {
            auto *gitIcon = card->findChild<QLabel *>(QStringLiteral("blameGitIcon"));
            QVERIFY(gitIcon && gitIcon->isVisible());
            QVERIFY(!gitIcon->pixmap().isNull());
        }
        QCOMPARE(card->findChild<QLabel *>(QStringLiteral("blameHash"))->text().size(), 40);
        QTest::qWait(2200);
        QVERIFY(card->isVisible());
        QTest::mouseMove(card, card->rect().center());
        QTest::qWait(400);
        QVERIFY(card->isVisible());
        const QPoint away = view->cursorToCoordinate(KTextEditor::Cursor(0, 0)) + QPoint(2, 5);
        QWidget *awayTarget = view->childAt(away);
        QVERIFY(awayTarget);
        QTest::mouseMove(awayTarget, awayTarget->mapFrom(view, away));
        QTRY_VERIFY_WITH_TIMEOUT(!card->isVisible(), 1500);

        // Copilot ghost text on the cursor line must suppress blame and clear its published state.
        view->setProperty("_kateCopilotGhostInline", QVariantMap{
            {QStringLiteral("line"), 1},
            {QStringLiteral("column"), doc->lineLength(1)},
            {QStringLiteral("endLine"), 1},
        });
        QVERIFY(provider->inlineNotes(1).isEmpty());
        QVERIFY(view->property("_kateLineBlameInline").isNull());
        view->setProperty("_kateCopilotGhostInline", QVariant());
        QCOMPARE(provider->inlineNotes(1).size(), 1);
        QCOMPARE(view->property("_kateLineBlameInline").toMap().value(QStringLiteral("line")).toInt(), 1);

        QVERIFY(doc->insertText(KTextEditor::Cursor(1, 0), QStringLiteral("added\n")));
        QVERIFY(provider->inlineNotes(0).isEmpty());
        QVERIFY(view->setCursorPosition(KTextEditor::Cursor(2, 0)));
        QTRY_COMPARE_WITH_TIMEOUT(provider->inlineNotes(2).size(), 1, 5000);
        QVERIFY(provider->inlineNotes(1).isEmpty());
        delete pluginView;
        delete view;
    }
};

QTEST_MAIN(PluginTest)
#include "test_plugin.moc"
