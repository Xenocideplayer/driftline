// The Select tool: what a click lands on, box selection, bending lines and moving corners.
#include "clipboard.h"
#include "harness.h"
#include "selection.h"

#include <QSlider>
#include <QClipboard>
#include <QMimeData>
#include <QPainter>
#include <QSignalSpy>
#include <QTemporaryDir>

namespace {

Stroke lineShape(const geo::Poly &points, double width = 3)
{
    Stroke s;
    s.path.moveTo(points.first());
    for (int i = 1; i < points.size(); ++i)
        s.path.lineTo(points[i]);
    s.width = width;
    return s;
}

Stroke fillShape(const QPainterPath &path)
{
    Stroke s;
    s.path = path;
    s.fill = true;
    return s;
}

Stroke boxFill(const QRectF &box)
{
    QPainterPath path;
    path.addRect(box);
    return fillShape(path);
}

Stroke sunny(Stroke fill)
{
    fill.color = QColor(255, 190, 70);
    return fill;
}

double gap(QPointF a, QPointF b) { return std::hypot(a.x() - b.x(), a.y() - b.y()); }

// The dark ink the pointer badges are drawn in (the test shapes and the page are all lighter or yellower).
bool isBadgeInk(const QColor &c)
{
    return c.red() < 90 && c.green() < 100 && c.blue() < 120 && c.blue() > c.red();
}

bool sameCubic(const geo::Cubic &a, const geo::Cubic &b)
{
    return a.p0 == b.p0 && a.p1 == b.p1 && a.p2 == b.p2 && a.p3 == b.p3;
}

} // namespace

class SelectLogicTests : public QObject {
    Q_OBJECT
private slots:
    void pastingAPictureAgainDoesNotStoreItAgain()
    {
        QImage image(40, 30, QImage::Format_ARGB32_Premultiplied);
        image.fill(QColor(200, 40, 40, 128));
        Document doc;
        doc.checkpoint();
        doc.strokes().append(clip::pictureShape(image, {100, 100}, {800, 600}));
        doc.commit();
        const QByteArray bytes = doc.pack(doc.strokes());
        for (int i = 0; i < 3; ++i) {
            Frame shapes;
            QVector<Symbol> symbols;
            QVERIFY(Document::unpack(bytes, &shapes, &symbols));
            QCOMPARE(doc.pasteShapes(shapes, symbols), 1);
        }
        const Frame &all = std::as_const(doc).strokes();
        QCOMPARE(all.size(), 4);
        for (const Stroke &s : all)
            QCOMPARE(s.brush.textureImage().cacheKey(), all[0].brush.textureImage().cacheKey());
    }

    void pastingSymbolsAgainDoesNotFillTheLibrary()
    {
        QImage image(20, 20, QImage::Format_RGB32);
        image.fill(Qt::blue);
        Document from;
        from.checkpoint();
        from.strokes().append(clip::pictureShape(image, {100, 100}, {800, 600}));
        from.commit();
        const int inner = from.convertToSymbol({0}, "Photo");
        QVERIFY(inner > 0);
        QVERIFY(from.convertToSymbol({0}, "Frame") > 0);      // a symbol inside a symbol
        const QByteArray bytes = from.pack(std::as_const(from).strokes());
        Frame shapes;
        QVector<Symbol> symbols;
        QVERIFY(Document::unpack(bytes, &shapes, &symbols));

        // Into the drawing it came from: nothing new.
        QCOMPARE(from.pasteShapes(shapes, symbols), 1);
        QCOMPARE(from.symbols().size(), 2);

        // Into a drawing that has something else under the inner symbol's number: once, not once per paste.
        Document to;
        Stroke other = lineShape({{0, 0}, {50, 50}});
        QVector<Symbol> taken{Symbol{inner, "Other", {other}}};
        QCOMPARE(to.pasteShapes({other}, taken), 1);
        for (int i = 0; i < 3; ++i) {
            QVERIFY(Document::unpack(bytes, &shapes, &symbols));
            QCOMPARE(to.pasteShapes(shapes, symbols), 1);
        }
        QCOMPARE(to.symbols().size(), 3);
    }

    void aThickerSymbolFromElsewhereStaysThick()
    {
        Document to;
        const Stroke thin = lineShape({{0, 0}, {50, 0}}, 2), thick = lineShape({{0, 0}, {50, 0}}, 20);
        QCOMPARE(to.pasteShapes({thin}, {Symbol{7, "Line", {thin}}}), 1);
        QCOMPARE(to.pasteShapes({to.instance(7, QTransform())}, {Symbol{7, "Line", {thick}}}), 1);
        QCOMPARE(to.symbols().size(), 2);
    }

    void clickFindsTheTopmostShape()
    {
        const Frame frame{boxFill({0, 0, 200, 200}), boxFill({100, 100, 200, 200}),
                          lineShape({{0, 50}, {400, 50}}, 4)};
        QCOMPARE(sel::shapeAt(frame, {50, 150}, 5), 0);        // inside the lower fill only
        QCOMPARE(sel::shapeAt(frame, {150, 150}, 5), 1);       // where the fills overlap, the upper one
        QCOMPARE(sel::shapeAt(frame, {50, 50}, 5), 2);         // the line lies over the fill
        QCOMPARE(sel::shapeAt(frame, {350, 56.5}, 5), 2);      // within 5 of the line's ink (2 thick each side)
        QCOMPARE(sel::shapeAt(frame, {350, 57.5}, 5), -1);
        QCOMPARE(sel::shapeAt(frame, {350, 350}, 5), -1);      // empty page
        QCOMPARE(sel::shapeAt(frame, {304, 200}, 5), 1);       // just outside a fill's edge still counts
        QCOMPARE(sel::shapeAt(frame, {306, 200}, 5), -1);
    }

    void clickFallsThroughAHole()
    {
        QPainterPath ring;
        ring.addRect(0, 0, 300, 300);
        ring.addRect(100, 100, 100, 100);                      // odd-even: this is a hole
        const Frame frame{boxFill({120, 120, 20, 20}), fillShape(ring)};
        QCOMPARE(sel::shapeAt(frame, {50, 50}, 2), 1);
        QCOMPARE(sel::shapeAt(frame, {130, 130}, 2), 0);       // seen through the hole
        QCOMPARE(sel::shapeAt(frame, {170, 170}, 2), -1);      // the hole itself is empty
    }

    void boxSelectsWhatItTouches()
    {
        Stroke hook;                                           // a C shape that wraps around the box without touching
        hook.path.moveTo(600, 100);
        hook.path.cubicTo(300, 100, 300, 500, 600, 500);
        const Frame frame{lineShape({{0, 0}, {300, 300}}), boxFill({400, 200, 300, 300}),
                          lineShape({{0, 500}, {50, 550}}), hook, boxFill({900, 900, 10, 10})};
        QCOMPARE(sel::shapesTouching(frame, {100, 50, 100, 200}), (QVector<int>{0}));   // crossed, no end inside
        QCOMPARE(sel::shapesTouching(frame, {450, 250, 50, 50}), (QVector<int>{1}));    // wholly inside a fill
        QCOMPARE(sel::shapesTouching(frame, {-10, -10, 1000, 600}), (QVector<int>{0, 1, 2, 3}));
        QCOMPARE(sel::shapesTouching(frame, {360, 250, 30, 100}), (QVector<int>{3}));   // the hook's curve crosses it
        QCOMPARE(sel::shapesTouching(frame, {800, 0, 50, 50}), QVector<int>{});
    }

