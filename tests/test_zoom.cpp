// The view at its limits: zoom, pan and fit page at extreme values, sharpness and drawing accuracy at
// 1,000,000%, and what happens to the view when the window changes size.
#include "harness.h"

#include <QElapsedTimer>
#include <QSignalSpy>
#include <QWheelEvent>

class ZoomTests : public GuiTest {
    Q_OBJECT

    QPointF centre() const { return QPointF(canvas->width() / 2.0, canvas->height() / 2.0); }

    // Shows page point `p` in the middle of the canvas at the given zoom.
    void lookAt(QPointF p, double zoom)
    {
        const double k = zoom / canvas->zoom();
        if (std::abs(k - 1) < 1e-12) {
            canvas->zoomBy(zoom > 1 ? 0.5 : 2);
            lookAt(p, zoom);
            return;
        }
        const QPointF s = canvas->toScreen(p);
        canvas->zoomAt((centre() - s * k) / (1 - k), k);
    }

    void wheel(QPointF screen, int angle, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
    {
        QWheelEvent e(screen, canvas->mapToGlobal(screen), QPoint(), QPoint(0, angle), Qt::NoButton, modifiers,
                      Qt::NoScrollPhase, false);
        QApplication::sendEvent(canvas, &e);
    }

    // The point at `t` along the curve that starts at element `first` of a path, and the way across it.
    static QPointF onCurve(const QPainterPath &path, int first, double t, QPointF *across)
    {
        const QPointF a = path.elementAt(first), b = path.elementAt(first + 1), c = path.elementAt(first + 2),
                      d = path.elementAt(first + 3);
        const double u = 1 - t;
        const QPointF along = (b - a) * (3 * u * u) + (c - b) * (6 * u * t) + (d - c) * (3 * t * t);
        const double length = std::hypot(along.x(), along.y());
        *across = QPointF(-along.y(), along.x()) / length;
        return a * (u * u * u) + b * (3 * u * u * t) + c * (3 * u * t * t) + d * (t * t * t);
    }

    // How dark the canvas is at a place given in widget pixels: 0 paper .. 255 ink.
    static int ink(const QImage &image, QPointF screen)
    {
        return 255 - image.pixelColor((screen * image.devicePixelRatio()).toPoint()).lightness();
    }

private slots:
    // The edge of a filled curve and of a thin line are where the arithmetic says, to the pixel, however
    // far in the view is and wherever on the largest page it looks.
    void edgesAreExactAtAnyZoom()
    {
        doc->setPage(QSizeF(10000, 10000), Qt::white);
        for (QPointF middle : {QPointF(9000, 9000), QPointF(950, 750), QPointF(5000, 800)}) {
            Stroke blob;
            blob.path.addEllipse(middle, 900, 700);
            blob.fill = true;
            doc->strokes() = {blob};
            canvas->update();
            for (double zoom : {37.0, 1234.5, 10000.0}) {
                for (int first : {0, 3, 6, 9}) {
                    for (double t : {0.0371, 0.5, 0.83}) {
                        QPointF out;
                        const QPointF edge = onCurve(blob.path, first, t, &out);
                        lookAt(edge, zoom);
                        QVERIFY(QLineF(canvas->toScreen(edge), centre()).length() < 0.01);
                        const QImage image = canvas->grab().toImage();
                        // addEllipse goes round one way; find which side is inside from the middle.
                        const QPointF inward = QPointF::dotProduct(out, middle - edge) > 0 ? out : -out;
                        const QString where = QString("zoom %1 curve %2 t %3 at %4,%5")
                                                  .arg(zoom).arg(first).arg(t).arg(edge.x()).arg(edge.y());
                        QVERIFY2(ink(image, centre() + inward * 3) > 200, qPrintable(where));
                        QVERIFY2(ink(image, centre() - inward * 3) < 30, qPrintable(where));
                        QVERIFY2(ink(image, centre() + inward * 150) > 200, qPrintable(where));
                        QVERIFY2(ink(image, centre() - inward * 150) < 30, qPrintable(where));
                    }
                }
            }
        }
    }

    void thinLinesAreExactAtFullZoom()
    {
        doc->setPage(QSizeF(10000, 10000), Qt::white);
        Stroke curve;
        curve.path.moveTo(200, 9800);
        curve.path.cubicTo(3000, 2000, 7000, 12000, 9900, 9700);
        curve.width = 0.004;        // 40 pixels at full zoom
        Stroke straight;
        straight.path.moveTo(3, 7);
        straight.path.lineTo(9990, 9000);
        straight.width = 0.004;
        straight.cap = Qt::FlatCap;
        doc->strokes() = {curve, straight};
        // (The curve is only company here: one curve as long as the page is drawn some pixels off at this zoom,
        // a known limit of clipping very long curves, so its edges are not asserted.)
        const QPointF a(3, 7), b(9990, 9000);
        const QPointF along = (b - a) / std::hypot(b.x() - a.x(), b.y() - a.y());
        const QPointF across(-along.y(), along.x());
        for (double t : {0.0, 0.001, 0.4, 0.999, 1.0}) {
            lookAt(a + (b - a) * t, Canvas::MaxZoom);
            const QImage image = canvas->grab().toImage();
            const QString where = QString("line t %1").arg(t);
            const QPointF inside = centre() + along * (t == 0 ? 3 : t == 1 ? -3 : 0);
            for (double side : {-1.0, 1.0}) {
                QVERIFY2(ink(image, inside + across * side * 17) > 200, qPrintable(where));
                QVERIFY2(ink(image, inside + across * side * 23) < 30, qPrintable(where));
            }
            if (t == 0)         // a flat end stops dead
                QVERIFY2(ink(image, centre() - along * 3) < 30, qPrintable(where));
            if (t == 1)
                QVERIFY2(ink(image, centre() + along * 3) < 30, qPrintable(where));
        }
    }

    // Painting a busy drawing must not slow to a crawl when most of it is far outside the window.
    void fullZoomPaintsQuickly()
    {
#if QT_VERSION < QT_VERSION_CHECK(6, 5, 0)
        QSKIP("Known fault: this Qt takes many minutes to paint a busy drawing at full zoom.");
#endif
        doc->setPage(QSizeF(1920, 1080), Qt::white);
        Frame frame;
        for (int i = 0; i < 300; ++i) {
            Stroke s;
            const QPointF from(40 + i * 6, 100 + (i % 7) * 20);
            s.path.moveTo(from);
            for (int k = 1; k <= 12; ++k)
                s.path.cubicTo(from + QPointF(k * 20 - 15, 300 + 80 * std::sin(k + i)),
                               from + QPointF(k * 20 - 5, 500 - 80 * std::cos(k * 2 + i)),
                               from + QPointF(k * 20, 400 + (k % 2) * 300));
            s.width = 0.5 + i % 9;
            s.fill = i % 5 == 0;
            frame.append(s);
        }
        doc->strokes() = frame;
        qint64 worst = 0;
        for (double zoom : {1.0, 100.0, 10000.0}) {
            for (QPointF at : {QPointF(960, 540), QPointF(300, 437.123), QPointF(1700, 800)}) {
                lookAt(at, zoom);
                QElapsedTimer timer;
                timer.start();
                const QImage image = canvas->grab().toImage();
                worst = std::max(worst, timer.elapsed());
                QVERIFY(!image.isNull());
            }
        }
        qInfo() << "slowest repaint" << worst << "ms";
        QVERIFY2(worst < 10000, qPrintable(QString("%1 ms").arg(worst)));
    }

    void zoomKeepsThePointUnderThePointer()
    {
        doc->setPage(QSizeF(10000, 10000), Qt::white);
        canvas->fitPage();
        const QPointF spot(137.25, 211.5);
        // Far beyond both limits and back: the limits hold, and the page does not creep.
        const QPointF before = canvas->toDoc(spot);
        for (int i = 0; i < 300; ++i)
            wheel(spot, 120);
        QCOMPARE(canvas->zoom(), Canvas::MaxZoom);
        QVERIFY(QLineF(canvas->toScreen(before), spot).length() < 0.01);
        for (int i = 0; i < 600; ++i)
            wheel(spot, -120);
        QCOMPARE(canvas->zoom(), Canvas::MinZoom);
        QVERIFY(QLineF(canvas->toScreen(before), spot).length() < 0.01);
        // One enormous turn of the wheel (a flick on a touchpad) is still only the limit.
        wheel(spot, 2000000);
        QCOMPARE(canvas->zoom(), Canvas::MaxZoom);
        QVERIFY(QLineF(canvas->toScreen(before), spot).length() < 0.01);
        wheel(spot, -2000000);
        QCOMPARE(canvas->zoom(), Canvas::MinZoom);
        QVERIFY(QLineF(canvas->toScreen(before), spot).length() < 0.01);
        canvas->setZoom(0);
        QCOMPARE(canvas->zoom(), Canvas::MinZoom);
        canvas->setZoom(-5);
        QCOMPARE(canvas->zoom(), Canvas::MinZoom);
        canvas->setZoom(1);
        QCOMPARE(canvas->zoom(), 1.0);
        QVERIFY(!canvas->grab().isNull());
    }

    void fitPageShowsTheWholePage()
    {
        for (QSizeF page : {QSizeF(800, 600), QSizeF(1, 1), QSizeF(10000, 10000), QSizeF(10000, 1), QSizeF(1, 10000),
                            QSizeF(10000, 300)}) {
            doc->setPage(page, Qt::white);
            for (QSize size : {QSize(1180, 800), QSize(700, 560), QSize(1600, 600)}) {
                window->resize(size);
                QTest::qWait(60);
                canvas->fitPage();
                const QRectF shown(canvas->toScreen({0, 0}), page * canvas->zoom());
                const QString what = QString("page %1x%2 in canvas %3x%4: zoom %5")
                                         .arg(page.width()).arg(page.height())
                                         .arg(canvas->width()).arg(canvas->height()).arg(canvas->zoom());
                QVERIFY2(QRectF(canvas->rect()).adjusted(-0.01, -0.01, 0.01, 0.01).contains(shown), qPrintable(what));
                QVERIFY2(QLineF(shown.center(), centre()).length() < 0.01, qPrintable(what));
            }
        }
    }

    void resizingKeepsAFittedPageFitted()
    {
        doc->setPage(QSizeF(1920, 1080), Qt::white);
        canvas->fitPage();
        for (QSize size : {QSize(700, 560), QSize(1500, 900), QSize(900, 1000), QSize(1180, 800)}) {
            window->resize(size);
            QTest::qWait(60);
            const QRectF shown(canvas->toScreen({0, 0}), doc->page * canvas->zoom());
            QVERIFY(QRectF(canvas->rect()).contains(shown));
            QVERIFY(QLineF(shown.center(), centre()).length() < 0.01);
            // As big as it can be with the margin round it.
            QVERIFY(std::abs(std::max(shown.width() - canvas->width(), shown.height() - canvas->height()) + 40) < 0.01);
        }
    }

    void resizingLeavesYourOwnViewAlone()
    {
        // Moving the page sideways with Shift and the wheel is as much "your view" as dragging it.
        wheel(QPointF(100, 100), 240, Qt::ShiftModifier);
        const QPointF moved = canvas->toScreen({0, 0});
        const double zoom = canvas->zoom();
        window->resize(1000, 700);
        QTest::qWait(100);
        QCOMPARE(canvas->zoom(), zoom);
        QCOMPARE(canvas->toScreen({0, 0}), moved);

        canvas->fitPage();
        lookAt({400, 300}, Canvas::MaxZoom);
        const QPointF corner = canvas->toDoc({0, 0});
        window->resize(1180, 800);
        QTest::qWait(100);
        QCOMPARE(canvas->zoom(), Canvas::MaxZoom);
        QVERIFY(QLineF(canvas->toDoc({0, 0}), corner).length() < 1e-9);
    }

    // What the hand draws at 1,000,000% lands where the pointer was, to the pixel, in every corner of the page.
    void drawingIsExactAtFullZoom()
    {
        doc->setPage(QSizeF(10000, 10000), Qt::white);
        canvas->settings.width = 0.0004;        // 4 pixels at full zoom
        canvas->settings.shapeFill = false;
        // 0.025 page units is 250 pixels here: the corner of the page is in view, and all that is drawn is on it.
        for (QPointF middle : {QPointF(9999.975, 9999.975), QPointF(0.025, 0.025), QPointF(5000.123, 77.7)}) {
            doc->strokes().clear();
            lookAt(middle, Canvas::MaxZoom);
            const double px = canvas->pixel();
            const auto at = [&](double x, double y) { return canvas->toDoc(centre() + QPointF(x, y)); };

            canvas->setTool(Tool::Line);
            drag(canvas, {at(-200, -100), at(0, 0), at(150, 120)});
            QCOMPARE(doc->strokes().size(), 1);
            QPainterPath made = doc->strokes().last().path;
            QVERIFY(QLineF(made.elementAt(0), at(-200, -100)).length() < 0.01 * px);
            QVERIFY(QLineF(made.currentPosition(), at(150, 120)).length() < 0.01 * px);

            canvas->setTool(Tool::Rect);
            drag(canvas, {at(-180, 40), at(-100, 90), at(-60, 160)});
            QCOMPARE(doc->strokes().size(), 2);
            const QRectF box = doc->strokes().last().path.boundingRect();
            QVERIFY(QLineF(box.topLeft(), at(-180, 40)).length() < 0.01 * px);
            QVERIFY(QLineF(box.bottomRight(), at(-60, 160)).length() < 0.01 * px);

            canvas->setTool(Tool::Oval);
            drag(canvas, {at(60, -180), at(100, -100), at(220, -60)});
            QCOMPARE(doc->strokes().size(), 3);
            const QRectF round = doc->strokes().last().path.boundingRect();
            QVERIFY(QLineF(round.topLeft(), at(60, -180)).length() < 0.01 * px);
            QVERIFY(QLineF(round.bottomRight(), at(220, -60)).length() < 0.01 * px);

            canvas->setTool(Tool::Pencil);
            for (PencilMode mode : {PencilMode::AsDrawn, PencilMode::Smooth}) {
                canvas->settings.pencilMode = mode;
                geo::Poly hand;
                for (int i = 0; i <= 80; ++i)
                    hand.append(at(-240 + i * 6, 200 + 30 * std::sin(i / 9.0)));
                const int had = doc->strokes().size();
                drag(canvas, hand);
                QCOMPARE(doc->strokes().size(), had + 1);
                QTest::qWait(260);          // the line settles
                const geo::Poly drawn = geo::flatten(doc->strokes().last().path, 0.05 * px).first();
                double worst = 0;
                for (QPointF want : hand) {
                    double nearest = 1e300;
                    for (int k = 1; k < drawn.size(); ++k) {
                        const QPointF a = drawn[k - 1], d = drawn[k] - a;
                        const double len2 = QPointF::dotProduct(d, d);
                        const double t = len2 > 0 ? qBound(0.0, QPointF::dotProduct(want - a, d) / len2, 1.0) : 0;
                        nearest = std::min(nearest, QLineF(want, a + d * t).length());
                    }
                    worst = std::max(worst, nearest);
                }
                QVERIFY2(worst < (mode == PencilMode::AsDrawn ? 1.5 : 4.0) * px,
                         qPrintable(QString("%1 pixels off").arg(worst / px)));
            }

            // And the picture shows it there.
            QTest::qWait(260);
            const QImage image = canvas->grab().toImage();
            QVERIFY(ink(image, centre() + QPointF(-25, 10)) > 150);        // the middle of the straight line
            QVERIFY(ink(image, centre() + QPointF(-120, 40)) > 150);       // top edge of the rectangle
            QVERIFY(ink(image, centre() + QPointF(-120, 34)) < 30);
            QVERIFY(ink(image, centre() + QPointF(-120, 46)) < 30);
        }
    }

    // Dragging the page a very long way, at either limit, neither loses precision nor upsets painting.
    void panningFarAway()
    {
        canvas->setFocus();
        for (double zoom : {Canvas::MinZoom, Canvas::MaxZoom}) {
            canvas->fitPage();
            canvas->setZoom(zoom);
            const QPointF start = canvas->toScreen({400, 300});
            QTest::keyPress(canvas, Qt::Key_Space);
            // The pointer positions are given on the page, which itself moves: work in widget pixels.
            QPointF total;
            for (int i = 0; i < 40; ++i) {
                const QPointF from(200, 200), to(200 + 1e5, 200 - 7e4);
                mouse(canvas, QEvent::MouseButtonPress, canvas->toDoc(from));
                mouse(canvas, QEvent::MouseMove, canvas->toDoc(to));
                // (the move shifted the page, so the release is asked for where the pointer now is)
                mouse(canvas, QEvent::MouseButtonRelease, canvas->toDoc(to));
                total += to - from;
            }
            QTest::keyRelease(canvas, Qt::Key_Space);
            QVERIFY(QLineF(canvas->toScreen({400, 300}), start + total).length() < 0.5);
            QVERIFY(!canvas->grab().isNull());
            canvas->fitPage();
            QVERIFY(QRectF(canvas->rect()).contains(QRectF(canvas->toScreen({0, 0}), doc->page * canvas->zoom())));
        }
    }
};

DRIFT_TEST(ZoomTests)
#include "test_zoom.moc"
