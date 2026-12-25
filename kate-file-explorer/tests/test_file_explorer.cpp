#include "explorermodel.h"
#include "fileops.h"
#include "gitstatus.h"

#include <KPluginFactory>
#include <KTextEditor/ConfigPage>
#include <KTextEditor/Plugin>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QMimeData>
#include <QPalette>
#include <QPluginLoader>
#include <QTemporaryDir>
#include <QtTest>
#include <memory>

class TestFileExplorer : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testCreateFileAndFolderNested()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        QString err;
        const QString created = FileOps::createFile(tmp.path(), QStringLiteral("src/utils/helper.py"), &err);
        QVERIFY2(!created.isEmpty(), qPrintable(err));
        QVERIFY(QFileInfo(created).isFile());

        const QString dirCreated = FileOps::createFolder(tmp.path(), QStringLiteral("a/b/c"), &err);
        QVERIFY2(!dirCreated.isEmpty(), qPrintable(err));
        QVERIFY(QFileInfo(dirCreated).isDir());

        // Reject traversal
        QVERIFY(FileOps::createFile(tmp.path(), QStringLiteral("../escape.txt"), &err).isEmpty());
        // Reject duplicate
        QVERIFY(FileOps::createFile(tmp.path(), QStringLiteral("src/utils/helper.py"), &err).isEmpty());
    }

    void testRenameDuplicateCopyMove()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        QString err;
        const QString f1 = FileOps::createFile(tmp.path(), QStringLiteral("alpha.txt"), &err);
        QVERIFY(!f1.isEmpty());
        {
            QFile f(f1);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("hello explorer");
        }

        // Duplicate twice -> "alpha copy.txt" and "alpha copy 2.txt"
        const QString dup1 = FileOps::duplicateEntry(f1, &err);
        QVERIFY2(dup1.endsWith(QStringLiteral("/alpha copy.txt")), qPrintable(dup1 + " " + err));
        const QString dup2 = FileOps::duplicateEntry(f1, &err);
        QVERIFY2(dup2.endsWith(QStringLiteral("/alpha copy 2.txt")), qPrintable(dup2 + " " + err));

        // Rename
        const QString renamed = FileOps::renamePath(dup2, QStringLiteral("beta.txt"), &err);
        QVERIFY2(renamed.endsWith(QStringLiteral("/beta.txt")), qPrintable(err));
        QVERIFY(!QFileInfo::exists(dup2));
        QVERIFY(QFileInfo::exists(renamed));

        // Move into folder
        const QString subDir = FileOps::createFolder(tmp.path(), QStringLiteral("target"), &err);
        QVERIFY(!subDir.isEmpty());
        const QString moved = FileOps::moveEntry(renamed, subDir, &err);
        QVERIFY2(moved == QDir(subDir).filePath(QStringLiteral("beta.txt")), qPrintable(err));
        QVERIFY(!QFileInfo::exists(renamed));
        QVERIFY(QFileInfo::exists(moved));

        // Copy directory recursively & guard against copying/moving into self
        const QString copyDir = FileOps::createFolder(tmp.path(), QStringLiteral("dest"), &err);
        const QString copiedSub = FileOps::copyEntry(subDir, copyDir, &err);
        QVERIFY2(!copiedSub.isEmpty(), qPrintable(err));
        QVERIFY(QFileInfo::exists(QDir(copiedSub).filePath(QStringLiteral("beta.txt"))));

        // Moving into own parent is a no-op; moving into self or child is rejected
        QCOMPARE(FileOps::moveEntry(subDir, tmp.path(), &err), FileOps::normalizeCleanPath(subDir));
        QVERIFY(FileOps::moveEntry(subDir, subDir, &err).isEmpty());
        const QString nestedChild = FileOps::createFolder(subDir, QStringLiteral("child"), &err);
        QVERIFY(FileOps::moveEntry(subDir, nestedChild, &err).isEmpty());
        QVERIFY(FileOps::copyEntry(subDir, nestedChild, &err).isEmpty());

        // Delete permanently
        QVERIFY(FileOps::deleteEntriesPermanently({copyDir, dup1}, &err));
        QVERIFY(!QFileInfo::exists(copyDir));
        QVERIFY(!QFileInfo::exists(dup1));
    }

    void testClipboardMimeInterop()
    {
        const QStringList paths = {QStringLiteral("/tmp/file_a.py"), QStringLiteral("/tmp/dir_b")};

        std::unique_ptr<QMimeData> cutMime(FileOps::createClipboardMimeData(paths, true));
        QVERIFY(cutMime->hasFormat(QStringLiteral("application/x-kde-cutselection")));
        QCOMPARE(cutMime->data(QStringLiteral("application/x-kde-cutselection")), QByteArrayLiteral("1"));
        QVERIFY(cutMime->hasFormat(QStringLiteral("x-special/gnome-copied-files")));

        const auto [readCutPaths, isCut] = FileOps::readPathsFromMimeData(cutMime.get());
        QVERIFY(isCut);
        QCOMPARE(readCutPaths, paths);

        std::unique_ptr<QMimeData> copyMime(FileOps::createClipboardMimeData(paths, false));
        const auto [readCopyPaths, isCopyCut] = FileOps::readPathsFromMimeData(copyMime.get());
        QVERIFY(!isCopyCut);
        QCOMPARE(readCopyPaths, paths);
    }

    void testGitPorcelainParsing()
    {
        QByteArray raw;
        raw.append(" M src/main.cpp");
        raw.append('\0');
        raw.append("?? src/new_file.h");
        raw.append('\0');
        raw.append("A  README.md");
        raw.append('\0');
        raw.append("R  dst.py");
        raw.append('\0');
        raw.append("old.py");
        raw.append('\0');

        const auto map = GitStatusTracker::parsePorcelainZ(raw, QStringLiteral("/repo"));
        QCOMPARE(map.value(QStringLiteral("/repo/src/main.cpp")), GitStatusTracker::Status::Modified);
        QCOMPARE(map.value(QStringLiteral("/repo/src/new_file.h")), GitStatusTracker::Status::Untracked);
        QCOMPARE(map.value(QStringLiteral("/repo/README.md")), GitStatusTracker::Status::Added);
        QCOMPARE(map.value(QStringLiteral("/repo/dst.py")), GitStatusTracker::Status::Renamed);
        // Parent dir propagated
        QCOMPARE(map.value(QStringLiteral("/repo/src")), GitStatusTracker::Status::DirModified);
    }

    void testOpenDocumentHighlightRoles()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QString err;
        const QString f1 = FileOps::createFile(tmp.path(), QStringLiteral("open_a.py"), &err);
        const QString f2 = FileOps::createFile(tmp.path(), QStringLiteral("open_b.py"), &err);
        const QString f3 = FileOps::createFile(tmp.path(), QStringLiteral("closed_c.py"), &err);
        QVERIFY(!f1.isEmpty() && !f2.isEmpty() && !f3.isEmpty());

        ExplorerFileModel model;
        model.setExplorerRoot(tmp.path());
        model.setRootPath(tmp.path());
        model.setOpenDocuments({f1, f2}, f1);

        QVERIFY(model.isOpenDocument(f1));
        QVERIFY(model.isActiveDocument(f1));
        QVERIFY(model.isOpenDocument(f2));
        QVERIFY(!model.isActiveDocument(f2));
        QVERIFY(!model.isOpenDocument(f3));

        const QModelIndex idx1 = model.index(f1);
        const QModelIndex idx2 = model.index(f2);
        const QModelIndex idx3 = model.index(f3);
        QVERIFY(idx1.isValid() && idx2.isValid() && idx3.isValid());
        QCOMPARE(model.data(idx1, ExplorerFileModel::IsOpenDocumentRole).toBool(), true);
        QCOMPARE(model.data(idx1, ExplorerFileModel::IsActiveDocumentRole).toBool(), true);
        QCOMPARE(model.data(idx2, ExplorerFileModel::IsOpenDocumentRole).toBool(), true);
        QCOMPARE(model.data(idx2, ExplorerFileModel::IsActiveDocumentRole).toBool(), false);
        QCOMPARE(model.data(idx3, ExplorerFileModel::IsOpenDocumentRole).toBool(), false);

        // Closing f1 leaves f2 open and active
        model.setOpenDocuments({f2}, f2);
        QVERIFY(!model.isOpenDocument(f1));
        QVERIFY(model.isActiveDocument(f2));
    }

    void testGlowingTreeBranchLinesRender()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QString err;
        const QString nested = FileOps::createFile(tmp.path(), QStringLiteral("lang/tema2/active.py"), &err);
        QVERIFY2(!nested.isEmpty(), qPrintable(err));
        const QString dirLang = QDir(tmp.path()).filePath(QStringLiteral("lang"));
        const QString dirTema = QDir(tmp.path()).filePath(QStringLiteral("lang/tema2"));

        ExplorerFileModel model;
        ExplorerFilterProxy proxy;
        proxy.setSourceModel(&model);
        model.setExplorerRoot(tmp.path());
        proxy.setExplorerRoot(tmp.path());
        const QModelIndex rootSrc = model.setRootPath(tmp.path());

        ExplorerTreeView tree;
        QPalette darkPal = tree.palette();
        darkPal.setColor(QPalette::Base, QColor(QStringLiteral("#0f131a")));
        tree.setPalette(darkPal);
        tree.setModel(&proxy);
        tree.setExplorerModels(&model, &proxy);
        tree.setRootIndex(proxy.mapFromSource(rootSrc));
        tree.setIndentation(16);
        tree.resize(320, 240);
        tree.show();

        model.setOpenDocuments({nested}, nested);
        QVERIFY(model.hasOpenDescendant(dirLang));
        QVERIFY(model.hasActiveDescendant(dirLang));
        QVERIFY(model.hasActiveDescendant(dirTema));

        // Wait until QFileSystemModel populates nested dirs so rows are visible and expand them
        QTRY_VERIFY_WITH_TIMEOUT(proxy.mapFromSource(model.index(nested)).isValid(), 3000);
        tree.expand(proxy.mapFromSource(model.index(dirLang)));
        tree.expand(proxy.mapFromSource(model.index(dirTema)));
        QTest::qWait(80);

        QImage img(tree.viewport()->size(), QImage::Format_ARGB32);
        img.fill(QColor(QStringLiteral("#0f131a")));
        tree.viewport()->render(&img);

        // Verify bright #4fc1ff active branch pixels were painted on the active file's direct branch column,
        // and that the outer non-continuing ancestor column (x in [0..14]) has ZERO stray blue pixels on active.py's row!
        const QRect activeRect = tree.visualRect(proxy.mapFromSource(model.index(nested)));
        QVERIFY(activeRect.isValid());
        int glowPixels = 0;
        int strayOuterPixels = 0;
        const QColor expected(QStringLiteral("#4fc1ff"));
        for (int y = activeRect.top(); y <= activeRect.bottom() && y < img.height(); ++y) {
            for (int x = 0; x < activeRect.left() && x < img.width(); ++x) {
                const QColor c = img.pixelColor(x, y);
                const bool isBlue = (qAbs(c.red() - expected.red()) < 30 && qAbs(c.green() - expected.green()) < 30
                                     && qAbs(c.blue() - expected.blue()) < 30);
                if (isBlue) {
                    if (x < 16) {
                        ++strayOuterPixels;
                    } else {
                        ++glowPixels;
                    }
                }
            }
        }
        QVERIFY2(glowPixels > 5, qPrintable(QStringLiteral("Expected illuminated branch pixels, got %1").arg(glowPixels)));
        QCOMPARE(strayOuterPixels, 0);

        // Verify custom color setting actually renders custom pixels in the branch gutter
        ExplorerStyleSettings customStyle;
        customStyle.activeColor = QColor(QStringLiteral("#3fb950"));
        customStyle.branchLineWidth = 2.0;
        tree.setStyleSettings(customStyle);
        model.setOpenDocuments({nested}, nested);
        QTest::qWait(40);
        img.fill(QColor(QStringLiteral("#0f131a")));
        tree.viewport()->render(&img);
        int greenPixels = 0;
        const QColor expectedGreen(QStringLiteral("#3fb950"));
        for (int y = activeRect.top(); y <= activeRect.bottom() && y < img.height(); ++y) {
            for (int x = 16; x < activeRect.left() && x < img.width(); ++x) {
                const QColor c = img.pixelColor(x, y);
                if (qAbs(c.red() - expectedGreen.red()) < 30 && qAbs(c.green() - expectedGreen.green()) < 30
                    && qAbs(c.blue() - expectedGreen.blue()) < 30) {
                    ++greenPixels;
                }
            }
        }
        QVERIFY2(greenPixels > 5, qPrintable(QStringLiteral("Expected custom green branch pixels, got %1").arg(greenPixels)));

        // Verify disabling highlightBranchLines turns off illuminated branch lines cleanly
        customStyle.highlightBranchLines = false;
        tree.setStyleSettings(customStyle);
        QTest::qWait(40);
        img.fill(QColor(QStringLiteral("#0f131a")));
        tree.viewport()->render(&img);
        int disabledGreenPixels = 0;
        for (int y = activeRect.top(); y <= activeRect.bottom() && y < img.height(); ++y) {
            for (int x = 16; x < activeRect.left() && x < img.width(); ++x) {
                const QColor c = img.pixelColor(x, y);
                if (qAbs(c.red() - expectedGreen.red()) < 30 && qAbs(c.green() - expectedGreen.green()) < 30
                    && qAbs(c.blue() - expectedGreen.blue()) < 30) {
                    ++disabledGreenPixels;
                }
            }
        }
        QCOMPARE(disabledGreenPixels, 0);

        // Closing nested immediately clears ancestor flags
        model.setOpenDocuments({}, QString());
        QVERIFY(!model.hasOpenDescendant(dirLang));
        QVERIFY(!model.hasActiveDescendant(dirTema));
    }

    void testPluginBinaryLoads()
    {
        QPluginLoader loader(QStringLiteral(PLUGIN_PATH));
        QVERIFY2(loader.metaData().value(QStringLiteral("MetaData")).isObject(), qPrintable(loader.errorString()));
        const auto kplugin = loader.metaData().value(QStringLiteral("MetaData")).toObject().value(QStringLiteral("KPlugin")).toObject();
        QCOMPARE(kplugin.value(QStringLiteral("Name")).toString(), QStringLiteral("File Explorer (VS Code)"));

        // Actually instantiate the KTextEditor::Plugin and its KTextEditor::ConfigPage from the compiled .so
        QObject *rawFactory = loader.instance();
        QVERIFY2(rawFactory != nullptr, qPrintable(loader.errorString()));
        auto *factory = qobject_cast<KPluginFactory *>(rawFactory);
        QVERIFY(factory != nullptr);
        std::unique_ptr<KTextEditor::Plugin> plugin(factory->create<KTextEditor::Plugin>(nullptr, QVariantList()));
        QVERIFY(plugin != nullptr);
        QCOMPARE(plugin->configPages(), 1);

        std::unique_ptr<KTextEditor::ConfigPage> page(plugin->configPage(0, nullptr));
        QVERIFY(page != nullptr);
        QCOMPARE(page->name(), QStringLiteral("Explorador de archivos"));
        QVERIFY(!page->fullName().isEmpty());
        QSignalSpy changedSpy(page.get(), &KTextEditor::ConfigPage::changed);
        page->defaults();
        QVERIFY(changedSpy.count() >= 1);
        page->reset();
    }
};

QTEST_MAIN(TestFileExplorer)
#include "test_file_explorer.moc"
