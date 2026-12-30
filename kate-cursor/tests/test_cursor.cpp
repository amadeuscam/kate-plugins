#include "cursoranimator.h"
#include "cursoroverlay.h"
#include "cursorsettings.h"

#include <KPluginFactory>
#include <KPluginMetaData>
#include <KTextEditor/ConfigPage>
#include <KTextEditor/Document>
#include <KTextEditor/Editor>
#include <KTextEditor/Plugin>
#include <KTextEditor/View>

#include <QImage>
#include <QStandardPaths>
#include <QTest>
#include <cmath>

class TestCursor : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
    }

    void testSettingsRoundTrip()
    {
        CursorSettings s;
        s.enabled = true;
        s.color = QColor(QStringLiteral("#4fc1ff"));
        s.blinkStyle = CursorBlinkStyle::Phase;
        s.shape = CursorShape::Underline;
        s.widthPx = 4;
        s.heightPercent = 85;
        s.blinkIntervalMs = 850;
        s.smoothGlide = true;
        s.glowEnabled = true;
        s.roundedCaps = false;
        s.hideWhenInactive = false;
        s.save();

        const CursorSettings loaded = CursorSettings::load();
        QCOMPARE(loaded, s);

        QCOMPARE(CursorSettings::blinkStyleFromId(CursorSettings::blinkStyleToId(CursorBlinkStyle::Blink)), CursorBlinkStyle::Blink);
        QCOMPARE(CursorSettings::blinkStyleFromId(CursorSettings::blinkStyleToId(CursorBlinkStyle::Smooth)), CursorBlinkStyle::Smooth);
        QCOMPARE(CursorSettings::blinkStyleFromId(CursorSettings::blinkStyleToId(CursorBlinkStyle::Phase)), CursorBlinkStyle::Phase);
        QCOMPARE(CursorSettings::blinkStyleFromId(CursorSettings::blinkStyleToId(CursorBlinkStyle::Expand)), CursorBlinkStyle::Expand);
        QCOMPARE(CursorSettings::blinkStyleFromId(CursorSettings::blinkStyleToId(CursorBlinkStyle::Solid)), CursorBlinkStyle::Solid);

        QCOMPARE(CursorSettings::shapeFromId(CursorSettings::shapeToId(CursorShape::Line)), CursorShape::Line);
        QCOMPARE(CursorSettings::shapeFromId(CursorSettings::shapeToId(CursorShape::Block)), CursorShape::Block);
        QCOMPARE(CursorSettings::shapeFromId(CursorSettings::shapeToId(CursorShape::Underline)), CursorShape::Underline);

        // Restore defaults so test config stays clean
        CursorSettings::defaults().save();
    }

    void testBlinkCurves()
    {
        const qint64 hold = CursorAnimator::kTypingHoldMs;
        const int period = 1000;

        // Typing hold keeps cursor solid for every style
        for (int i = 0; i <= static_cast<int>(CursorBlinkStyle::Solid); ++i) {
            const auto st = static_cast<CursorBlinkStyle>(i);
            const BlinkFrame f = CursorAnimator::evaluate(st, 100, period);
            QCOMPARE(f.opacity, 1.0);
            QCOMPARE(f.heightScale, 1.0);
        }

        // Solid never dims and requires no idle tick
        QCOMPARE(CursorAnimator::evaluate(CursorBlinkStyle::Solid, hold + 500, period).opacity, 1.0);
        QCOMPARE(CursorAnimator::recommendedTickMs(CursorBlinkStyle::Solid, period, false), 0);
        QCOMPARE(CursorAnimator::recommendedTickMs(CursorBlinkStyle::Solid, period, true), 16);

        // Classic Blink alternates cleanly
        QCOMPARE(CursorAnimator::evaluate(CursorBlinkStyle::Blink, hold + 100, period).opacity, 0.0);
        QCOMPARE(CursorAnimator::evaluate(CursorBlinkStyle::Blink, hold + 600, period).opacity, 1.0);

        // Smooth sine wave: 1.0 at 0, 0.0 at half period, ~0.5 at quarter period
        QVERIFY(std::abs(CursorAnimator::evaluate(CursorBlinkStyle::Smooth, hold, period).opacity - 1.0) < 0.01);
        QVERIFY(std::abs(CursorAnimator::evaluate(CursorBlinkStyle::Smooth, hold + 250, period).opacity - 0.5) < 0.02);
        QVERIFY(std::abs(CursorAnimator::evaluate(CursorBlinkStyle::Smooth, hold + 500, period).opacity - 0.0) < 0.01);

        // Phase: 1.0 on plateau, dips near 0.08 at midpoint
        QCOMPARE(CursorAnimator::evaluate(CursorBlinkStyle::Phase, hold + 50, period).opacity, 1.0);
        const qreal phaseMid = CursorAnimator::evaluate(CursorBlinkStyle::Phase, hold + 500, period).opacity;
        QVERIFY(phaseMid >= 0.05 && phaseMid <= 0.15);

        // Expand: shrinks heightScale smoothly at midpoint
        const BlinkFrame expStart = CursorAnimator::evaluate(CursorBlinkStyle::Expand, hold, period);
        const BlinkFrame expMid = CursorAnimator::evaluate(CursorBlinkStyle::Expand, hold + 500, period);
        QVERIFY(expStart.heightScale > 0.98);
        QVERIFY(expMid.heightScale < 0.20);
    }

    void testSmoothGlide()
    {
        QPointF cur(10.0, 20.0);
        const QPointF target(50.0, 20.0);

        QVERIFY(CursorAnimator::stepGlide(cur, target, 16.0));
        QVERIFY(cur.x() > 10.0 && cur.x() < 50.0);

        // Repeated steps converge and snap
        bool moving = true;
        for (int i = 0; i < 60 && moving; ++i) {
            moving = CursorAnimator::stepGlide(cur, target, 16.0);
        }
        QVERIFY(!moving);
        QCOMPARE(cur, target);

        // Large jump (>260px) snaps immediately
        QPointF farCur(0.0, 0.0);
        const QPointF farTarget(0.0, 500.0);
        QVERIFY(!CursorAnimator::stepGlide(farCur, farTarget, 16.0));
        QCOMPARE(farCur, farTarget);
    }

    void testOverlayOnRealView()
    {
        auto *editor = KTextEditor::Editor::instance();
        QVERIFY(editor != nullptr);

        std::unique_ptr<KTextEditor::Document> doc(editor->createDocument(nullptr));
        QVERIFY(doc != nullptr);
        doc->setText(QStringLiteral("alpha beta gamma\nsecond line here\nthird line\n"));

        std::unique_ptr<KTextEditor::View> view(doc->createView(nullptr));
        QVERIFY(view != nullptr);
        view->resize(640, 320);
        view->show();
        QVERIFY(QTest::qWaitForWindowExposed(view.get()));

        view->setCursorPosition(KTextEditor::Cursor(0, 6));
        QCoreApplication::processEvents();

        auto *overlay = new CursorOverlay(view.get());
        CursorSettings s = CursorSettings::defaults();
        s.enabled = true;
        s.color = QColor(QStringLiteral("#ff00ff"));
        s.widthPx = 3;
        s.blinkStyle = CursorBlinkStyle::Solid;
        s.hideWhenInactive = false;
        overlay->applySettings(s);
        QCoreApplication::processEvents();

        QVERIFY(overlay->estimatedLineHeight() >= 10);
        const QRect r = overlay->primaryCursorRect();
        QVERIFY(r.isValid());
        QCOMPARE(r.width(), 3);
        QVERIFY(r.height() >= 10);

        // Render overlay directly into an offscreen image and confirm magenta cursor pixels are painted
        QImage img(overlay->size(), QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        overlay->render(&img);

        int magentaPixels = 0;
        for (int y = std::max(0, r.top() - 2); y <= std::min(img.height() - 1, r.bottom() + 2); ++y) {
            for (int x = std::max(0, r.left() - 3); x <= std::min(img.width() - 1, r.right() + 3); ++x) {
                const QColor px = img.pixelColor(x, y);
                if (px.alpha() > 200 && px.red() > 230 && px.blue() > 230 && px.green() < 30) {
                    ++magentaPixels;
                }
            }
        }
        QVERIFY2(magentaPixels >= r.height(), qPrintable(QStringLiteral("Expected custom cursor pixels, found %1").arg(magentaPixels)));

        // Multi-cursor should render without crashing
        view->setCursorPositions({KTextEditor::Cursor(0, 6), KTextEditor::Cursor(1, 4)});
        QCoreApplication::processEvents();
        img.fill(Qt::transparent);
        overlay->render(&img);

        // Custom height percentage should scale cursor height proportionally
        s.heightPercent = 70;
        overlay->applySettings(s);
        const int shortH = overlay->primaryCursorRect().height();
        s.heightPercent = 130;
        overlay->applySettings(s);
        const int tallH = overlay->primaryCursorRect().height();
        QVERIFY2(shortH < r.height() && tallH > r.height(),
                 qPrintable(QStringLiteral("Expected shortH (%1) < default (%2) < tallH (%3)").arg(shortH).arg(r.height()).arg(tallH)));
    }

    void testPluginLoadAndConfigPage()
    {
        const KPluginMetaData md(QStringLiteral(PLUGIN_PATH));
        QVERIFY2(md.isValid(), qPrintable(QStringLiteral("Invalid metadata at %1").arg(QStringLiteral(PLUGIN_PATH))));

        auto res = KPluginFactory::loadFactory(md);
        QVERIFY2(res, qPrintable(res.errorString));

        std::unique_ptr<KTextEditor::Plugin> plugin(res.plugin->create<KTextEditor::Plugin>(nullptr));
        QVERIFY(plugin != nullptr);
        QCOMPARE(plugin->configPages(), 1);

        std::unique_ptr<KTextEditor::ConfigPage> page(plugin->configPage(0, nullptr));
        QVERIFY(page != nullptr);
        QCOMPARE(page->name(), QStringLiteral("Custom Cursor"));
        page->defaults();
        page->reset();
    }
};

QTEST_MAIN(TestCursor)
#include "test_cursor.moc"
