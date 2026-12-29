#include "pdfbackend.h"
#include "pdfviewerwidget.h"

#include <KPluginFactory>
#include <KPluginMetaData>
#include <KTextEditor/Plugin>

#include <QFile>
#include <QTemporaryDir>
#include <QTest>
#include <memory>

namespace {

// Build a clean, valid 2-page PDF 1.4 file with real searchable text and an accurate xref table.
QByteArray buildSampleTwoPagePdf()
{
    QByteArray out = "%PDF-1.4\n";
    QList<int> offsets;

    auto addObj = [&](int num, const QByteArray &body) {
        offsets.append(out.size());
        out.append(QByteArray::number(num) + " 0 obj\n" + body + "\nendobj\n");
    };

    addObj(1, "<< /Type /Catalog /Pages 2 0 R >>");
    addObj(2, "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>");
    addObj(3, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >> >> /Contents 6 0 R >>");
    addObj(4, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >> >> /Contents 7 0 R >>");
    addObj(5, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");

    const QByteArray stream1 = "BT /F1 24 Tf 72 700 Td (Hello Kate PDF Viewer) Tj ET\n";
    addObj(6, "<< /Length " + QByteArray::number(stream1.size()) + " >>\nstream\n" + stream1 + "endstream");

    const QByteArray stream2 = "BT /F1 20 Tf 72 680 Td (Second page search target) Tj ET\n";
    addObj(7, "<< /Length " + QByteArray::number(stream2.size()) + " >>\nstream\n" + stream2 + "endstream");

    addObj(8, "<< /Title (Kate PDF Test Doc) /Author (Kate Tester) >>");

    const int xrefPos = out.size();
    out.append("xref\n0 " + QByteArray::number(offsets.size() + 1) + "\n");
    out.append("0000000000 65535 f \n");
    for (int off : offsets) {
        QByteArray num = QByteArray::number(off).rightJustified(10, '0');
        out.append(num + " 00000 n \n");
    }
    out.append("trailer\n<< /Size " + QByteArray::number(offsets.size() + 1) + " /Root 1 0 R /Info 8 0 R >>\n");
    out.append("startxref\n" + QByteArray::number(xrefPos) + "\n%%EOF\n");
    return out;
}

} // namespace

class TestPdfViewer : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void testParsePdfInfoOutput()
    {
        const QString sample = QStringLiteral(
            "Title:          Sample Paper\n"
            "Author:         Ada Lovelace\n"
            "Pages:          2\n"
            "Page    1 size: 612 x 792 pts (letter)\n"
            "Page    1 rot:  0\n"
            "Page    2 size: 612 x 792 pts (letter)\n"
            "Page    2 rot:  90\n");

        const PdfMetadata meta = PdfBackend::parsePdfInfoOutput(sample, QStringLiteral("/tmp/fake.pdf"));
        QVERIFY(meta.valid);
        QCOMPARE(meta.title, QStringLiteral("Sample Paper"));
        QCOMPARE(meta.author, QStringLiteral("Ada Lovelace"));
        QCOMPARE(meta.pageCount, 2);
        QCOMPARE(meta.pageSizesPts.size(), 2);
        QCOMPARE(meta.pageSizesPts.at(0), QSizeF(612.0, 792.0));
        // Page 2 has rot 90 so width and height swap
        QCOMPARE(meta.pageSizesPts.at(1), QSizeF(792.0, 612.0));
    }

    void testParseBBoxAndSearch()
    {
        const QByteArray xml =
            "<!DOCTYPE html><html><body><doc>"
            "<page width=\"612\" height=\"792\">"
            "<word xMin=\"72\" yMin=\"100\" xMax=\"120\" yMax=\"118\">Hello</word>"
            "<word xMin=\"126\" yMin=\"100\" xMax=\"170\" yMax=\"118\">World</word>"
            "</page>"
            "<page width=\"612\" height=\"792\">"
            "<word xMin=\"72\" yMin=\"120\" xMax=\"130\" yMax=\"138\">Search</word>"
            "<word xMin=\"136\" yMin=\"120\" xMax=\"190\" yMax=\"138\">Target</word>"
            "</page>"
            "</doc></body></html>";

        const QList<PdfPageText> pages = PdfBackend::parseBBoxXml(xml);
        QCOMPARE(pages.size(), 2);
        QCOMPARE(PdfBackend::pagePlainText(pages.at(0)), QStringLiteral("Hello World"));

        const auto matches = PdfBackend::searchMatches(pages, QStringLiteral("search target"));
        QCOMPARE(matches.size(), 1);
        QCOMPARE(matches.first().pageIndex, 1);
        QCOMPARE(matches.first().rectsPts.size(), 2);

        const QString sel = PdfBackend::selectedPlainText(pages.at(0), QRectF(70, 98, 55, 22));
        QCOMPARE(sel, QStringLiteral("Hello"));
    }

    void testRealPopplerRenderAndWidget()
    {
        QString missing;
        if (!PdfBackend::isAvailable(&missing)) {
            QSKIP(qPrintable(QStringLiteral("Skipping Poppler integration test: missing %1").arg(missing)));
        }

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString pdfPath = dir.filePath(QStringLiteral("sample.pdf"));
        {
            QFile f(pdfPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(buildSampleTwoPagePdf());
        }

        const PdfMetadata meta = PdfBackend::loadMetadata(pdfPath);
        QVERIFY2(meta.valid, qPrintable(meta.error));
        QCOMPARE(meta.pageCount, 2);
        QCOMPARE(meta.title, QStringLiteral("Kate PDF Test Doc"));
        QCOMPARE(meta.author, QStringLiteral("Kate Tester"));

        QString renderErr;
        const QImage img = PdfBackend::renderPage(pdfPath, 0, 96.0, 0, false, &renderErr);
        QVERIFY2(!img.isNull(), qPrintable(renderErr));
        QVERIFY(img.width() > 500 && img.height() > 700);

        const QImage darkImg = PdfBackend::renderPage(pdfPath, 0, 72.0, 90, true, &renderErr);
        QVERIFY2(!darkImg.isNull(), qPrintable(renderErr));
        // 90 deg rotation swaps portrait -> landscape
        QVERIFY(darkImg.width() > darkImg.height());
        // Corner pixel should be dark-slate instead of pure white
        QVERIFY(darkImg.pixelColor(5, 5).lightness() < 60);

        const auto boxes = PdfBackend::extractWordBoxes(pdfPath);
        QCOMPARE(boxes.size(), 2);
        const auto m = PdfBackend::searchMatches(boxes, QStringLiteral("target"));
        QCOMPARE(m.size(), 1);
        QCOMPARE(m.first().pageIndex, 1);

        // Exercise PdfViewerWidget end-to-end
        PdfViewerWidget widget(pdfPath);
        widget.resize(800, 600);
        widget.show();
        QVERIFY(QTest::qWaitFor([&]() { return widget.pageCount() == 2; }, 5000));
        QVERIFY(QTest::qWaitFor([&]() { return widget.currentPageText().contains(QStringLiteral("Kate")); }, 5000));

        widget.setSearchQuery(QStringLiteral("target"));
        QCOMPARE(widget.searchMatchCount(), 1);
        QCOMPARE(widget.currentPage(), 1);

        widget.rotateBy(90);
        QCOMPARE(widget.rotationDegrees(), 90);

        widget.setDarkMode(true);
        QVERIFY(widget.darkModeEnabled());

        widget.setZoom(1.5);
        QVERIFY(qAbs(widget.zoomFactor() - 1.5) < 0.01);
    }

    void testPluginLoad()
    {
        const KPluginMetaData md(QStringLiteral(PLUGIN_PATH));
        QVERIFY2(md.isValid(), qPrintable(QStringLiteral("Invalid metadata at %1").arg(QStringLiteral(PLUGIN_PATH))));
        auto res = KPluginFactory::loadFactory(md);
        QVERIFY2(res, qPrintable(res.errorString));
        std::unique_ptr<KTextEditor::Plugin> plugin(res.plugin->create<KTextEditor::Plugin>(nullptr));
        QVERIFY(plugin != nullptr);
    }
};

QTEST_MAIN(TestPdfViewer)
#include "test_pdf_viewer.moc"