    void pressFindsBendOrCorner()
    {
        const QPainterPath line = lineShape({{100, 100}, {300, 100}}).path;
        sel::Grab g = sel::grabAt(line, {200, 103}, 5);
        QCOMPARE(g.kind, sel::Grab::Bend);
        QCOMPARE(g.chain, 0);
        QCOMPARE(g.index, 0);
        QVERIFY(std::abs(g.t - 0.5) < 1e-4);
        QVERIFY(gap(g.point, {200, 100}) < 1e-4);
        g = sel::grabAt(line, {297, 102}, 5);
        QCOMPARE(g.kind, sel::Grab::Corner);                   // a loose end
        QCOMPARE(g.index, 1);
        QCOMPARE(g.point, QPointF(300, 100));
        QCOMPARE(sel::grabAt(line, {102, 98}, 5).index, 0);
        QCOMPARE(sel::grabAt(line, {200, 106}, 5).kind, sel::Grab::None);

        const QPainterPath box = boxFill({100, 100, 200, 100}).path;
        g = sel::grabAt(box, {301, 201}, 5);
        QCOMPARE(g.kind, sel::Grab::Corner);
        QCOMPARE(g.index, 2);
        QCOMPARE(sel::grabAt(box, {101, 99}, 5).index, 0);     // the corner where the outline starts and ends
        g = sel::grabAt(box, {300, 150}, 5);
        QCOMPARE(g.kind, sel::Grab::Bend);
        QCOMPARE(g.index, 1);                                  // the right-hand edge

        QPainterPath oval;
        oval.addEllipse(100, 100, 200, 100);
        for (QPointF p : {QPointF(300, 150), QPointF(200, 100), QPointF(100, 150), QPointF(200, 200)})
            QCOMPARE(sel::grabAt(oval, p, 5).kind, sel::Grab::Bend);    // round all the way: no corners

        QPainterPath two;                                      // the second piece of a path is found too
        two.moveTo(0, 0);
        two.lineTo(50, 0);
        two.moveTo(0, 100);
        two.lineTo(50, 100);
        two.lineTo(50, 200);
        g = sel::grabAt(two, {51, 101}, 5);
        QCOMPARE(g.kind, sel::Grab::Corner);
        QCOMPARE(g.chain, 1);
        QCOMPARE(g.index, 1);
    }

    void gentleJoinsAreNotCorners()
    {
        QPainterPath wave;                                     // two curves meeting in a straight run
        wave.moveTo(0, 0);
        wave.cubicTo(30, -40, 70, -40, 100, 0);
        wave.cubicTo(130, 40, 170, 40, 200, 0);
        QCOMPARE(sel::grabAt(wave, {100, 1}, 5).kind, sel::Grab::Bend);
        QPainterPath peak;                                     // the same but meeting at a point
        peak.moveTo(0, 0);
        peak.cubicTo(30, -40, 70, -40, 100, 0);
        peak.cubicTo(130, -40, 170, -40, 200, 0);
        QCOMPARE(sel::grabAt(peak, {100, 1}, 5).kind, sel::Grab::Corner);
    }

    void bendPassesThroughThePointer()
    {
        QPainterPath straight, curve;
        straight.moveTo(0, 0);
        straight.lineTo(300, 0);
        curve.moveTo(0, 0);
        curve.cubicTo(50, 120, 200, -80, 300, 40);
        for (const QPainterPath &path : {straight, curve}) {
            const geo::Cubic before = geo::toChains(path)[0][0];
            for (double along : {0.04, 0.25, 0.4, 0.5, 0.75, 0.97}) {      // even grabbed almost at an end
                const sel::Grab g = sel::grabAt(path, before.at(along), 1);
                QCOMPARE(g.kind, sel::Grab::Bend);
                const QPointF target = before.at(along) + QPointF(35, -60);
                const QPainterPath out = sel::reshaped(path, g, target);
                QCOMPARE(sel::grabAt(out, target, 0.01).kind, sel::Grab::Bend);
                const geo::Cubic bent = geo::toChains(out)[0][0];
                QCOMPARE(bent.p0, before.p0);
                QCOMPARE(bent.p3, before.p3);
            }
        }
        // A straight line pulled by its middle becomes an even arch.
        const sel::Grab middle = sel::grabAt(straight, {150, 0}, 1);
        const geo::Cubic arch = geo::toChains(sel::reshaped(straight, middle, {150, -90}))[0][0];
        QVERIFY(gap(arch.p1, {100, -120}) < 1e-4);
        QVERIFY(gap(arch.p2, {200, -120}) < 1e-4);
    }

    void smoothLineBendsAsOne()
    {
        QPainterPath wave;                                     // two curves joined smoothly, like a pencil line
        wave.moveTo(0, 0);
        wave.cubicTo(30, -40, 70, -40, 100, 0);
        wave.cubicTo(145, 60, 170, 40, 200, 0);                 // the handles each side of the join differ in length
        const QPointF on = geo::toChains(wave)[0][0].at(0.5), target = on + QPointF(10, -50);
        const QPainterPath out = sel::reshaped(wave, sel::grabAt(wave, on, 1), target);
        const geo::Chain c = geo::toChains(out)[0];
        QCOMPARE(c.size(), 2);
        QCOMPARE(c[0].p0, QPointF(0, 0));                      // both loose ends stay
        QCOMPARE(c[1].p3, QPointF(200, 0));
        QCOMPARE(sel::grabAt(out, target, 0.01).kind, sel::Grab::Bend);
        QVERIFY(gap(c[0].p3, {100, 0}) > 5);                   // the join in between came along...
        QCOMPARE(c[0].p3, c[1].p0);
        const QPointF in = c[0].p3 - c[0].p2, away = c[1].p1 - c[1].p0;
        QVERIFY(std::abs(in.x() * away.y() - in.y() * away.x()) < 1e-6 * 50 * 50);     // ...and is as smooth as before
        QVERIFY(in.x() * away.x() + in.y() * away.y() > 0);
    }

    void ovalBendsWithItsFarSideHeld()
    {
        QPainterPath oval;
        oval.addEllipse(100, 100, 200, 100);
        const QPointF on(250, 150 - 50 * std::sqrt(0.75)), target = on + QPointF(30, -40);
        const sel::Grab g = sel::grabAt(oval, on, 0.01);
        QCOMPARE(g.kind, sel::Grab::Bend);
        const QPainterPath out = sel::reshaped(oval, g, target);
        const geo::Chain c = geo::toChains(out)[0];
        QCOMPARE(c.size(), 4);
        QVERIFY(geo::isClosed(c));
        QCOMPARE(sel::grabAt(out, target, 0.01).kind, sel::Grab::Bend);
        for (const geo::Cubic &quarter : c)                    // still round all the way: no corner appeared
            QCOMPARE(sel::grabAt(out, quarter.p0, 0.01).kind, sel::Grab::Bend);
        QCOMPARE(sel::grabAt(out, {200, 200}, 1e-6).kind, sel::Grab::Bend);     // the far side has not moved at all
        QCOMPARE(sel::grabAt(out, {300, 150}, 1e-6).kind, sel::Grab::None);
    }

