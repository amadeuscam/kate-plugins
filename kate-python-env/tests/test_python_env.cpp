#include "envdetector.h"

#include <QDir>
#include <QFile>
#include <QPluginLoader>
#include <QTemporaryDir>
#include <QtTest>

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
