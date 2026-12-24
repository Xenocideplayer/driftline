// The brush: the outline of a painted mark, and the tool that paints it.
#include "harness.h"

#include "brushstroke.h"

#include <QElapsedTimer>
#include <QPainter>
#include <QPointingDevice>
#include <QRandomGenerator>
#include <QSettings>
#include <QSignalSpy>
#include <QTabletEvent>
#include <QTemporaryDir>

namespace {

// Marks are described in screen pixels on a 640 x 480 view and scaled to the zoom being tested.
brush::Trail mark(const geo::Poly &screen, double width, double pixel, double endWidth = -1)
{
    const geo::Poly dense = geo::resample(screen, 2);
    brush::Trail trail;
    for (int i = 0; i < dense.size(); ++i) {
        const double t = double(i) / std::max(1, int(dense.size()) - 1);
        trail.append({dense[i] * pixel, (endWidth < 0 ? width : width + (endWidth - width) * t) * pixel});
    }
    return trail;
}

QImage blank()
{
    QImage image(640, 480, QImage::Format_Grayscale8);
    image.fill(Qt::white);
    return image;
}

QImage painted(const QPainterPath &path, double pixel)
{
    QImage image = blank();
    QPainter p(&image);
    p.scale(1 / pixel, 1 / pixel);
    p.fillPath(path, Qt::black);
    return image;
}

// What a round brush 'scale' times as wide would have touched, made the slow and obvious way.
QImage stamped(const brush::Trail &trail, double scale, double pixel, double extra = 0)
{
    QImage image = blank();
    QPainter p(&image);
    p.scale(1 / pixel, 1 / pixel);
    for (int i = 0; i + 1 < trail.size(); ++i) {
        const double width = std::min(trail[i].width, trail[i + 1].width) * scale + extra * pixel;
        if (width < pixel)
            continue;
        p.setPen(QPen(Qt::black, width, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(trail[i].pos, trail[i + 1].pos);
    }
    return image;
}

int inked(const QImage &image)
{
    int count = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            count += qGray(image.pixel(x, y)) < 128;
    return count;
}

// Pixels that are black in 'a' but not in 'b'.
int missing(const QImage &a, const QImage &b)
{
    int count = 0;
    for (int y = 0; y < a.height(); ++y)
        for (int x = 0; x < a.width(); ++x)
            count += qGray(a.pixel(x, y)) < 128 && qGray(b.pixel(x, y)) >= 128;
    return count;
}

int curves(const QPainterPath &path)
{
    int count = 0;
    for (int i = 1; i < path.elementCount(); ++i)
        count += path.elementAt(i).isLineTo() || path.elementAt(i).isCurveTo();
    return count;
}

geo::Poly zigzag()
{
    geo::Poly p;
    for (int k = 0; k < 12; ++k)
        p.append(QPointF(200 + k * 9, k % 2 ? 330 : 150));
    return p;
}

geo::Poly loop()      // comes in from the left, goes once round and leaves to the right, crossing itself
{
    geo::Poly p{{80, 380}};
    for (int a = 0; a <= 360; a += 4)
        p.append(QPointF(320 + 110 * std::sin(qDegreesToRadians(double(a))),
                         270 - 110 * std::cos(qDegreesToRadians(double(a))) ));
    p.append({560, 380});
    return p;
}

geo::Poly spiral(double from, double to, double turns)
{
    geo::Poly p;
    for (int i = 0; i <= 600; ++i) {
        const double t = i / 600.0, a = t * turns * 2 * M_PI, r = from + (to - from) * t;
        p.append(QPointF(320 + r * std::cos(a), 240 + r * std::sin(a)));
    }
    return p;
}

} // namespace

class BrushStrokeTests : public QObject {
    Q_OBJECT

    // The mark is solid (no holes or notches), does not spill, and every point painted over is inside it.
    // Sharp corners are rounded a little by the smoothing, so marks with corners are held to a slimmer core.
    static void checkSolid(const brush::Trail &trail, const QPainterPath &path, double pixel, bool corners = false)
    {
        QCOMPARE(path.fillRule(), Qt::WindingFill);
        const QImage image = painted(path, pixel);
        const int holes = missing(stamped(trail, corners ? 0.5 : 0.7, pixel, -2), image);
        const int spill = missing(image, stamped(trail, 1.0, pixel, 4));
        QVERIFY2(!holes && !spill, qPrintable(QString("%1 unpainted, %2 spilt").arg(holes).arg(spill)));
        if (corners)
            return;
        // Qt's own inside test is only exact at ordinary sizes, so ask it at screen scale.
        const QPainterPath onScreen = QTransform::fromScale(1 / pixel, 1 / pixel).map(path);
        for (const brush::Sample &s : trail)
            QVERIFY(onScreen.contains(s.pos / pixel));
    }

private slots:
    void straightMark()
    {
        const brush::Trail trail = mark({{100, 100}, {500, 100}}, 20, 1);
        const QPainterPath path = brush::outline(trail, 50, 1);
        checkSolid(trail, path, 1);
        const double expected = 400 * 20 + M_PI * 100;
        QVERIFY(std::abs(inked(painted(path, 1)) - expected) < expected * 0.02);
        const QRectF box = path.boundingRect();
        QVERIFY(std::abs(box.left() - 90) < 0.5 && std::abs(box.right() - 510) < 0.5);
        QVERIFY(std::abs(box.top() - 90) < 0.5 && std::abs(box.bottom() - 110) < 0.5);
        QVERIFY2(curves(path) <= 16, qPrintable(QString::number(curves(path))));
        QCOMPARE(geo::toChains(path).size(), 1);
    }

    void tightZigzag()
    {
        const brush::Trail trail = mark(zigzag(), 24, 1);
        const QPainterPath path = brush::outline(trail, 20, 1);
        checkSolid(trail, path, 1);
        QVERIFY2(curves(path) <= 160, qPrintable(QString::number(curves(path))));
    }

    void sharpCornerHasNoNotch()
    {
        const brush::Trail trail = mark({{120, 120}, {420, 140}, {150, 200}, {460, 330}}, 40, 1);
        const QPainterPath path = brush::outline(trail, 0, 1);
        checkSolid(trail, path, 1);
        QVERIFY2(curves(path) <= 40, qPrintable(QString::number(curves(path))));
    }

    void loopCrossingItself()
    {
        const brush::Trail trail = mark(loop(), 30, 1);
        const QPainterPath path = brush::outline(trail, 50, 1);
        checkSolid(trail, path, 1);
        QVERIFY(!path.contains(QPointF(320, 270)));          // the middle of the loop stays open
        QVERIFY2(curves(path) <= 48, qPrintable(QString::number(curves(path))));
    }

    void spiralWithRisingPressure()
    {
        const brush::Trail trail = mark(spiral(15, 150, 5), 4, 1, 36);
        const QPainterPath path = brush::outline(trail, 50, 1);
        checkSolid(trail, path, 1);
        QVERIFY2(curves(path) <= 120, qPrintable(QString::number(curves(path))));
        // Thin at the start, fat at the end.
        QVERIFY(!path.contains(trail.first().pos - QPointF(6, 0)));
        QVERIFY(path.contains(trail.last().pos + QPointF(15, 0)));
    }

    void scribblingInPlaceFillsSolid()
    {
        // Small circles with a fat brush: the inner side of the mark folds over itself all the way round.
        const brush::Trail trail = mark(spiral(6, 30, 6), 50, 1);
        const QPainterPath path = brush::outline(trail, 50, 1);
        checkSolid(trail, path, 1);
        QVERIFY(path.contains(QPointF(320, 240)));
    }

    void randomScribblesAreSolid()
    {
        QRandomGenerator random(7);
        for (int round = 0; round < 120; ++round) {
            geo::Poly p;
            for (int i = 0; i < 14; ++i)
                p.append(QPointF(120 + random.bounded(400), 100 + random.bounded(280)));
            const double width = 6 + random.bounded(50);
            const brush::Trail trail = mark(p, width, 1, round % 2 ? width / 4 : -1);
            checkSolid(trail, brush::outline(trail, 5 * (round % 4), 1), 1, true);
        }
    }

    void singleDot()
    {
        const QPainterPath path = brush::outline({{QPointF(200, 150), 30}}, 50, 1);
        QCOMPARE(path.fillRule(), Qt::WindingFill);
        QCOMPARE(path.elementCount(), 13);                   // a true circle
        QVERIFY(std::abs(inked(painted(path, 1)) - M_PI * 225) < 20);
        QVERIFY(path.contains(QPointF(200, 150)));
        QCOMPARE(path.boundingRect().center(), QPointF(200, 150));
        // Pressing twice on the same spot is still a dot, and nothing at all is no mark.
        QCOMPARE(brush::outline({{QPointF(200, 150), 30}, {QPointF(200, 150), 30}}, 50, 1).elementCount(), 13);
        QVERIFY(brush::outline({}, 50, 1).isEmpty());
    }

    void shortDabIsRound()
    {
        const brush::Trail trail = mark({{200, 150}, {204, 151}}, 30, 1);
        const QPainterPath path = brush::outline(trail, 50, 1);
        checkSolid(trail, path, 1);
        QVERIFY(std::abs(path.boundingRect().width() - 34) < 1.5);
        QVERIFY(std::abs(path.boundingRect().height() - 30) < 1.5);
    }

    void extremeScales()
    {
        // Zoomed far in or far out, the same hand movement gives the same shape on screen.
        geo::Poly both = zigzag();
        both.append({480, 100});
        both += spiral(60, 20, 2);
        const int normal = inked(painted(brush::outline(mark(both, 18, 1), 40, 1), 1));
        const int normalCurves = curves(brush::outline(mark(both, 18, 1), 40, 1));
        for (double pixel : {0.0001, 20.0}) {
            const brush::Trail trail = mark(both, 18, pixel);
            const QPainterPath path = brush::outline(trail, 40, pixel);
            checkSolid(trail, path, pixel);
            QVERIFY(std::abs(inked(painted(path, pixel)) - normal) < normal * 0.01);
            QVERIFY(std::abs(curves(path) - normalCurves) <= normalCurves / 5);
        }
    }

    void pressureTapersInsteadOfJumping()
    {
        // The width leaps from thin to fat in one step; the outline still follows both.
        brush::Trail trail = mark({{100, 240}, {540, 240}}, 6, 1);
        for (int i = trail.size() / 2; i < trail.size(); ++i)
            trail[i].width = 60;
        const QPainterPath path = brush::outline(trail, 50, 1);
        QCOMPARE(missing(stamped(trail, 0.7, 1), painted(path, 1)) < 150, true);   // only the taper is thinner
        QCOMPARE(missing(painted(path, 1), stamped(trail, 1.0, 1, 4)) < 150, true);
        QVERIFY(path.contains(QPointF(500, 265)) && !path.contains(QPointF(150, 250)));
    }

    void heavyDabThatStartsLightIsNotShrunk()
    {
        // A pen always lands lightly. Pressed hard while it slips a few pixels, the dab is as big as its
        // heaviest moment, the same as when it does not slip at all.
        const brush::Trail trail{{QPointF(200, 150), 12}, {QPointF(201, 150), 30}, {QPointF(202, 150.5), 50},
                                 {QPointF(203, 151), 60}};
        const QPainterPath path = brush::outline(trail, 50, 1);
        const QRectF box = path.boundingRect();
        QVERIFY2(box.width() > 56 && box.height() > 56, qPrintable(QString::number(box.width())));
        QVERIFY(QRectF(172, 120, 62, 62).contains(box));     // and no bigger than the pen made it
        QVERIFY(path.contains(QPointF(203, 151)) && path.contains(QPointF(225, 151)));
        // Lifting off works the same way: a hard press that fades out over a couple of pixels.
        brush::Trail lifted = mark({{100, 300}, {300, 300}}, 40, 1);
        lifted.append({QPointF(301, 300), 20});
        lifted.append({QPointF(302, 300), 8});
        const QRectF end = brush::outline(lifted, 50, 1).boundingRect();
        QVERIFY2(std::abs(end.right() - 320) < 2.5, qPrintable(QString::number(end.right())));
    }

    void longMarkIsQuickAndSmall()
    {
        geo::Poly p;                                         // 2000 samples of wandering scribble
        for (int i = 0; i < 2000; ++i) {
            const double t = i / 2000.0;
            p.append(QPointF(320 + 250 * std::sin(t * 23) * std::cos(t * 3), 240 + 190 * std::sin(t * 31)));
        }
        brush::Trail trail;
        for (const QPointF &q : std::as_const(p))
            trail.append({q, 14});
        QCOMPARE(trail.size(), 2000);
        qint64 best = 1000;
        QPainterPath path;
        for (int run = 0; run < 5; ++run) {
            QElapsedTimer timer;
            timer.start();
            path = brush::outline(trail, 50, 1);
            best = std::min(best, timer.elapsed());
        }
        QVERIFY2(best < 50, qPrintable(QString("%1 ms").arg(best)));
        checkSolid(trail, path, 1);
        QVERIFY2(curves(path) < 700, qPrintable(QString::number(curves(path))));
    }
};
DRIFT_TEST(BrushStrokeTests)

class BrushToolTests : public GuiTest {
    Q_OBJECT

    // A tablet pen at this pressure; the canvas pairs it with the mouse event that follows.
    void pen(QEvent::Type type, QPointF docPoint, double pressure)
    {
        const QPointF at = canvas->toScreen(docPoint);
        QTabletEvent e(type, QPointingDevice::primaryPointingDevice(), at, canvas->mapToGlobal(at), pressure,
                       0, 0, 0, 0, 0, Qt::NoModifier, Qt::LeftButton, Qt::LeftButton);
        QApplication::sendEvent(canvas, &e);
    }

    // A level mark from x=100 to x=500 at y=300, pressed harder and harder.
    QPainterPath penMark()
    {
        pen(QEvent::TabletPress, {100, 300}, 0);
        mouse(canvas, QEvent::MouseButtonPress, {100, 300});
        for (int x = 110; x <= 500; x += 10) {
            pen(QEvent::TabletMove, QPointF(x, 300), (x - 100) / 400.0);
            mouse(canvas, QEvent::MouseMove, QPointF(x, 300));
        }
        pen(QEvent::TabletRelease, {500, 300}, 0);
        mouse(canvas, QEvent::MouseButtonRelease, {500, 300});
        return doc->strokes().last().path;
    }

private slots:
    void dragPaintsOneFilledShape()
    {
        canvas->setTool(Tool::Brush);
        canvas->settings.brushSize = 20;
        QSignalSpy acted(canvas, &Canvas::acted);
        drag(canvas, wobble(300));
        QCOMPARE(doc->strokes().size(), 1);
        const Stroke mark = doc->strokes()[0];
        QVERIFY(mark.fill);
        QCOMPARE(mark.color, canvas->settings.fillColor);
        QCOMPARE(mark.path.fillRule(), Qt::WindingFill);
        QCOMPARE(geo::toChains(mark.path).size(), 1);
        QVERIFY2(mark.path.elementCount() < 150, qPrintable(QString::number(mark.path.elementCount())));
        for (const QPointF &q : wobble(300))
            QVERIFY(mark.path.contains(q));
        // A mouse paints the same width all the way along.
        const QRectF box = mark.path.boundingRect();
        QVERIFY(std::abs(box.width() - (500 + 20 * canvas->pixel())) < 3);
        QCOMPARE(pixelAt(wobble(300)[50]), canvas->settings.fillColor);
        QVERIFY(acted.contains({QString("brush")}));

        drag(canvas, loop());
        drag(canvas, zigzag());
        QCOMPARE(doc->strokes().size(), 3);
        shot("brush-1-marks");

        canvas->undo();
        canvas->undo();
        canvas->undo();                                     // one step per mark
        QVERIFY(doc->strokes().isEmpty());
        QVERIFY(!doc->canUndo());
    }

    void clickMakesDotSizedInScreenPixels()
    {
        canvas->setTool(Tool::Brush);
        canvas->settings.brushSize = 30;
        click(canvas, {300, 200});
        QCOMPARE(doc->strokes().size(), 1);
        QCOMPARE(doc->strokes()[0].path.elementCount(), 13);
        QVERIFY(std::abs(doc->strokes()[0].path.boundingRect().width() - 30 * canvas->pixel()) < 1e-6);
        QCOMPARE(doc->strokes()[0].path.boundingRect().center(), QPointF(300, 200));

        canvas->setZoom(canvas->zoom() * 5);                // zoomed in, the same brush paints finer
        const double pixel = canvas->pixel();
        const QPointF middle = canvas->toDoc(QPointF(canvas->width() / 2.0, canvas->height() / 2.0));
        drag(canvas, {middle, middle + QPointF(40, 0) * pixel, middle + QPointF(80, 0) * pixel});
        QVERIFY(std::abs(doc->strokes()[1].path.boundingRect().height() - 30 * pixel) < 0.5 * pixel);
        QVERIFY(std::abs(doc->strokes()[1].path.boundingRect().width() - 110 * pixel) < 0.5 * pixel);
    }

    void paintBehindGoesUnderneath()
    {
        canvas->settings.width = 14;
        drag(canvas, {{100, 300}, {300, 300}, {500, 300}});
        canvas->setTool(Tool::Brush);
        canvas->settings.brushSize = 30;
        canvas->settings.paintBehind = true;
        mouse(canvas, QEvent::MouseButtonPress, {300, 200});
        mouse(canvas, QEvent::MouseMove, {300, 300});
        mouse(canvas, QEvent::MouseMove, {300, 400});
        QCOMPARE(pixelAt({300, 300}), canvas->settings.color);       // already underneath while painting
        QCOMPARE(pixelAt({300, 350}), canvas->settings.fillColor);
        mouse(canvas, QEvent::MouseButtonRelease, {300, 400});
        QCOMPARE(doc->strokes().size(), 2);
        QVERIFY(doc->strokes()[0].fill && !doc->strokes()[1].fill);
        QCOMPARE(pixelAt({300, 300}), canvas->settings.color);

        canvas->settings.paintBehind = false;
        drag(canvas, {{400, 200}, {400, 300}, {400, 400}});
        QVERIFY(doc->strokes()[2].fill);
        QCOMPARE(pixelAt({400, 300}), canvas->settings.fillColor);
        shot("brush-2-behind");
    }

    void markShowsWhilePaintingAndEscTakesItBack()
    {
        canvas->setTool(Tool::Brush);
        mouse(canvas, QEvent::MouseButtonPress, {200, 200});
        mouse(canvas, QEvent::MouseMove, {300, 200});
        mouse(canvas, QEvent::MouseMove, {400, 200});
        QCOMPARE(pixelAt({300, 200}), canvas->settings.fillColor);
        const QPainterPath live = doc->strokes()[0].path;
        QTest::keyClick(canvas, Qt::Key_Escape);
        QVERIFY(doc->strokes().isEmpty());
        QVERIFY(!doc->canUndo());

        drag(canvas, {{200, 200}, {300, 200}, {400, 200}});          // what was shown is what you get
        QCOMPARE(doc->strokes()[0].path, live);
    }

    void penPressureChangesWidth()
    {
        canvas->setTool(Tool::Brush);
        canvas->settings.brushSize = 40;
        const double pixel = canvas->pixel();
        QPainterPath path = penMark();
        QVERIFY(path.contains(QPointF(130, 300)) && path.contains(QPointF(470, 300)));
        QVERIFY(!path.contains(QPointF(130, 300 + 12 * pixel)));     // thin where the pen was light
        QVERIFY(path.contains(QPointF(470, 300 + 15 * pixel)));      // wide where it pressed hard
        QVERIFY(path.boundingRect().height() < 40.5 * pixel);
        shot("brush-3-pressure");

        canvas->settings.brushPressure = false;
        path = penMark();
        QVERIFY(path.contains(QPointF(130, 300 + 15 * pixel)));
        QVERIFY(std::abs(path.boundingRect().height() - 40 * pixel) < 0.5 * pixel);
    }

    void eraserCutsAMarkThatCrossesItself()
    {
        canvas->setTool(Tool::Brush);
        canvas->settings.brushSize = 30;
        drag(canvas, loop());
        canvas->setTool(Tool::Eraser);
        drag(canvas, {{150, 250}, {150, 320}, {150, 400}});         // through the left arm
        QCOMPARE(doc->strokes().size(), 1);
        QCOMPARE(pixelAt({150, 316}), QColor(Qt::white));
        QCOMPARE(pixelAt({100, 362}), canvas->settings.fillColor);   // both sides of the cut are still there
        QCOMPARE(pixelAt({320, 162}), canvas->settings.fillColor);   // and so is the place where the mark crosses
        QCOMPARE(pixelAt({430, 270}), canvas->settings.fillColor);
        QCOMPARE(pixelAt({320, 270}), QColor(Qt::white));            // the middle of the loop is still open
        shot("brush-4-erased");
    }

    void markSurvivesSavingAndLoading()
    {
        canvas->setTool(Tool::Brush);
        canvas->settings.brushSize = 30;
        drag(canvas, loop());
        QTemporaryDir dir;
        QString error;
        QVERIFY2(doc->save(dir.filePath("mark.drift"), &error), qPrintable(error));
        doc->clear();
        QVERIFY2(doc->load(dir.filePath("mark.drift"), &error), qPrintable(error));
        QCOMPARE(doc->strokes().size(), 1);
        QVERIFY(doc->strokes()[0].fill);
        QCOMPARE(doc->strokes()[0].path.fillRule(), Qt::WindingFill);
        QCOMPARE(pixelAt({320, 162}), canvas->settings.fillColor);   // where the mark crosses itself
        QCOMPARE(pixelAt({320, 270}), QColor(Qt::white));
    }

    void optionsAreInPlainWords()
    {
        QStringList labels;
        for (const ToolOption &o : canvas->toolObject(Tool::Brush)->options()) {
            labels.append(o.label);
            QVERIFY(!o.tip.isEmpty());
            o.set(o.high);
            QCOMPARE(o.get(), o.high);
        }
        QSettings().remove("pen/firmness");                 // kept between runs, so put it back
        QCOMPARE(labels, QStringList({"Size", "Smoothing", "Pressure", "Pen firmness", "Tilt", "Paint behind"}));
        QCOMPARE(toolInfo(Tool::Brush).key, Qt::Key_B);
    }
};
DRIFT_TEST(BrushToolTests)
#include "test_brush.moc"