    void bendLeavesTheNeighboursAlone()
    {
        QPainterPath path;
        path.moveTo(0, 0);
        path.lineTo(100, 0);
        path.lineTo(100, 100);
        path.cubicTo(60, 120, 30, 140, 0, 100);
        path.setFillRule(Qt::WindingFill);
        const sel::Grab g = sel::grabAt(path, {100, 50}, 5);
        QCOMPARE(g.index, 1);
        const QPainterPath out = sel::reshaped(path, g, {140, 50});
        const geo::Chain before = geo::toChains(path)[0], after = geo::toChains(out)[0];
        QCOMPARE(after.size(), 3);
        QVERIFY(sameCubic(after[0], before[0]));
        QVERIFY(sameCubic(after[2], before[2]));
        QCOMPARE(after[1].p0, QPointF(100, 0));
        QCOMPARE(after[1].p3, QPointF(100, 100));
        QVERIFY(gap(after[1].at(0.5), {140, 50}) < 0.01);
        QVERIFY(!after[1].isStraight());
        QCOMPARE(out.fillRule(), Qt::WindingFill);
        QCOMPARE(sel::reshaped(path, sel::Grab(), {5, 5}), path);          // nothing grabbed, nothing changes
    }

    void cornerMovesAndStraightEdgesStayStraight()
    {
        const QPainterPath box = boxFill({100, 100, 200, 100}).path;
        QPainterPath out = sel::reshaped(box, sel::grabAt(box, {300, 200}, 5), {350, 260});
        geo::Chain c = geo::toChains(out)[0];
        QCOMPARE(c.size(), 4);
        for (const geo::Cubic &edge : c)
            QVERIFY(edge.isStraight());
        QCOMPARE(c[1].p3, QPointF(350, 260));
        QCOMPARE(c[2].p0, QPointF(350, 260));
        QCOMPARE(c[0].p0, QPointF(100, 100));
        QCOMPARE(c[1].p0, QPointF(300, 100));
        QCOMPARE(c[3].p0, QPointF(100, 200));

        // The corner where a closed outline starts and ends moves as one, so the shape stays closed.
        out = sel::reshaped(box, sel::grabAt(box, {100, 100}, 5), {60, 70});
        c = geo::toChains(out)[0];
        QVERIFY(geo::isClosed(c));
        QCOMPARE(c[0].p0, QPointF(60, 70));
        QCOMPARE(c[3].p3, QPointF(60, 70));
        QCOMPARE(c[0].p3, QPointF(300, 100));
    }

    void curveEndKeepsItsDirection()
    {
        QPainterPath path;
        path.moveTo(0, 0);
        path.cubicTo(40, -60, 120, -60, 160, 0);
        path.lineTo(260, 0);
        const sel::Grab end = sel::grabAt(path, {1, 1}, 5);
        QCOMPARE(end.kind, sel::Grab::Corner);
        geo::Chain c = geo::toChains(sel::reshaped(path, end, {-30, 20}))[0];
        QCOMPARE(c[0].p0, QPointF(-30, 20));
        QCOMPARE(c[0].p1, QPointF(10, -40));                   // the handle came along
        QCOMPARE(c[0].p2, QPointF(120, -60));
        QCOMPARE(c[0].p3, QPointF(160, 0));

        const sel::Grab join = sel::grabAt(path, {160, 0}, 5);
        QCOMPARE(join.kind, sel::Grab::Corner);
        QCOMPARE(join.index, 1);
        c = geo::toChains(sel::reshaped(path, join, {170, 30}))[0];
        QCOMPARE(c[0].p3, QPointF(170, 30));
        QCOMPARE(c[0].p2, QPointF(130, -30));
        QCOMPARE(c[0].p1, QPointF(40, -60));
        QVERIFY(c[1].isStraight());
        QCOMPARE(c[1].p0, QPointF(170, 30));
        QCOMPARE(c[1].p3, QPointF(260, 0));

        const sel::Grab tail = sel::grabAt(path, {260, 0}, 5);
        QCOMPARE(tail.index, 2);                               // the loose end after the last piece
        c = geo::toChains(sel::reshaped(path, tail, {300, 50}))[0];
        QCOMPARE(c[1].p3, QPointF(300, 50));
        QVERIFY(c[1].isStraight());
    }

    void movingKeepsEverythingTogether()
    {
        Stroke blend = boxFill({0, 0, 100, 100});
        blend.brush = QBrush(QLinearGradient(0, 0, 100, 0));
        const Frame frame{lineShape({{0, 0}, {100, 0}}, 7), blend, lineShape({{5, 5}, {6, 6}})};
        const Frame out = sel::moved(frame, {0, 1}, {30, -20});
        QCOMPARE(out[0].path.boundingRect(), QRectF(30, -20, 100, 0));
        QCOMPARE(out[0].width, 7.0);
        QCOMPARE(out[1].path.boundingRect(), QRectF(30, -20, 100, 100));
        QCOMPARE(out[1].brush.transform().map(QPointF(0, 0)), QPointF(30, -20));    // the gradient moved too
        QVERIFY(sameStroke(out[2], frame[2]));
        QCOMPARE(sel::bounds(out, {0, 1}), QRectF(30, -20, 100, 100));
    }
};
DRIFT_TEST(SelectLogicTests)

// The tool itself, driven through the real page with the mouse and the keyboard.
class SelectTests : public GuiTest {
    Q_OBJECT

    const Stroke square = sunny(boxFill({100, 100, 100, 100}));
    const Stroke line = lineShape({{300, 300}, {500, 300}});
    const Stroke small = sunny(boxFill({600, 400, 50, 50}));

    // Puts shapes on the page as one undo step and picks up the Select tool.
    void put(const Frame &shapes)
    {
        doc->checkpoint();
        doc->strokes() = shapes;
        doc->commit();
        canvas->setTool(Tool::Select);
    }
    QVector<int> picked() const { return sel::selection(canvas); }
    const Frame &shapes() const { return std::as_const(*doc).strokes(); }
    QPointF corner(int shape) const { return shapes()[shape].path.boundingRect().topLeft(); }
    bool isAt(QPointF a, QPointF b) const { return gap(a, b) < 1e-6; }
    QPointF pixels(double x, double y) const { return QPointF(x, y) * canvas->pixel(); }
    void hoverAt(QPointF point) { mouse(canvas, QEvent::MouseMove, point, Qt::NoButton); }

private slots:
    void clickPicksShiftAddsAndEmptyPageLetsGo()
    {
        put({square, line, small});
        QSignalSpy acted(canvas, &Canvas::acted);
        click(canvas, {150, 150});
        QCOMPARE(picked(), (QVector<int>{0}));
        QCOMPARE(acted.last().first().toString(), QString("select"));
        click(canvas, QPointF(400, 300) + pixels(0, 5));       // close enough to the line's ink
        QCOMPARE(picked(), (QVector<int>{1}));
        click(canvas, {625, 425}, Qt::ShiftModifier);
        QCOMPARE(picked(), (QVector<int>{1, 2}));
        click(canvas, {400, 300}, Qt::ShiftModifier);          // Shift on a picked shape lets it go
        QCOMPARE(picked(), (QVector<int>{2}));
        click(canvas, {700, 100});
        QVERIFY(picked().isEmpty());
        click(canvas, QPointF(400, 300) + pixels(0, 9));       // too far from the line
        QVERIFY(picked().isEmpty());

        canvas->undo();                                        // none of that was a change to the drawing
        QVERIFY(shapes().isEmpty());
    }

    void topmostShapeWins()
    {
        put({sunny(boxFill({100, 100, 200, 200})), sunny(boxFill({200, 200, 200, 200}))});
        click(canvas, {250, 250});
        QCOMPARE(picked(), (QVector<int>{1}));
        click(canvas, {150, 150});
        QCOMPARE(picked(), (QVector<int>{0}));
    }

