// Heavy drawings must stay pleasant to work on.
#include "harness.h"
#include "gifwriter.h"
#include "tween.h"

#include <QElapsedTimer>

class PerfTests : public GuiTest {
    Q_OBJECT
private slots:
    void heavyGlidesStayQuick()
    {
        Frame first;
        for (int i = 0; i < 1900; ++i) {
            geo::Poly trail;
            const QPointF at(40 + (i * 37) % 700, 40 + (i * 91) % 500);
            for (int k = 0; k <= 30; ++k)
                trail.append(at + QPointF(k * 2.5, 12 * std::sin(k / 4.0 + i)));
            first.append({geo::smoothStroke(trail, 50, 1), QColor::fromHsv(i % 360, 200, 160), 2});
        }
        Frame second;           // everything moved along, and some shapes rubbed out
        for (int i = 0; i < first.size(); ++i)
            if (i % 6)
                second.append(transformed(first[i], QTransform::fromTranslate(30, 0)));

        // Working out which shape becomes which is slow here; it must be done once, not for every picture.
        QElapsedTimer timer;
        timer.start();
        const Frame start = between(first, second, 0.1);
        const qint64 once = timer.restart();
        for (int i = 2; i <= 6; ++i)
            between(first, second, i / 10.0);
        const qint64 later = timer.elapsed() / 5;
        qInfo("first in-between %lld ms, then %lld ms each", once, later);
        QVERIFY2(later * 2 < once, "every in-between picture pairs the shapes again");
        QVERIFY(sameFrame(between(first, second, 0.1), start));
        // A drawing that has changed is looked at afresh.
        Frame changed = first;
        changed[1].color = QColor(255, 0, 255);
        QVERIFY(!sameFrame(between(changed, second, 0.1), start));
        QVERIFY(sameFrame(between(first, second, 0.1), start));

        // Onion skin on a glide: moving the pointer must not build the in-betweens again.
        doc->adopt(QVector<Frame>{first, second}, QSizeF(800, 600), Qt::white, 12);
        doc->setTween(0, 0, true, 0, 12);
        doc->setCurrent(1);
        canvas->setOnion({true, 1, 1});
        canvas->grab();
        timer.restart();
        for (int i = 0; i < 5; ++i)
            canvas->grab();
        const double again = timer.elapsed() / 5.0;
        qInfo("repaint with a glide in the onion skin: %.1f ms", again);
        QVERIFY2(again < 100, "onion skin of a glide is sluggish");
        canvas->setOnion({false, 1, 1});
    }

    void ditheringRunsOfColourMatchesPixelByPixel()
    {
        const QVector<QRgb> palette{qRgb(0, 0, 0), qRgb(255, 255, 255), qRgb(255, 0, 0)};
        QImage row(64, 4, QImage::Format_ARGB32);
        for (int y = 0; y < row.height(); ++y)
            for (int x = 0; x < row.width(); ++x)
                row.setPixel(x, y, x / 9 % 2 ? qRgb(120, 120, 120) : qRgb(200, 40 + x / 9, 40));
        ColorMatcher runs(palette, -1, true);
        const QByteArray all = runs.match(row);
        for (int y = 0; y < row.height(); ++y)
            for (int x = 0; x < row.width(); x += 4) {       // the pattern repeats every four pixels
                ColorMatcher alone(palette, -1, true);
                QCOMPARE(alone.match(row.copy(x, y / 4 * 4, 4, 4)).mid((y % 4) * 4, 1), all.mid(y * 64 + x, 1));
            }
    }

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
