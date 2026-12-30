#include <KPluginFactory>
#include <KTextEditor/ConfigPage>
#include <KTextEditor/MainWindow>
#include <KTextEditor/Plugin>

#include <QPluginLoader>
#include <QTest>
#include <QWidget>

// Minimal widget subclass named "WelcomeView" to verify automatic replacement
class WelcomeView : public QWidget {
    Q_OBJECT
public:
    explicit WelcomeView(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        resize(800, 600);
    }
};

class WelcomePluginIntegrationTest : public QObject {
    Q_OBJECT
private Q_SLOTS:
    void loadsPluginAndReplacesWelcomeView()
    {
        QPluginLoader loader(QStringLiteral(PLUGIN_PATH));
        QVERIFY2(loader.load(), qPrintable(loader.errorString()));

        auto *factory = qobject_cast<KPluginFactory *>(loader.instance());
        QVERIFY(factory != nullptr);

        auto *plugin = factory->create<KTextEditor::Plugin>(nullptr, QVariantList{});
        QVERIFY(plugin != nullptr);

        // Verify ConfigPage exists
        QCOMPARE(plugin->configPages(), 1);
        QWidget cfgParent;
        KTextEditor::ConfigPage *page = plugin->configPage(0, &cfgParent);
        QVERIFY(page != nullptr);
        QVERIFY(page->fullName().contains(QStringLiteral("Zero Telemetry")));
        delete page;

        // Create a mock MainWindow & view
        KTextEditor::MainWindow mainWin(nullptr);
        QObject *viewObj = plugin->createView(&mainWin);
        QVERIFY(viewObj != nullptr);

        // Spawn a WelcomeView widget and show it: plugin's eventFilter should attach KateWelcomeDashboard
        WelcomeView wv;
        wv.show();
        QTest::qWait(80);

        QWidget *overlay = wv.findChild<QWidget *>(QStringLiteral("KateWelcomeDashboard"));
        QVERIFY2(overlay != nullptr, "Expected KateWelcomeDashboard overlay to replace WelcomeView");
        QVERIFY(overlay->isVisible());
        QCOMPARE(overlay->size(), wv.size());

        delete viewObj;
        QTest::qWait(30);
        delete plugin;
    }
};

QTEST_MAIN(WelcomePluginIntegrationTest)
#include "test_plugin.moc"