    void dragMovesTheWholeSelectionAsOneStep()
    {
        put({square, line, small});
        click(canvas, {150, 150});
        click(canvas, {400, 300}, Qt::ShiftModifier);
        QSignalSpy acted(canvas, &Canvas::acted);
        drag(canvas, {{400, 300}, {410, 310}, {450, 330}});    // by the picked line: it moves, it does not bend
        QVERIFY(isAt(corner(0), {150, 130}));
        QVERIFY(isAt(corner(1), {350, 330}));
        QCOMPARE(shapes()[1].path.elementCount(), 2);
        QVERIFY(sameStroke(shapes()[2], small));
        QCOMPARE(picked(), (QVector<int>{0, 1}));
        QCOMPARE(acted.last().first().toString(), QString("move"));

        canvas->undo();
        QVERIFY(sameFrame(shapes(), {square, line, small}));
        QVERIFY(picked().isEmpty());                           // undo lets go of everything
        canvas->undo();
        QVERIFY(shapes().isEmpty());
    }

    void fillIsPickedUpAndCarriedInOneGo()
    {
        put({square, line});
        drag(canvas, {{150, 150}, {180, 150}, {250, 210}});
        QCOMPARE(picked(), (QVector<int>{0}));
        QVERIFY(isAt(corner(0), {200, 160}));
        canvas->undo();
        QVERIFY(sameFrame(shapes(), {square, line}));
    }

    void dragBackToTheStartIsNoStep()
    {
        put({square});
        drag(canvas, {{150, 150}, {200, 200}, {150, 150}});
        QVERIFY(sameFrame(shapes(), {square}));
        canvas->undo();
        QVERIFY(shapes().isEmpty());
    }

    void draggingTheMiddleOfALineBendsIt()
    {
        put({square, line});
        click(canvas, {150, 150});                             // something else being picked does not matter
        QSignalSpy acted(canvas, &Canvas::acted);
        drag(canvas, {{400, 300}, {400, 280}, {420, 200}});
        const geo::Chain bent = geo::toChains(shapes()[1].path)[0];
        QCOMPARE(bent.size(), 1);
        QVERIFY(!bent[0].isStraight());
        QCOMPARE(bent[0].p0, QPointF(300, 300));               // the ends stay put
        QCOMPARE(bent[0].p3, QPointF(500, 300));
        QCOMPARE(sel::grabAt(shapes()[1].path, {420, 200}, 0.01).kind, sel::Grab::Bend);   // through the pointer
        QVERIFY(sameStroke(shapes()[0], square));
        QVERIFY(picked().isEmpty());
        QCOMPARE(acted.last().first().toString(), QString("bend"));
        shot("select-bend");

        canvas->undo();
        QVERIFY(sameFrame(shapes(), {square, line}));
        canvas->undo();
        QVERIFY(shapes().isEmpty());
    }

    void pencilLineBendsSmoothly()
    {
        drag(canvas, wobble(300));                             // a real pencil line: several curves, no corners
        canvas->setTool(Tool::Select);
        const QPainterPath before = shapes()[0].path;
        const QPointF on = before.pointAtPercent(0.45), target = on + QPointF(20, 120);
        drag(canvas, {on, on + QPointF(5, 30), target});
        const geo::Chain was = geo::toChains(before)[0], now = geo::toChains(shapes()[0].path)[0];
        QVERIFY(was.size() > 1);
        QCOMPARE(now.size(), was.size());
        QCOMPARE(now.first().p0, was.first().p0);
        QCOMPARE(now.last().p3, was.last().p3);
        QCOMPARE(sel::grabAt(shapes()[0].path, target, 0.01).kind, sel::Grab::Bend);
        for (int i = 1; i < now.size(); ++i)                   // no kink where its curves meet
            QCOMPARE(sel::grabAt(shapes()[0].path, now[i].p0, 0.01).kind, sel::Grab::Bend);
        shot("select-pencil-bent");
        canvas->undo();
        QCOMPARE(shapes()[0].path, before);
    }

    void ovalBendsIntoAnEgg()
    {
        Stroke oval = sunny(fillShape(QPainterPath()));
        oval.path.addEllipse(250, 200, 300, 200);
        put({oval});
        drag(canvas, {{400, 200}, {400, 180}, {400, 120}});    // pull the top upwards
        QVERIFY(shapes()[0].path.contains(QPointF(400, 130)));
        QVERIFY(gap(shapes()[0].path.boundingRect().bottomLeft(), {250, 400}) < 1);    // the bottom stays
        shot("select-egg");
    }

    void draggingAnEndOrACornerMovesIt()
    {
        put({line, square});
        drag(canvas, {QPointF(500, 300) + pixels(-2, 2), {510, 320}, {540, 360}});
        geo::Chain c = geo::toChains(shapes()[0].path)[0];
        QVERIFY(c[0].isStraight());
        QCOMPARE(c[0].p0, QPointF(300, 300));
        QVERIFY(isAt(c[0].p3, {540, 360}));

        drag(canvas, {{200, 200}, {220, 220}, {240, 250}});    // the square's bottom right corner
        c = geo::toChains(shapes()[1].path)[0];
        QCOMPARE(c.size(), 4);
        for (const geo::Cubic &edge : c)
            QVERIFY(edge.isStraight());
        QVERIFY(isAt(c[2].p0, {240, 250}));
        QCOMPARE(c[0].p0, QPointF(100, 100));
        QCOMPARE(c[1].p0, QPointF(200, 100));
        QCOMPARE(c[3].p0, QPointF(100, 200));
        QVERIFY(geo::isClosed(c));

        drag(canvas, {{150, 100}, {150, 80}, {150, 60}});      // the top edge of the fill bulges upwards
        c = geo::toChains(shapes()[1].path)[0];
        QVERIFY(!c[0].isStraight());
        QVERIFY(shapes()[1].path.contains(QPointF(150, 70)));
        shot("select-reshaped");

        canvas->undo();
        canvas->undo();
        canvas->undo();
        QVERIFY(sameFrame(shapes(), {line, square}));
    }

    void boxPicksEverythingItTouches()
    {
        put({square, line, small});
        QSignalSpy acted(canvas, &Canvas::acted);
        drag(canvas, {{250, 50}, {300, 200}, {420, 350}});     // crosses the line only
        QCOMPARE(picked(), (QVector<int>{1}));
        QCOMPARE(acted.last().first().toString(), QString("select"));
        drag(canvas, {{560, 380}, {600, 420}, {610, 430}}, Qt::ShiftModifier);     // Shift adds to it
        QCOMPARE(picked(), (QVector<int>{1, 2}));
        drag(canvas, {{700, 50}, {720, 70}, {750, 90}});       // a box around nothing
        QVERIFY(picked().isEmpty());
        mouse(canvas, QEvent::MouseButtonPress, {60, 60});
        mouse(canvas, QEvent::MouseMove, {560, 350});
        shot("select-box");
        mouse(canvas, QEvent::MouseButtonRelease, {560, 350});
        QCOMPARE(picked(), (QVector<int>{0, 1}));
        shot("select-two");
        canvas->undo();
        QVERIFY(shapes().isEmpty());                           // box selecting never changes the drawing
    }

    void escapeDuringADragPutsEverythingBack()
    {
        put({square, line});
        click(canvas, {150, 150});
        const QPointF starts[] = {{400, 300}, {150, 150}};     // a bend, then a move
        for (QPointF start : starts) {
            mouse(canvas, QEvent::MouseButtonPress, start);
            mouse(canvas, QEvent::MouseMove, start + QPointF(10, -40));
            QVERIFY(!sameFrame(shapes(), {square, line}));     // the change shows while dragging
            QTest::keyClick(canvas, Qt::Key_Escape);
            QVERIFY(sameFrame(shapes(), {square, line}));
            mouse(canvas, QEvent::MouseButtonRelease, start + QPointF(10, -40));
            QVERIFY(sameFrame(shapes(), {square, line}));
            QCOMPARE(picked(), (QVector<int>{0}));             // what was picked is still picked
        }
        canvas->undo();
        QVERIFY(shapes().isEmpty());                           // and no undo step was left behind
    }

