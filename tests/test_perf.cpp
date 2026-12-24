// Heavy drawings must stay pleasant to work on.
#include "harness.h"

#include <QElapsedTimer>

class PerfTests : public GuiTest {
    Q_OBJECT
private slots:
    void heavyDrawingsRepaintQuickly()
    {
        // About what a busy imported cartoon frame holds: thousands of curvy lines and hundreds of fills.
        Frame frame;
        for (int i = 0; i < 2500; ++i) {
            geo::Poly trail;
            const QPointF at(40 + (i * 37) % 700, 40 + (i * 91) % 500);
            for (int k = 0; k <= 30; ++k)
                trail.append(at + QPointF(k * 2.5, 12 * std::sin(k / 4.0 + i)));
            frame.append({geo::smoothStroke(trail, 50, 1), QColor::fromHsv(i % 360, 200, 160), 2});
        }
        for (int i = 0; i < 400; ++i) {
            Stroke blob;
            blob.path.addEllipse(QPointF(60 + (i * 53) % 680, 60 + (i * 29) % 480), 18, 12);
            blob.fill = true;
            blob.color = QColor::fromHsv((i * 7) % 360, 120, 230);
            frame.append(blob);
        }
        doc->checkpoint();
        doc->strokes() = frame;
        doc->commit();
        QTest::qWait(50);

        // Moving the pointer, or drawing a new line, must not cost a full repaint each time.
        canvas->grab();
        canvas->setTool(Tool::Pencil);
        mouse(canvas, QEvent::MouseButtonPress, {100, 100});
        QElapsedTimer timer;
        timer.start();
        const int rounds = 10;
        for (int i = 1; i <= rounds; ++i) {
            mouse(canvas, QEvent::MouseMove, {100.0 + i * 8, 100.0 + i * 3});
            canvas->grab();
        }
        const double drawing = timer.elapsed() / double(rounds);
        mouse(canvas, QEvent::MouseButtonRelease, {200, 140});
        qInfo("each repaint while drawing on a heavy page: %.1f ms", drawing);
        QVERIFY2(drawing < 30, "drawing on a heavy page is sluggish");
        QCOMPARE(doc->strokes().size(), frame.size() + 1);

        // The saved picture must never go stale: what is on screen follows every change.
        const QColor before = pixelAt({400, 590});
        Stroke bar;
        bar.path.addRect(QRectF(380, 580, 40, 15));
        bar.fill = true;
        bar.color = QColor(255, 0, 255);
        doc->strokes().append(bar);          // a live edit, as tools make while dragging: no signal is sent
        QCOMPARE(pixelAt({400, 590}), QColor(255, 0, 255));
        doc->strokes().removeLast();
        QCOMPARE(pixelAt({400, 590}), before);
        doc->setLayerVisible(0, false);
        QCOMPARE(pixelAt({400, 300}), QColor(Qt::white));
        doc->setLayerVisible(0, true);
        canvas->zoomBy(2);
        canvas->grab();
        doc->setPage(doc->page, QColor(10, 20, 30));
        doc->strokes().resize(1);            // (an empty page would show its hint over this spot)
        QCOMPARE(pixelAt({400, 300}), QColor(10, 20, 30));
    }
};

DRIFT_TEST(PerfTests)
#include "test_perf.moc"
