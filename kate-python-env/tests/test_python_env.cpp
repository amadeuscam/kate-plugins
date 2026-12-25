#include "envdetector.h"

#include <QDir>
#include <QFile>
#include <QPluginLoader>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <QWidget>
#include <QtTest>
#ifdef HAVE_KF6_TERMINAL_INTERFACE
#include <KParts/ReadOnlyPart>
#include <KPluginFactory>
#include <KPluginMetaData>
#include <kde_terminal_interface.h>
#endif

class TestPythonEnv : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testParsePyvenvCfgUvAndVenv()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        const QString uvCfg = tmp.filePath(QStringLiteral("uv_pyvenv.cfg"));
        {
            QFile f(uvCfg);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write("home = /usr/bin\nimplementation = CPython\nuv = 0.6.12\nversion_info = 3.13.2\n");
        }
        QString ver, kind;
        QVERIFY(EnvDetector::parsePyvenvCfg(uvCfg, &ver, &kind));
        QCOMPARE(ver, QStringLiteral("3.13.2"));
        QCOMPARE(kind, QStringLiteral("uv"));

        const QString venvCfg = tmp.filePath(QStringLiteral("std_pyvenv.cfg"));
        {
            QFile f(venvCfg);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write("home = /usr/bin\nversion = 3.12.8\n");
        }
        QVERIFY(EnvDetector::parsePyvenvCfg(venvCfg, &ver, &kind));
        QCOMPARE(ver, QStringLiteral("3.12.8"));
        QCOMPARE(kind, QStringLiteral("venv"));
    }

    void testDiscoverProjectLocalVenv()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        const QString venvDir = tmp.filePath(QStringLiteral(".venv"));
        QVERIFY(QDir().mkpath(venvDir + QStringLiteral("/bin")));
        {
            QFile cfg(venvDir + QStringLiteral("/pyvenv.cfg"));
            QVERIFY(cfg.open(QIODevice::WriteOnly | QIODevice::Text));
            cfg.write("uv = 0.7.0\nversion_info = 3.13.5\n");
        }
        const QString fakePy = venvDir + QStringLiteral("/bin/python");
        {
            QFile py(fakePy);
            QVERIFY(py.open(QIODevice::WriteOnly));
            py.write("#!/bin/sh\n");
            QVERIFY(py.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        }
        {
            QFile act(venvDir + QStringLiteral("/bin/activate"));
            QVERIFY(act.open(QIODevice::WriteOnly));
            act.write("# activate\n");
        }

        const auto envs = EnvDetector::discoverEnvironments(tmp.path());
        QVERIFY(!envs.isEmpty());
        QCOMPARE(envs.first().isProjectLocal, true);
        QCOMPARE(envs.first().kind, QStringLiteral("uv"));
        QCOMPARE(envs.first().version, QStringLiteral("3.13.5"));
        QCOMPARE(envs.first().name, QStringLiteral(".venv"));
        QVERIFY(EnvDetector::activationCommand(envs.first()).startsWith(QStringLiteral("source '")));
    }

    void testRealKonsolePartDiscoveryAndSendInput()
    {
#ifdef HAVE_KF6_TERMINAL_INTERFACE
        auto res = KPluginFactory::loadFactory(KPluginMetaData(QStringLiteral("kf6/parts/konsolepart")));
        if (!res) {
            QSKIP("konsolepart not installed on this system");
        }
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        // Mirror Kate's real hierarchy: MainWindow -> ToolView -> KateConsole -> Konsole::Part
        QWidget fakeMainWindow;
        auto *fakeToolView = new QWidget(&fakeMainWindow);
        auto *fakeKateConsole = new QWidget(fakeToolView);
        auto *layout = new QVBoxLayout(fakeKateConsole);

        auto *part = res.plugin->create<KParts::ReadOnlyPart>(fakeKateConsole, fakeKateConsole);
        QVERIFY(part != nullptr);
        if (part->widget()) {
            layout->addWidget(part->widget());
        }
        fakeMainWindow.show();

        // Exact discovery logic used by kate-python-env & kate-file-explorer
        TerminalInterface *foundTi = nullptr;
        QWidget *foundHost = nullptr;
        for (QObject *obj : fakeMainWindow.findChildren<QObject *>()) {
            if (auto *ti = qobject_cast<TerminalInterface *>(obj)) {
                foundTi = ti;
                foundHost = qobject_cast<QWidget *>(obj->parent());
                break;
            }
        }
        QVERIFY2(foundTi != nullptr, "Must find TerminalInterface via mainWindow->findChildren()");
        QCOMPARE(foundHost, fakeKateConsole);

        foundTi->showShellInDir(tmp.path());
        QTRY_VERIFY_WITH_TIMEOUT(foundTi->terminalProcessId() > 0, 4000);
        QVERIFY(foundTi->foregroundProcessId() <= 0);

        const QString marker = tmp.filePath(QStringLiteral("activated.txt"));
        foundTi->sendInput(QStringLiteral(" echo ENV_ACTIVATED > '%1'\n").arg(marker));
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(marker), 4000);

        QFile mf(marker);
        QVERIFY(mf.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(mf.readAll()).trimmed(), QStringLiteral("ENV_ACTIVATED"));
#endif
    }

    void testPluginBinaryLoads()
    {
        QPluginLoader loader(QStringLiteral(PLUGIN_PATH));
        QVERIFY2(loader.metaData().value(QStringLiteral("MetaData")).isObject(), qPrintable(loader.errorString()));
        const auto kplugin = loader.metaData().value(QStringLiteral("MetaData")).toObject().value(QStringLiteral("KPlugin")).toObject();
        QCOMPARE(kplugin.value(QStringLiteral("Name")).toString(), QStringLiteral("Python Environment Selector"));
    }
};

QTEST_MAIN(TestPythonEnv)
#include "test_python_env.moc"