    void arrowKeysNudgeAndDeleteRemoves()
    {
        put({square, line});
        doc->addFrame(true);                                   // arrow keys normally step through frames
        canvas->goToFrame(0);
        click(canvas, {150, 150});
        QSignalSpy acted(canvas, &Canvas::acted);
        QTest::keyClick(canvas, Qt::Key_Right);
        QVERIFY(isAt(corner(0), QPointF(100, 100) + pixels(1, 0)));
        QCOMPARE(acted.last().first().toString(), QString("move"));
        QTest::keyClick(canvas, Qt::Key_Up, Qt::ShiftModifier);
        QVERIFY(isAt(corner(0), QPointF(100, 100) + pixels(1, -10)));
        QCOMPARE(doc->current(), 0);
        QCOMPARE(picked(), (QVector<int>{0}));
        canvas->undo();                                        // each nudge is its own step
        QVERIFY(isAt(corner(0), QPointF(100, 100) + pixels(1, 0)));

        click(canvas, {150, 150});
        QTest::keyClick(canvas, Qt::Key_Escape);
        QVERIFY(picked().isEmpty());
        QCOMPARE(shapes().size(), 2);
        QTest::keyClick(canvas, Qt::Key_Delete);               // nothing picked, nothing deleted
        QCOMPARE(shapes().size(), 2);

        click(canvas, {150, 150});
        QTest::keyClick(canvas, Qt::Key_Delete);
        QCOMPARE(shapes().size(), 1);
        QVERIFY(sameStroke(shapes()[0], line));
        QVERIFY(picked().isEmpty());
        canvas->undo();
        QCOMPARE(shapes().size(), 2);
        click(canvas, {400, 300});
        QTest::keyClick(canvas, Qt::Key_Backspace);
        QCOMPARE(shapes().size(), 1);
        QVERIFY(shapes()[0].fill);
    }

    void selectAllCopyPasteCutAndDuplicate()
    {
        put({square, line});
        QTest::keyClick(canvas, Qt::Key_A, Qt::ControlModifier);
        QCOMPARE(picked(), (QVector<int>{0, 1}));
        click(canvas, {700, 100});
        QVERIFY(!canvas->command("copy"));                     // nothing picked
        QVERIFY(canvas->command("selectall"));
        QCOMPARE(picked(), (QVector<int>{0, 1}));

        click(canvas, {150, 150});                             // a click on one of several keeps just that one
        QCOMPARE(picked(), (QVector<int>{0}));
        QVERIFY(canvas->command("copy"));
        QVERIFY(canvas->command("paste"));
        QCOMPARE(shapes().size(), 3);
        QCOMPARE(picked(), (QVector<int>{2}));                 // the copy is what is picked now
        QVERIFY(isAt(corner(2), QPointF(100, 100) + pixels(12, 12)));
        QCOMPARE(shapes()[2].color, square.color);
        QTest::keyClick(canvas, Qt::Key_V, Qt::ControlModifier);
        QVERIFY(isAt(corner(3), QPointF(100, 100) + pixels(24, 24)));
        canvas->undo();                                        // one step per paste
        QCOMPARE(shapes().size(), 3);

        canvas->addFrame(false);                               // onto another frame...
        QVERIFY(shapes().isEmpty());
        QVERIFY(canvas->command("paste"));
        QCOMPARE(shapes().size(), 1);
        QCOMPARE(picked(), (QVector<int>{0}));
        doc->addLayer();                                       // ...and onto another layer
        QVERIFY(canvas->command("paste"));
        QCOMPARE(shapes().size(), 1);
        QVERIFY(shapes()[0].fill);

        QVERIFY(canvas->command("duplicate"));
        QCOMPARE(shapes().size(), 2);
        QCOMPARE(picked(), (QVector<int>{1}));
        QVERIFY(isAt(corner(1), corner(0) + pixels(12, 12)));
        canvas->undo();
        QCOMPARE(shapes().size(), 1);

        click(canvas, corner(0) + QPointF(50, 50));
        QVERIFY(canvas->command("cut"));
        QVERIFY(shapes().isEmpty());
        QVERIFY(picked().isEmpty());
        canvas->undo();                                        // a cut is one step too
        QCOMPARE(shapes().size(), 1);
        QVERIFY(canvas->command("paste"));
        QCOMPARE(shapes().size(), 2);
    }

    void lockedOrHiddenLayerIsLeftAlone()
    {
        put({square});
        click(canvas, {150, 150});
        doc->setLayerLocked(0, true);
        QVERIFY(picked().isEmpty());                           // locking lets go
        click(canvas, {150, 150});
        QVERIFY(picked().isEmpty());
        drag(canvas, {{150, 150}, {200, 200}, {250, 250}});
        drag(canvas, {{200, 200}, {220, 220}, {250, 250}});
        QTest::keyClick(canvas, Qt::Key_A, Qt::ControlModifier);
        QVERIFY(picked().isEmpty());
        QSignalSpy notice(canvas, &Canvas::notice);
        QVERIFY(!canvas->command("paste"));
        QCOMPARE(notice.size(), 1);                            // and says why
        QVERIFY(sameFrame(shapes(), {square}));

        doc->setLayerLocked(0, false);
        doc->setLayerVisible(0, false);
        click(canvas, {150, 150});
        QVERIFY(picked().isEmpty());
        QVERIFY(!canvas->command("selectall"));
        QVERIFY(sameFrame(shapes(), {square}));
    }

    void selectionIsDroppedWhenThingsMoveOn()
    {
        put({square});
        click(canvas, {150, 150});
        canvas->addFrame(true);                                // another frame
        QVERIFY(picked().isEmpty());
        click(canvas, {150, 150});
        canvas->goToFrame(0);
        QVERIFY(picked().isEmpty());
        click(canvas, {150, 150});
        doc->addLayer();                                       // another layer
        QVERIFY(picked().isEmpty());
        doc->setCurrentLayer(0);
        click(canvas, {150, 150});
        QCOMPARE(picked(), (QVector<int>{0}));
        canvas->setTool(Tool::Pencil);                         // another tool
        canvas->setTool(Tool::Select);
        QVERIFY(picked().isEmpty());
        click(canvas, {150, 150});
        QTest::keyClick(canvas, Qt::Key_Down);
        QCOMPARE(picked(), (QVector<int>{0}));
        canvas->undo();
        QVERIFY(picked().isEmpty());
        click(canvas, {150, 150});
        canvas->redo();
        QVERIFY(picked().isEmpty());
    }

