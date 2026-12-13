/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include <KPluginFactory>
#include <KPluginMetaData>
#include <KTextEditor/Plugin>

#include <QCoreApplication>
#include <QtTest/QtTest>

class TestPluginLoad final : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void discoversAndInstantiatesPlugin();
};

void TestPluginLoad::discoversAndInstantiatesPlugin()
{
    const QList<KPluginMetaData> plugins = KPluginMetaData::findPlugins(QStringLiteral("kf6/ktexteditor"));
    bool foundSelf = false;
    bool foundSystem = false;

    for (const KPluginMetaData &meta : plugins) {
        if (meta.pluginId() == QStringLiteral("katemarkdownpreview")) {
            foundSelf = true;
            QVERIFY(!meta.name().isEmpty());
            const auto result = KPluginFactory::instantiatePlugin<KTextEditor::Plugin>(meta, this);
            QVERIFY2(result.plugin != nullptr, qPrintable(result.errorString));
            delete result.plugin;
        }
        if (meta.pluginId() == QStringLiteral("ktexteditorpreviewplugin")) {
            foundSystem = true;
        }
    }

    QVERIFY2(foundSelf, "katemarkdownpreview plugin not discovered in kf6/ktexteditor");
    QVERIFY2(foundSystem, "system kf6/ktexteditor plugins must still be discovered");
}

QTEST_MAIN(TestPluginLoad)
#include "test_pluginload.moc"