    void squaresOnTheBoxStretchWhatIsPicked()
    {
        put({square, line});
        click(canvas, {150, 150});
        QSignalSpy acted(canvas, &Canvas::acted);
        QPointF grip = QPointF(200, 200) + pixels(4, 4);       // the square at the bottom right corner of the box
        drag(canvas, {grip, grip + QPointF(20, 10), grip + QPointF(100, 50)});
        QRectF box = shapes()[0].path.boundingRect();
        QVERIFY(isAt(box.topLeft(), {100, 100}));              // the opposite corner stays where it was
        QVERIFY(isAt(box.bottomRight(), {300, 250}));
        QVERIFY(sameStroke(shapes()[1], line));
        QCOMPARE(picked(), (QVector<int>{0}));
        QCOMPARE(acted.last().first().toString(), QString("scale"));
        shot("select-scaled");

        grip = QPointF(300, 175) + pixels(4, 0);               // the middle of the right side: width only
        drag(canvas, {grip, grip + QPointF(-30, 20), grip + QPointF(-100, 40)});
        box = shapes()[0].path.boundingRect();
        QVERIFY(isAt(box.topLeft(), {100, 100}));
        QVERIFY(isAt(box.bottomRight(), {200, 250}));

        grip = QPointF(200, 250) + pixels(4, 4);               // Shift on a corner keeps the proportions
        drag(canvas, {grip, grip + QPointF(50, 10), grip + QPointF(100, 20)}, Qt::ShiftModifier);
        box = shapes()[0].path.boundingRect();
        QVERIFY(isAt(box.bottomRight(), {300, 400}));

        mouse(canvas, QEvent::MouseButtonPress, QPointF(300, 400) + pixels(4, 4));     // Esc puts it back
        mouse(canvas, QEvent::MouseMove, {350, 450});
        QVERIFY(!isAt(shapes()[0].path.boundingRect().bottomRight(), {300, 400}));
        QTest::keyClick(canvas, Qt::Key_Escape);
        QVERIFY(isAt(shapes()[0].path.boundingRect().bottomRight(), {300, 400}));
        mouse(canvas, QEvent::MouseButtonRelease, {350, 450});

        for (int step = 0; step < 3; ++step)                   // three stretches, three undo steps
            canvas->undo();
        QVERIFY(sameFrame(shapes(), {square, line}));
        canvas->undo();
        QVERIFY(shapes().isEmpty());
    }

    void flatLineStretchesAlongItsLengthOnly()
    {
        put({line});
        click(canvas, {400, 300});
        const QPointF above = QPointF(400, 300) + pixels(0, -4);       // no square to pull a level line taller
        drag(canvas, {above, above + QPointF(0, -20), above + QPointF(0, -60)});
        QVERIFY(isAt(corner(0), {300, 240}) || sameFrame(shapes(), {line}));   // it only moved, if anything
        QCOMPARE(shapes()[0].path.boundingRect().height(), 0.0);
        canvas->undo();
        click(canvas, {400, 300});
        const QPointF end = QPointF(500, 300) + pixels(4, 0);
        drag(canvas, {end, end + QPointF(30, 5), end + QPointF(100, 30)});
        QVERIFY(isAt(shapes()[0].path.boundingRect().topLeft(), {300, 300}));
        QVERIFY(isAt(shapes()[0].path.boundingRect().bottomRight(), {600, 300}));
    }

    void shapesOnOtherLayersArePickedStraightAway()
    {
        put({square});
        doc->renameLayer(0, "Ground");
        doc->addLayer("Sky");                                  // the new layer is the one being drawn on
        QSignalSpy notice(canvas, &Canvas::notice);
        click(canvas, {600, 500});                             // truly empty page: nothing happens
        QCOMPARE(doc->currentLayer(), 1);
        QCOMPARE(notice.size(), 0);
        click(canvas, {150, 150});
        QCOMPARE(doc->currentLayer(), 0);
        QCOMPARE(picked(), (QVector<int>{0}));
        QVERIFY(notice.last().first().toString().contains("Ground"));

        doc->setCurrentLayer(1);
        drag(canvas, {{150, 150}, {200, 180}, {250, 210}});    // picked up and carried in one go
        QCOMPARE(doc->currentLayer(), 0);
        QVERIFY(isAt(corner(0), {200, 160}));
        canvas->undo();
        QVERIFY(sameFrame(doc->drawing(0, 0), {square}));
    }

    void theShapeOnTopIsTheOnePicked()
    {
        put({square});
        doc->addLayer("Over");
        put({sunny(boxFill({150, 150, 100, 100}))});
        doc->setCurrentLayer(0);
        click(canvas, {175, 175});
        QCOMPARE(doc->currentLayer(), 1);
        click(canvas, {120, 120});
        QCOMPARE(doc->currentLayer(), 0);
        click(canvas, {220, 220}, Qt::ShiftModifier);          // two layers cannot be held at once
        QCOMPARE(doc->currentLayer(), 0);
        QCOMPARE(picked(), (QVector<int>{0}));
    }

    void boxReachesAnotherLayerWhenThisOneHasNothingThere()
    {
        put({square});
        doc->addLayer("Over");
        put({small});
        drag(canvas, {{60, 60}, {100, 100}, {160, 160}});
        QCOMPARE(doc->currentLayer(), 0);
        QCOMPARE(picked(), (QVector<int>{0}));
    }

    void lockedLayersAreNotPickedAndSayWhy()
    {
        put({square});
        doc->renameLayer(0, "Ground");
        doc->addLayer("Sky");
        put({small});
        doc->setLayerLocked(0, true);
        QSignalSpy notice(canvas, &Canvas::notice);
        click(canvas, {150, 150});
        QCOMPARE(doc->currentLayer(), 1);
        QVERIFY(picked().isEmpty());
        QCOMPARE(notice.size(), 1);
        QVERIFY(notice.first().first().toString().contains("locked"));

        doc->setLayerLocked(0, false);                         // from a locked layer you can still reach others
        doc->setLayerLocked(1, true);
        click(canvas, {150, 150});
        QCOMPARE(doc->currentLayer(), 0);
        QCOMPARE(picked(), (QVector<int>{0}));
        doc->setLayerVisible(0, false);
        click(canvas, {150, 150});
        QVERIFY(picked().isEmpty());
    }

    void pickedShapesTakeNewColoursAndThickness()
    {
        Stroke blend = square;
        blend.brush = QBrush(QLinearGradient(100, 100, 200, 100));
        put({blend, line});
        const QColor red(200, 30, 30), blue(30, 30, 200);
        canvas->setLineColor(QColor(10, 120, 10));             // nothing picked: only what is drawn next changes
        QVERIFY(sameFrame(shapes(), {blend, line}));

        canvas->command("selectall");
        canvas->setLineColor(red);
        QCOMPARE(shapes()[1].color, red);
        QVERIFY(sameStroke(shapes()[0], blend));               // the line colour leaves fills alone
        QCOMPARE(picked(), (QVector<int>{0, 1}));
        canvas->setFillColor(blue);
        QCOMPARE(shapes()[0].color, blue);
        QCOMPARE(shapes()[0].brush.style(), Qt::NoBrush);      // a plain colour replaces the gradient
        QCOMPARE(shapes()[1].color, red);
        for (int width : {5, 6, 7, 8}) {                       // the thickness slider being dragged
            canvas->settings.width = width;
            canvas->settingsEdited();
        }
        QCOMPARE(shapes()[1].width, 8.0);
        QCOMPARE(shapes()[1].color, red);

        canvas->undo();                                        // the whole slide is one step
        QCOMPARE(shapes()[1].width, 3.0);
        QCOMPARE(shapes()[0].color, blue);
        canvas->undo();
        QVERIFY(sameStroke(shapes()[0], blend));
        QCOMPARE(shapes()[1].color, red);
        canvas->undo();
        QVERIFY(sameFrame(shapes(), {blend, line}));
        canvas->undo();
        QVERIFY(shapes().isEmpty());
    }

    void eachSliderDragAndKeyPressIsItsOwnStep()
    {
        put({line});
        click(canvas, {400, 300});
        QSlider *thickness = nullptr;
        for (QSlider *s : window->findChildren<QSlider *>())
            if (s->isVisibleTo(window.get()) && s->maximum() == 40)
                thickness = s;
        QVERIFY(thickness);
        for (int target : {8, 20}) {             // two separate drags of the handle
            thickness->setSliderDown(true);
            thickness->setValue(target - 1);
            thickness->setValue(target);
            thickness->setSliderDown(false);
        }
        QCOMPARE(shapes()[0].width, 20.0);
        canvas->undo();
        QCOMPARE(shapes()[0].width, 8.0);
        canvas->undo();
        QVERIFY(sameFrame(shapes(), {line}));

        click(canvas, {400, 300});
        QTest::keyClick(canvas, Qt::Key_Down);
        const Frame once = shapes();
        for (bool repeat : {false, true, true}) {          // an arrow key held down
            QKeyEvent press(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier, QString(), repeat);
            QApplication::sendEvent(canvas, &press);
        }
        canvas->undo();
        QVERIFY(sameFrame(shapes(), once));
        canvas->undo();
        QVERIFY(sameFrame(shapes(), {line}));
    }

    void badgeShowsWhatAPressWouldDo()
    {
        put({square, line});
        hoverAt({400, 300});                                   // the middle of the line: an arc
        QVERIFY(isBadgeInk(pixelAt(QPointF(400, 300) + pixels(21, 19))));
        shot("select-badge-bend");
        hoverAt({500, 300});                                   // its end: a right angle
        QVERIFY(isBadgeInk(pixelAt(QPointF(500, 300) + pixels(16, 23))));
        QVERIFY(!isBadgeInk(pixelAt(QPointF(500, 300) + pixels(21, 19))));
        shot("select-badge-corner");
        hoverAt({150, 150});                                   // inside a fill: a four-way arrow
        QVERIFY(isBadgeInk(pixelAt(QPointF(150, 150) + pixels(21, 23))));
        QVERIFY(isBadgeInk(pixelAt(QPointF(150, 150) + pixels(21, 17))));
        shot("select-badge-move");
        hoverAt({650, 500});                                   // empty page: nothing
        for (QPointF spot : {QPointF(21, 19), QPointF(16, 23), QPointF(21, 23)})
            QVERIFY(!isBadgeInk(pixelAt(QPointF(650, 500) + pixels(spot.x(), spot.y()))));
        click(canvas, {400, 300});                             // a picked line would move, not bend
        hoverAt({400, 300});
        QVERIFY(isBadgeInk(pixelAt(QPointF(400, 300) + pixels(21, 23))));
    }

    void selectionOutlineStaysThinWhenZoomedIn()
    {
        put({square});
        const QColor plain = pixelAt({190, 150});
        click(canvas, {150, 150});
        hoverAt({700, 500});
        shot("select-outline");
        canvas->zoomAt(canvas->toScreen({200, 150}), 8);       // eight times closer, the edge staying in view
        QVERIFY(pixelAt({200, 150}) != plain || pixelAt({200, 150.5}) != plain);   // the outline is on the edge
        QCOMPARE(pixelAt(QPointF(200, 150) - pixels(4, 0)), plain);                // and only a few pixels wide
        shot("select-outline-zoomed");
    }
    // The round knob above the box, the slanted ones below it and to its left.
    QRectF extent(int shape = 0) const { return shapes()[shape].path.boundingRect(); }
    bool isBox(const QRectF &a, const QRectF &b) const
    {
        return gap(a.topLeft(), b.topLeft()) < 0.01 && gap(a.bottomRight(), b.bottomRight()) < 0.01;
    }

    void roundKnobTurnsWhatIsPicked()
    {
        const Stroke oblong = sunny(boxFill({300, 250, 200, 100}));
        const Stroke rule = lineShape({{350, 300}, {450, 300}}, 7);
        put({oblong, rule});
        canvas->command("selectall");
        const QPointF middle(400, 300), knob = QPointF(400, 250) - pixels(0, 28);
        hoverAt(knob);
        QCOMPARE(canvas->cursor().shape(), Qt::BitmapCursor);
        shot("select-handles");
        QSignalSpy acted(canvas, &Canvas::acted);
        const double out = middle.y() - knob.y();
        drag(canvas, {knob, middle + QPointF(out, -out), middle + QPointF(out, 0)});   // a quarter turn
        QVERIFY(isBox(extent(0), {350, 200, 100, 200}));
        QVERIFY(isBox(extent(1), {400, 250, 0, 100}));
        QVERIFY(std::abs(shapes()[1].width - 7) < 1e-6);      // turning leaves lines as heavy as they were
        QCOMPARE(picked(), (QVector<int>{0, 1}));
        QCOMPARE(acted.last().first().toString(), QString("turn"));
        canvas->undo();
        QVERIFY(sameFrame(shapes(), {oblong, rule}));
        canvas->undo();
        QVERIFY(shapes().isEmpty());
    }

    void shiftTurnsInStepsAndEscPutsItBack()
    {
        put({line});
        click(canvas, {400, 300});
        const QPointF knob = QPointF(400, 300) - pixels(0, 28);
        const double a = qDegreesToRadians(-90.0 + 50);
        const QPointF to = QPointF(400, 300) + QPointF(std::cos(a), std::sin(a)) * 80;
        drag(canvas, {knob, to}, Qt::ShiftModifier);           // 50 degrees goes to 45
        QVERIFY(std::abs(extent().width() - extent().height()) < 0.01);
        canvas->undo();
        click(canvas, {400, 300});
        mouse(canvas, QEvent::MouseButtonPress, knob);
        mouse(canvas, QEvent::MouseMove, to);
        shot("select-turning");
        QVERIFY(!sameFrame(shapes(), {line}));
        QTest::keyClick(canvas, Qt::Key_Escape);
        mouse(canvas, QEvent::MouseButtonRelease, to);
        QVERIFY(sameFrame(shapes(), {line}));
    }

    void slantedKnobsLeanWhatIsPicked()
    {
        put({square});
        click(canvas, {150, 150});
        QPointF knob = QPointF(150, 200) + pixels(0, 22);      // below: the bottom edge slides, the top stays
        hoverAt(knob);
        QCOMPARE(canvas->cursor().shape(), Qt::SizeHorCursor);
        QSignalSpy acted(canvas, &Canvas::acted);
        drag(canvas, {knob, knob + QPointF(20, 3), knob + QPointF(50, 9)});
        QVERIFY(isBox(extent(), {100, 100, 150, 100}));
        QVERIFY(shapes()[0].path.contains(QPointF(230, 195)));
        QVERIFY(!shapes()[0].path.contains(QPointF(105, 195)));
        QCOMPARE(acted.last().first().toString(), QString("slant"));
        shot("select-slanted");
        canvas->undo();
        QVERIFY(sameFrame(shapes(), {square}));

        click(canvas, {150, 150});
        knob = QPointF(100, 150) - pixels(22, 0);              // to the left: that edge slides, the right stays
        hoverAt(knob);
        QCOMPARE(canvas->cursor().shape(), Qt::SizeVerCursor);
        drag(canvas, {knob, knob + QPointF(3, 20), knob + QPointF(5, 40)});
        QVERIFY(isBox(extent(), {100, 100, 100, 140}));
    }

    void knobStaysInReachAtTheTopOfTheWindowAndSymbolsTurnToo()
    {
        put({sunny(boxFill({300, 250, 200, 100}))});
        QVERIFY(doc->convertToSymbol({0}, "Plank"));
        click(canvas, {400, 300});
        const QPointF knob = QPointF(400, 250) - pixels(0, 28);
        drag(canvas, {knob, QPointF(450, 300), QPointF(480, 300)});
        QVERIFY(shapes()[0].isInstance());
        QVERIFY(isBox(extent(), {350, 200, 100, 200}));

        put({sunny(boxFill({300, 0, 200, 100}))});
        canvas->zoomAt(canvas->toScreen({400, 0}), 1);
        while (canvas->toScreen({400, 0}).y() > 12)            // the top of the page up against the window
            canvas->zoomBy(1.2);
        click(canvas, {400, 50});
        hoverAt(QPointF(400, 100) + pixels(0, 46));            // the knob has moved underneath
        QCOMPARE(canvas->cursor().shape(), Qt::BitmapCursor);
    }

    // ----- the system clipboard -----
    void copyPutsShapesAPictureAndSvgOnTheClipboard()
    {
        put({square, line});
        click(canvas, {150, 150});
        QVERIFY(canvas->command("copy"));
        const QMimeData *data = QGuiApplication::clipboard()->mimeData();
        QVERIFY(data->hasFormat("application/x-driftline-shapes"));
        const QByteArray svg = data->data("image/svg+xml");
        QVERIFY(svg.contains("<svg") && svg.contains("<path") && svg.contains("#ffbe46"));
        const QImage image = qvariant_cast<QImage>(data->imageData());
        QCOMPARE(image.size(), QSize(102, 102));
        QCOMPARE(image.pixelColor(51, 51), square.color);
        QCOMPARE(image.pixelColor(0, 0).alpha(), 0);
    }

    void shapesAndSymbolsTravelToAnotherDrawing()
    {
        Stroke blend = square;
        blend.brush = QBrush(QLinearGradient(100, 100, 200, 100));
        put({blend, small});
        QVERIFY(doc->convertToSymbol({1}, "Stamp"));
        const Frame made = shapes();
        canvas->command("selectall");
        QVERIFY(canvas->command("copy"));
        const QByteArray bytes = QGuiApplication::clipboard()->mimeData()->data("application/x-driftline-shapes");

        QVERIFY(canvas->command("paste"));                     // in the same drawing the symbol is shared
        QCOMPARE(doc->symbols().size(), 1);
        QCOMPARE(shapes().size(), 4);

        doc->clear();                                          // as another Driftline would be
        auto *carried = new QMimeData;
        carried->setData("application/x-driftline-shapes", bytes);
        QGuiApplication::clipboard()->setMimeData(carried);
        QVERIFY(canvas->command("paste"));
        QCOMPARE(shapes().size(), 2);
        QCOMPARE(picked(), (QVector<int>{0, 1}));
        QCOMPARE(doc->symbols().size(), 1);
        QCOMPARE(doc->symbols()[0].name, QString("Stamp"));
        QVERIFY(shapes()[1].isInstance());
        QCOMPARE(shapes()[0].brush.style(), Qt::LinearGradientPattern);
        QVERIFY(isBox(extent(1), made[1].path.boundingRect().translated(pixels(24, 24))));       // the second paste of that copy
        canvas->undo();                                        // one step for the shapes and their symbol
        QVERIFY(shapes().isEmpty());
        QVERIFY(doc->symbols().isEmpty());

        auto *broken = new QMimeData;
        broken->setData("application/x-driftline-shapes", "{\"format\":\"driftline-shapes\",\"version\":1,\"shapes\":[{}]}");
        QGuiApplication::clipboard()->setMimeData(broken);
        QVERIFY(!canvas->command("paste"));
        QVERIFY(shapes().isEmpty());
    }

    // ----- pictures from other programs -----
    static QImage redAndBlue(int width, int height)
    {
        QImage image(width, height, QImage::Format_ARGB32);
        image.fill(QColor(220, 20, 20));
        QPainter p(&image);
        p.fillRect(width / 2, 0, width - width / 2, height, QColor(20, 20, 220));
        return image;
    }

    void aPictureFromAnotherProgramPastesAsAPictureFill()
    {
        put({});
        QGuiApplication::clipboard()->setImage(redAndBlue(200, 100));
        QVERIFY(canvas->command("paste"));
        QCOMPARE(shapes().size(), 1);
        QVERIFY(shapes()[0].fill);
        QCOMPARE(shapes()[0].brush.style(), Qt::TexturePattern);
        QVERIFY(isBox(extent(), {300, 250, 200, 100}));
        QCOMPARE(picked(), (QVector<int>{0}));
        QCOMPARE(pixelAt({340, 300}), QColor(220, 20, 20));
        QCOMPARE(pixelAt({460, 300}), QColor(20, 20, 220));
        shot("select-pasted-picture");
        drag(canvas, {{400, 300}, {420, 320}, {440, 340}});    // the picture goes with its box
        QCOMPARE(pixelAt({380, 340}), QColor(220, 20, 20));

        QTemporaryDir dir;
        QString error;
        QVERIFY(doc->save(dir.filePath("p.drift"), &error));
        QVERIFY(doc->load(dir.filePath("p.drift"), &error));
        QCOMPARE(shapes()[0].brush.style(), Qt::TexturePattern);

        QGuiApplication::clipboard()->setImage(redAndBlue(3000, 1000));     // bigger than the page: shrunk to fit
        QVERIFY(canvas->command("paste"));
        QVERIFY(std::abs(extent(1).width() - 800) < 0.01);

        QGuiApplication::clipboard()->setText("just words");
        QSignalSpy notice(canvas, &Canvas::notice);
        QVERIFY(!canvas->command("paste"));
        QCOMPARE(notice.size(), 1);
    }

    bool dropOn(const QMimeData &data, QPointF at)
    {
        const QPointF screen = canvas->toScreen(at);
        QDragEnterEvent enter(screen.toPoint(), Qt::CopyAction | Qt::MoveAction, &data, Qt::LeftButton,
                              Qt::NoModifier);
        QApplication::sendEvent(canvas, &enter);
        if (!enter.isAccepted())
            return false;
        QDropEvent dropped(screen, Qt::CopyAction | Qt::MoveAction, &data, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(canvas, &dropped);
        return dropped.isAccepted() && dropped.dropAction() == Qt::CopyAction;
    }

    void picturesCanBeDraggedOntoThePage()
    {
        QVERIFY(canvas->acceptDrops());
        QTemporaryDir dir;
        const QString file = dir.filePath("photo.png");
        QVERIFY(redAndBlue(120, 80).save(file));
        QMimeData data;
        data.setUrls({QUrl::fromLocalFile(file)});
        QVERIFY(dropOn(data, {200, 200}));                     // while holding the pencil
        QCOMPARE(canvas->tool(), Tool::Select);
        QCOMPARE(shapes().size(), 1);
        QVERIFY(isBox(extent(), {140, 160, 120, 80}));
        QCOMPARE(picked(), (QVector<int>{0}));
        shot("select-dropped-picture");
        canvas->undo();
        QVERIFY(shapes().isEmpty());

        QMimeData words;
        words.setText("not a picture");
        QVERIFY(!dropOn(words, {200, 200}));
        QMimeData other;
        other.setUrls({QUrl::fromLocalFile(dir.filePath("notes.txt"))});
        QVERIFY(!dropOn(other, {200, 200}));

        doc->setLayerLocked(0, true);
        QSignalSpy notice(canvas, &Canvas::notice);
        QVERIFY(dropOn(data, {200, 200}));
        QVERIFY(shapes().isEmpty());
        QCOMPARE(notice.size(), 1);
    }
};
DRIFT_TEST(SelectTests)
#include "test_select.moc"
