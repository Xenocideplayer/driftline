// The paint bucket: working out the area a click should colour (no window needed for that part).
#include "fillregion.h"
#include "harness.h"

#include <QElapsedTimer>
#include <QPainter>
#include <QPainterPathStroker>

namespace {

const QSizeF Page(800, 600);
const QColor Paint(230, 40, 40);

// A hand-like circle, or part of one: from and to are angles in radians.
geo::Poly arc(QPointF c, double r, double from = 0, double to = 2 * M_PI)
{
    geo::Poly p;
    for (int i = 0; i <= 60; ++i) {
        const double a = from + (to - from) * i / 60, jitter = 1 + 0.02 * std::sin(i * 2.3);
        p.append(c + QPointF(std::cos(a), std::sin(a)) * r * (i == 60 && to - from > 6.28 ? 1.0 : jitter));
    }
    return p;
}

Stroke pencil(const geo::Poly &raw, double width = 3, double pixel = 1)
{
    return {geo::smoothStroke(raw, 50, pixel), QColor(20, 20, 20), width};
}

Stroke filled(const QRectF &r, const QColor &color)
{
    QPainterPath path;
    path.addRect(r);
    return {path, color, 0, true};
}

QPainterPath inkOf(const Stroke &line)
{
    QPainterPathStroker pen;
    pen.setWidth(line.width);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    pen.setCurveThreshold(0.005);
    return pen.createStroke(line.path);
}

// What the bucket tool does with a plan.
void apply(Frame &frame, const FillPlan &plan, const QColor &color = Paint)
{
    if (plan.kind == FillPlan::Recolour) {
        frame[plan.index].color = color;
        frame[plan.index].brush = QBrush();
    } else if (plan.kind == FillPlan::Insert) {
        frame.insert(plan.index, {plan.path, color, 0, true});
    }
}

QImage render(const Frame &frame, const QRectF &area, double zoom)
{
    QImage image((area.size() * zoom).toSize(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::white);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(zoom, zoom);
    p.translate(-area.topLeft());
    Canvas::paintFrame(p, frame, area);
    return image;
}

// Looks at the drawing close up: inside the outline no background may show between the paint and the line,
// and outside it no paint may show. Returns what went wrong, or nothing.
QString seams(const Frame &frame, const QPainterPath &outline, const QRectF &area, double zoom)
{
    const QImage image = render(frame, area, zoom);
    const QPolygonF inside(geo::flatten(outline, 0.25 / zoom).first());
    int gaps = 0, spills = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const QColor c = image.pixelColor(x, y);
            const QPointF at = area.topLeft() + QPointF(x + 0.5, y + 0.5) / zoom;
            const bool in = inside.containsPoint(at, Qt::OddEvenFill);
            gaps += in && c.green() > 60;                          // white or pink: background showing
            spills += !in && c.red() > c.green() + 60;             // paint beyond the line
        }
    }
    return gaps || spills ? QString("%1 gap pixels, %2 spilled pixels").arg(gaps).arg(spills) : QString();
}

// Every corner of the new fill's edge must lie under a line (or on the edge it was allowed to reach).
bool hiddenUnder(const QPainterPath &fill, const QPainterPath &ink, const QRectF &edge = QRectF())
{
    for (int i = 0; i < fill.elementCount(); ++i) {
        const QPointF q = fill.elementAt(i);
        const bool onEdge = !edge.isNull() && !edge.adjusted(1e-6, 1e-6, -1e-6, -1e-6).contains(q);
        if (!onEdge && !ink.contains(q)) {
            qInfo() << "not hidden:" << q << i << fill.elementCount();
            return false;
        }
    }
    return true;
}

} // namespace

class BucketLogicTests : public QObject {
    Q_OBJECT
private slots:
    void closedLoopIsFilledUnderItsLine()
    {
        Frame frame{pencil(arc({300, 300}, 80))};
        const FillPlan plan = planFill(frame, {300, 300}, Page, 0, 1);
        QCOMPARE(plan.kind, FillPlan::Insert);
        QCOMPARE(plan.index, 0);                    // under the line
        QVERIFY(!plan.spread);
        QVERIFY(plan.path.contains(QPointF(300, 300)));
        QVERIFY(!plan.path.contains(QPointF(300, 400)));
        QVERIFY(hiddenUnder(plan.path, inkOf(frame[0])));
        const QPainterPath outline = frame[0].path;
        apply(frame, plan);
        QCOMPARE(seams(frame, outline, QRectF(200, 200, 200, 200), 1), QString());
        QCOMPARE(seams(frame, outline, QRectF(360, 280, 30, 40), 16), QString());
    }

    void sharpCornersAreFilledWithGapClosingOn()
    {
        // Gap closing keeps the colour out of places narrower than the gap, and the point of a sharp corner
        // is one: it was left bare.
        for (double tip : {40.0, 25.0, 12.0}) {
            for (double gap : {3.0, 12.0}) {
                const double h = 200 * std::tan(tip * M_PI / 360);
                QPainterPath outline(QPointF(200, 300));
                outline.lineTo(400, 300 - h);
                outline.lineTo(400, 300 + h);
                outline.closeSubpath();
                Frame frame{{outline, QColor(20, 20, 20), 3}};
                const FillPlan plan = planFill(frame, {380, 300}, Page, gap, 1);
                QCOMPARE(plan.kind, FillPlan::Insert);
                QVERIFY(QRectF(200, 300 - h, 200, 2 * h).adjusted(-0.01, -0.01, 0.01, 0.01).contains(plan.path.boundingRect()));
                apply(frame, plan);
                const QString what = seams(frame, outline, QRectF(190, 290 - h, 220, 2 * h + 20), 4);
                QVERIFY2(what.isEmpty(), qPrintable(QString("tip %1 gap %2: %3").arg(tip).arg(gap).arg(what)));

                // A click out in the point, narrower than the gap, recolours the fill like one anywhere else.
                const FillPlan again = planFill(frame, {200 + 0.6 * (gap + 3) / std::tan(tip * M_PI / 360), 300},
                                                Page, gap, 1);
                QCOMPARE(again.kind, FillPlan::Recolour);
                QCOMPARE(again.index, 0);
            }
        }
    }

    void nooksAreFilledButGapsStillHold()
    {
        // A room with a dead-end passage 6 wide, and a 5 unit break in its wall: with gaps closed up to 12 the
        // passage is coloured with the room, and nothing gets out through the break.
        QPainterPath wall(QPointF(100, 100));
        for (QPointF q : {QPointF(300, 100), QPointF(300, 196), QPointF(380, 196), QPointF(380, 204), QPointF(300, 204),
                          QPointF(300, 300), QPointF(100, 300), QPointF(100, 105)})
            wall.lineTo(q);
        const Frame frame{{wall, QColor(20, 20, 20), 2}};
        QVERIFY(planFill(frame, {200, 200}, Page, 0, 1).path.contains(QPointF(700, 500)));
        const FillPlan plan = planFill(frame, {200, 200}, Page, 12, 1);
        QCOMPARE(plan.kind, FillPlan::Insert);
        QVERIFY(plan.path.contains(QPointF(370, 200)));
        QVERIFY(!plan.path.contains(QPointF(700, 500)));
        QVERIFY(!plan.path.contains(QPointF(90, 150)));
        QVERIFY(plan.path.boundingRect().left() > 90);
    }

    void clickBesideALineWhenZoomedRightIn()
    {
        // Three screen pixels inside the line's edge is not "on the line", however far in the page is zoomed.
        const Frame frame{pencil(arc({300, 300}, 80))};
        for (double pixel : {1.0, 0.1, 0.01}) {
            const geo::Poly middle = geo::flatten(frame[0].path, pixel / 100).first();
            for (int i = 1; i + 1 < middle.size(); i += qMax(1, int(middle.size() / 40))) {
                const QPointF along = middle[i + 1] - middle[i - 1];
                QPointF inward = QPointF(-along.y(), along.x()) / std::hypot(along.x(), along.y());
                if (QPointF::dotProduct(inward, QPointF(300, 300) - middle[i]) < 0)
                    inward = -inward;
                const FillPlan plan = planFill(frame, middle[i] + inward * (1.5 + 3 * pixel), Page, 0, pixel);
                QVERIFY2(plan.kind == FillPlan::Insert, qPrintable(QString("pixel %1: %2").arg(pixel).arg(plan.reason)));
            }
        }
    }

    void gapLeaksUnlessClosed()
    {
        const Frame frame{pencil(arc({300, 300}, 80, 0.06, 2 * M_PI - 0.06))};   // about 7 units open
        const FillPlan leaked = planFill(frame, {300, 300}, Page, 0, 1);
        QCOMPARE(leaked.kind, FillPlan::Insert);    // filled anyway: it is one undo away
        QVERIFY(leaked.spread);
        QVERIFY(leaked.path.contains(QPointF(700, 500)));

        const FillPlan closed = planFill(frame, {300, 300}, Page, 12, 1);
        QCOMPARE(closed.kind, FillPlan::Insert);
        QVERIFY(!closed.spread);
        QVERIFY(closed.path.contains(QPointF(300, 300)));
        QVERIFY(closed.path.contains(QPointF(300, 224)));      // right up to the line, not held back by the gap setting
        QVERIFY(!closed.path.contains(QPointF(700, 500)));
        QVERIFY(!closed.path.contains(QPointF(395, 300)));     // only a small bulge at the opening
        QVERIFY(closed.path.boundingRect().right() < 392);

        // A click right beside the line still fills, even though gap closing fattens the line.
        QCOMPARE(planFill(frame, {300, 225}, Page, 12, 1).kind, FillPlan::Insert);
    }

    void ringBetweenNestedLoopsHasAHole()
    {
        Frame frame{pencil(arc({300, 300}, 120)), pencil(arc({300, 300}, 50))};
        const FillPlan plan = planFill(frame, {385, 300}, Page, 0, 1);
        QCOMPARE(plan.kind, FillPlan::Insert);
        for (int i = 0; i < 12; ++i)
            QVERIFY(plan.path.contains(QPointF(300, 300) + QPointF(std::cos(i * 0.5), std::sin(i * 0.5)) * 85));
        QVERIFY(!plan.path.contains(QPointF(300, 300)));
        QVERIFY(!plan.path.contains(QPointF(300, 440)));
        QPainterPath ink = inkOf(frame[0]);
        ink.addPath(inkOf(frame[1]));
        QVERIFY(hiddenUnder(plan.path, ink));

        // The middle is its own area.
        const FillPlan middle = planFill(frame, {300, 300}, Page, 0, 1);
        QCOMPARE(middle.kind, FillPlan::Insert);
        QVERIFY(!middle.path.contains(QPointF(385, 300)));
    }

    void lineAcrossThePageLetsYouFillTheSky()
    {
        geo::Poly horizon;
        for (int x = -10; x <= 810; x += 10)
            horizon.append(QPointF(x, 300 + 12 * std::sin(x / 60.0)));
        const Frame frame{pencil(horizon)};
        const FillPlan sky = planFill(frame, {400, 100}, Page, 0, 1);
        QCOMPARE(sky.kind, FillPlan::Insert);
        QVERIFY(!sky.spread);
        QVERIFY(sky.path.contains(QPointF(2, 2)) && sky.path.contains(QPointF(798, 2)));
        QVERIFY(!sky.path.contains(QPointF(400, 500)));
        QVERIFY(QRectF(0, 0, 800, 600).contains(sky.path.boundingRect()));      // never beyond the page
        QVERIFY(hiddenUnder(sky.path, inkOf(frame[0]), QRectF(0, 0, 800, 600)));

        const FillPlan ground = planFill(frame, {400, 500}, Page, 0, 1);
        QCOMPARE(ground.kind, FillPlan::Insert);
        QVERIFY(ground.path.contains(QPointF(2, 598)) && !ground.path.contains(QPointF(400, 100)));
    }

    void pageEdgeClosesGapsToo()
    {
        // A horizon that stops just short of both page edges.
        const Frame frame{pencil({{5, 300}, {200, 302}, {400, 299}, {600, 301}, {795, 300}})};
        QVERIFY(planFill(frame, {400, 100}, Page, 0, 1).path.contains(QPointF(400, 500)));
        const FillPlan sky = planFill(frame, {400, 100}, Page, 8, 1);
        QCOMPARE(sky.kind, FillPlan::Insert);
        QVERIFY(!sky.path.contains(QPointF(400, 500)));
        QVERIFY(sky.path.contains(QPointF(1, 1)) && sky.path.contains(QPointF(799, 1)));
    }

    void cornerShapeIsBoundedByThePageEdge()
    {
        const Frame frame{pencil(arc({0, 0}, 150, -0.05, M_PI / 2 + 0.05))};
        const FillPlan plan = planFill(frame, {40, 40}, Page, 0, 1);
        QCOMPARE(plan.kind, FillPlan::Insert);
        QVERIFY(plan.path.contains(QPointF(1, 1)));
        QVERIFY(!plan.path.contains(QPointF(300, 300)));
        // Cutting at the page edge may land a millionth of a unit outside it, depending on the Qt version:
        // far less than a screen pixel at any zoom the program allows.
        const QRectF box = plan.path.boundingRect();
        QVERIFY2(QRectF(0, 0, 160, 160).adjusted(-1e-6, -1e-6, 1e-6, 1e-6).contains(box),
                 qPrintable(QString("%1, %2 to %3, %4").arg(box.left(), 0, 'g', 12).arg(box.top(), 0, 'g', 12)
                                .arg(box.right(), 0, 'g', 12).arg(box.bottom(), 0, 'g', 12)));
    }

    void clickingAFillRecoloursIt()
    {
        Frame frame{filled(QRectF(200, 150, 400, 300), Qt::blue), pencil(arc({100, 100}, 40))};
        frame[0].brush = QBrush(QLinearGradient(0, 0, 100, 0));
        const FillPlan plan = planFill(frame, {400, 300}, Page, 0, 1);
        QCOMPARE(plan.kind, FillPlan::Recolour);
        QCOMPARE(plan.index, 0);

        // A line that only pokes into the fill does not split it.
        frame.append(pencil({{400, 100}, {400, 200}, {400, 300}}));
        QCOMPARE(planFill(frame, {300, 300}, Page, 0, 1).kind, FillPlan::Recolour);

        // A dab only a few pixels across is recoloured too, never covered by a second one.
        frame.append(filled(QRectF(700, 500, 3, 3), Qt::blue));
        const FillPlan dab = planFill(frame, {701, 501}, Page, 12, 1);
        QCOMPARE(dab.kind, FillPlan::Recolour);
        QCOMPARE(dab.index, 3);
    }

    void fillCutByALineOnTop()
    {
        Frame frame{filled(QRectF(200, 150, 400, 300), Qt::blue),
                    pencil({{150, 300}, {300, 300}, {500, 300}, {650, 300}})};
        const FillPlan plan = planFill(frame, {400, 200}, Page, 0, 1);
        QCOMPARE(plan.kind, FillPlan::Insert);
        QCOMPARE(plan.index, 1);                               // above the blue, under the line
        QVERIFY(plan.path.contains(QPointF(400, 200)) && plan.path.contains(QPointF(201, 151)));
        QVERIFY(!plan.path.contains(QPointF(400, 400)));
        QVERIFY(plan.path.contains(QPointF(400, 299.5)));      // under the line
        QVERIFY(!plan.path.contains(QPointF(400, 301.8)));     // but not out the far side
        QVERIFY(QRectF(200, 150, 400, 300).contains(plan.path.boundingRect()));
        apply(frame, plan);
        QCOMPARE(frame.size(), 3);
        QVERIFY(frame[1].fill && !frame[2].fill);

        // The same half again: the fill made before changes colour, nothing is stacked.
        const FillPlan again = planFill(frame, {450, 220}, Page, 0, 1);
        QCOMPARE(again.kind, FillPlan::Recolour);
        QCOMPARE(again.index, 1);

        // Only the other half of the blue shape still shows, so there the blue shape itself changes colour.
        const FillPlan other = planFill(frame, {400, 400}, Page, 0, 1);
        QCOMPARE(other.kind, FillPlan::Recolour);
        QCOMPARE(other.index, 0);
    }

    void repeatedClicksRecolourTheSameFill()
    {
        Frame frame{pencil(arc({300, 300}, 80))};
        apply(frame, planFill(frame, {300, 300}, Page, 0, 1));
        QCOMPARE(frame.size(), 2);
        for (QPointF at : {QPointF(300, 300), QPointF(340, 330), QPointF(300, 224)}) {
            const FillPlan again = planFill(frame, at, Page, 0, 1);
            QCOMPARE(again.kind, FillPlan::Recolour);
            QCOMPARE(again.index, 0);
        }
        // With gap closing on as well.
        QCOMPARE(planFill(frame, {300, 300}, Page, 6, 1).kind, FillPlan::Recolour);
    }

    void clicksThatFillNothing()
    {
        const Frame frame{pencil(arc({300, 300}, 80), 6)};
        const QPointF onLine = frame[0].path.pointAtPercent(0.3);
        const FillPlan line = planFill(frame, onLine, Page, 0, 1);
        QCOMPARE(line.kind, FillPlan::Nothing);
        QVERIFY(!line.reason.isEmpty());
        QCOMPARE(planFill(frame, onLine, Page, 12, 1).kind, FillPlan::Nothing);
        QCOMPARE(planFill(frame, {-5, 300}, Page, 0, 1).kind, FillPlan::Nothing);
        QCOMPARE(planFill(frame, {300, 601}, Page, 0, 1).kind, FillPlan::Nothing);
    }

    void emptyPageFillsWhole()
    {
        const FillPlan plan = planFill({}, {10, 10}, Page, 0, 1);
        QCOMPARE(plan.kind, FillPlan::Insert);
        QVERIFY(!plan.spread);                      // nothing was meant to hold the colour in
        QCOMPARE(plan.path.boundingRect(), QRectF(0, 0, 800, 600));
    }

    void thickAndHairThinLines()
    {
        for (double width : {24.0, 3.0, 0.2}) {
            Frame frame{pencil(arc({300, 300}, 80), width)};
            const FillPlan plan = planFill(frame, {300, 300}, Page, 0, 1);
            QCOMPARE(plan.kind, FillPlan::Insert);
            QVERIFY2(hiddenUnder(plan.path, inkOf(frame[0])), qPrintable(QString::number(width)));
            const QPainterPath outline = frame[0].path;
            apply(frame, plan);
            const double zoom = width < 1 ? 60 : 8;     // close enough to see the line's own width
            const QPointF edge = outline.pointAtPercent(0.1);
            const QRectF patch(edge - QPointF(300, 300) / zoom, QSizeF(600, 600) / zoom);
            QVERIFY2(seams(frame, outline, patch, zoom).isEmpty(),
                     qPrintable(QString("width %1: %2").arg(width).arg(seams(frame, outline, patch, zoom))));
        }
    }

    void mixedWidthsReachTheMiddleOfEachLine()
    {
        // A thick bowl closed by a thin lid: the fill goes well under the bowl but must not show beyond the lid.
        Frame frame{pencil(arc({300, 300}, 80, -0.1, M_PI + 0.1), 16), pencil({{200, 300}, {300, 300}, {400, 300}}, 1)};
        QPainterPath ink = inkOf(frame[0]);
        ink.addPath(inkOf(frame[1]));
        for (double gap : {0.0, 4.0}) {
            const FillPlan plan = planFill(frame, {300, 340}, Page, gap, 1);
            QCOMPARE(plan.kind, FillPlan::Insert);
            QVERIFY(plan.path.contains(QPointF(300, 300.3)));      // under the lid, which is one unit thick
            QVERIFY(!plan.path.contains(QPointF(300, 299.4)));
            QVERIFY(plan.path.contains(QPointF(300, 377)));        // five units under the bowl's inner edge
            QVERIFY(plan.path.contains(QPointF(300 + 77 * std::cos(0.7), 300 + 77 * std::sin(0.7))));
            QVERIFY(!plan.path.contains(QPointF(300, 384)));       // not past its middle
            QVERIFY(hiddenUnder(plan.path, ink));
        }
    }

    void farZoomedIn()
    {
        // A tiny drawing made at 200x zoom: everything is a few thousandths of a page unit.
        const double pixel = 1.0 / 200;
        Frame frame{pencil(arc({300, 300}, 0.4), 0.03, pixel)};
        const FillPlan plan = planFill(frame, {300, 300}, Page, 0, pixel);
        QCOMPARE(plan.kind, FillPlan::Insert);
        QVERIFY(plan.path.contains(QPointF(300.2, 300.2)));
        QVERIFY(!plan.path.contains(QPointF(300.5, 300)));
        QVERIFY(hiddenUnder(plan.path, inkOf(frame[0])));
        const QPainterPath outline = frame[0].path;
        apply(frame, plan);
        QCOMPARE(seams(frame, outline, QRectF(299.5, 299.5, 1, 1), 600), QString());

        // The same tiny shape clicked from far away still gets an edge fine enough for its thin line.
        frame.removeFirst();
        const FillPlan coarse = planFill(frame, {300, 300}, Page, 0, 1);
        QCOMPARE(coarse.kind, FillPlan::Insert);
        QVERIFY(coarse.path.contains(QPointF(300.2, 300.2)));
    }

    void straightSidedShapesReachTheirLines()
    {
        // Three ruled lines, as the Line tool makes them: a side of the area has no corners along it to carry
        // it back out to its line, least of all after gap closing has drawn it in.
        const QPointF corners[] = {{200, 450}, {500, 450}, {350, 190}, {200, 450}};
        Frame frame;
        for (int i = 0; i < 3; ++i) {
            const QPointF along = (corners[i + 1] - corners[i]) * 0.05;
            QPainterPath path(corners[i] - along);
            path.lineTo(corners[i + 1] + along);
            frame.append({path, QColor(20, 20, 20), 3});
        }
        const QPointF middle(350, 363);
        for (double gap : {0.0, 3.0, 12.0}) {
            const FillPlan plan = planFill(frame, middle, Page, gap, 1);
            QCOMPARE(plan.kind, FillPlan::Insert);
            for (int i = 0; i < 3; ++i) {
                const QPointF side = (corners[i] + corners[i + 1]) / 2;
                const QPointF inward = (middle - side) / QLineF(middle, side).length();
                QVERIFY2(plan.path.contains(side + inward), qPrintable(QString("gap %1 side %2").arg(gap).arg(i)));
                QVERIFY2(!plan.path.contains(side - inward), qPrintable(QString("gap %1 side %2").arg(gap).arg(i)));
            }
        }
    }

    void crossingLinesMakeACell()
    {
        // A noughts-and-crosses grid: the middle cell has four corners where lines cross.
        Frame frame;
        for (double at : {250.0, 350.0}) {
            frame.append(pencil({{at, 100}, {at + 3, 300}, {at, 500}}, 5));
            frame.append(pencil({{100, at}, {300, at - 3}, {500, at}}, 5));
        }
        const FillPlan plan = planFill(frame, {300, 300}, Page, 0, 1);
        QCOMPARE(plan.kind, FillPlan::Insert);
        QVERIFY(QRectF(245, 245, 110, 110).contains(plan.path.boundingRect()));
        QPainterPath ink;
        ink.setFillRule(Qt::WindingFill);
        for (const Stroke &s : std::as_const(frame))
            ink.addPath(inkOf(s));
        QVERIFY(hiddenUnder(plan.path, ink));
        for (QPointF corner : {QPointF(255, 255), QPointF(345, 255), QPointF(255, 345), QPointF(345, 345)})
            QVERIFY(plan.path.contains(corner));

        // With the lines running off the page, a corner cell is closed by the page edge.
        frame = {pencil({{250, -5}, {253, 300}, {250, 605}}, 5), pencil({{-5, 250}, {400, 247}, {805, 250}}, 5)};
        const FillPlan corner = planFill(frame, {50, 50}, Page, 0, 1);
        QCOMPARE(corner.kind, FillPlan::Insert);
        QVERIFY(!corner.spread);
        QVERIFY(corner.path.contains(QPointF(1, 1)) && !corner.path.contains(QPointF(300, 50)));
        QVERIFY(QRectF(0, 0, 255, 255).contains(corner.path.boundingRect()));
    }

    void scribbleLoopsAndCopiedLines()
    {
        // One line that crosses itself, then the same line pasted exactly on top of itself.
        geo::Poly loops;
        for (int i = 0; i <= 200; ++i)
            loops.append(QPointF(150 + i * 2.5 + 70 * std::sin(i / 8.0), 300 - 70 * std::cos(i / 8.0)));
        Frame frame{pencil(loops)};
        for (int copies = 0; copies < 2; ++copies) {
            const FillPlan plan = planFill(frame, {340, 300}, Page, 0, 1);
            QVERIFY2(plan.kind == FillPlan::Insert, qPrintable(plan.reason));
            QVERIFY(!plan.spread);
            QVERIFY(plan.path.boundingRect().width() < 200);
            QVERIFY(hiddenUnder(plan.path, inkOf(frame[0])));
            frame.append(frame[0]);
        }
    }

    void lineWithNoThicknessStillHolds()
    {
        Frame frame{pencil(arc({300, 300}, 80), 0)};      // drawn one screen pixel wide at any zoom
        const FillPlan plan = planFill(frame, {300, 300}, Page, 0, 1);
        QCOMPARE(plan.kind, FillPlan::Insert);
        QVERIFY(!plan.path.contains(QPointF(300, 400)));
        QCOMPARE(planFill(frame, frame[0].path.pointAtPercent(0.3), Page, 0, 1).kind, FillPlan::Nothing);
    }

    void busyDrawingsStayQuick()
    {
        // A few hundred pencil lines: loops scattered over the page and long lines crossing them.
        Frame frame;
        for (int i = 0; i < 260; ++i)
            frame.append(pencil(arc({40.0 + (i % 20) * 38, 40.0 + (i / 20) * 42}, 14 + i % 7)));
        for (int i = 0; i < 40; ++i)
            frame.append(pencil({{-5, 15.0 * i}, {400, 15.0 * i + 30}, {805, 15.0 * i}}));
        QElapsedTimer timer;
        timer.start();
        const FillPlan small = planFill(frame, {40, 40}, Page, 0, 1);
        const qint64 smallMs = timer.restart();
        const FillPlan gaps = planFill(frame, {40, 40}, Page, 4, 1);
        const qint64 gapMs = timer.restart();
        qInfo("300 lines: %lld ms plain, %lld ms closing gaps", smallMs, gapMs);
        QCOMPARE(small.kind, FillPlan::Insert);
        QCOMPARE(gaps.kind, FillPlan::Insert);
        QVERIFY(small.path.boundingRect().width() < 60);
        QVERIFY2(smallMs < 1500 && gapMs < 1500, "the bucket is too slow on a few hundred lines");

        // The slowest kind of click: the background around three hundred separate shapes, all of it one area.
        frame.clear();
        for (int i = 0; i < 300; ++i)
            frame.append(pencil(arc({30.0 + (i % 20) * 39, 30.0 + (i / 20) * 39}, 10 + i % 7)));
        timer.restart();
        const FillPlan around = planFill(frame, {400, 595}, Page, 0, 1);
        const qint64 aroundMs = timer.elapsed();
        qInfo("background around 300 loops: %lld ms, %d points", aroundMs, int(around.path.elementCount()));
        QCOMPARE(around.kind, FillPlan::Insert);
        QVERIFY(around.path.contains(QPointF(2, 2)) && around.path.contains(QPointF(798, 2)));
        QVERIFY(!around.path.contains(QPointF(30, 30)));
        QVERIFY(!around.spread);                    // a click out in the open, not beside a line
        QVERIFY2(aroundMs < 1500, "the bucket is too slow on a few hundred lines");

        // The same with lines of different thicknesses, where each corner has to find its own line.
        for (int i = 0; i < frame.size(); i += 2)
            frame[i].width = 7;
        timer.restart();
        const FillPlan mixed = planFill(frame, {400, 595}, Page, 0, 1);
        qInfo("the same with two thicknesses: %lld ms", timer.elapsed());
        QCOMPARE(mixed.kind, FillPlan::Insert);
        QVERIFY2(timer.elapsed() < 1500, "the bucket is too slow on a few hundred lines");
        for (int i = 0; i < frame.size(); i += 2)
            frame[i].width = 3;

        // An area found by looking only near the click is the same as the one found by looking everywhere.
        // Zoomed far in, the first few looks are too narrow to hold the loop and the search has to widen.
        const QRectF first = planFill(frame, {30, 30}, Page, 0, 1).path.boundingRect();
        const QRectF widened = planFill(frame, {30, 30}, Page, 0, 1.0 / 64).path.boundingRect();
        QVERIFY(first.width() > 15 && first.width() < 40);
        QVERIFY(std::abs(first.width() - widened.width()) < 0.5 && std::abs(first.left() - widened.left()) < 0.5);
    }

    void thousandsOfLinesNeverHang()
    {
        Frame frame;
        for (int i = 0; i < 6000; ++i)
            frame.append(pencil(arc({20.0 + (i % 100) * 7.6, 20.0 + (i / 100) * 9.4}, 6 + i % 5), 1));
        QElapsedTimer timer;
        timer.start();
        const FillPlan plan = planFill(frame, {400, 300}, Page, 0, 1);
        qInfo("6000 lines: %lld ms, %s", timer.elapsed(), plan.kind == FillPlan::Nothing ? "refused" : "filled");
        QVERIFY(timer.elapsed() < 5000);
        QVERIFY(plan.kind != FillPlan::Nothing || !plan.reason.isEmpty());   // a clear refusal, never silence

        frame.resize(1200);
        timer.restart();
        const FillPlan fewer = planFill(frame, {20, 20}, Page, 0, 1);
        qInfo("1200 lines: %lld ms, %s", timer.elapsed(), fewer.kind == FillPlan::Nothing ? "refused" : "filled");
        QVERIFY(timer.elapsed() < 5000);
        QVERIFY(fewer.kind != FillPlan::Nothing || !fewer.reason.isEmpty());

        // The background around six thousand separate little loops is too much: it says so, quickly.
        frame.clear();
        for (int i = 0; i < 6000; ++i)
            frame.append(pencil(arc({8.0 + (i % 100) * 7.9, 8.0 + (i / 100) * 9.8}, 2.5), 1));
        timer.restart();
        const FillPlan tooMuch = planFill(frame, {400, 2}, Page, 0, 1);
        qInfo("background around 6000 loops: %lld ms", timer.elapsed());
        QCOMPARE(tooMuch.kind, FillPlan::Nothing);
        QVERIFY(tooMuch.reason.contains("too much"));
        QVERIFY(timer.elapsed() < 5000);

        // About the most it takes on in one go.
        frame.resize(1500);
        timer.restart();
        const FillPlan most = planFill(frame, {400, 2}, Page, 0, 1);
        qInfo("background around 1500 loops: %lld ms, %s", timer.elapsed(),
              most.kind == FillPlan::Nothing ? "refused" : "filled");
        QVERIFY(timer.elapsed() < 5000);
        QVERIFY(most.kind != FillPlan::Nothing || !most.reason.isEmpty());
    }
};
DRIFT_TEST(BucketLogicTests)

// The tool itself, clicked on the real page.
class BucketTests : public GuiTest {
    Q_OBJECT

    void add(const Stroke &shape)
    {
        doc->checkpoint();
        doc->strokes().append(shape);
        doc->commit();
    }

private slots:
    void fKeyPicksTheBucket()
    {
        QTest::keyClick(window.get(), Qt::Key_F);
        QCOMPARE(canvas->tool(), Tool::Bucket);
    }

    void oneClickFillsAShapeInOneUndoStep()
    {
        drag(canvas, circle({300, 300}, 80));
        canvas->setTool(Tool::Bucket);
        canvas->settings.fillColor = Paint;
        QSignalSpy acted(canvas, &Canvas::acted);
        click(canvas, {300, 300});
        QCOMPARE(doc->strokes().size(), 2);
        QVERIFY(doc->strokes()[0].fill);            // under its outline
        QCOMPARE(doc->strokes()[0].color, Paint);
        QCOMPARE(acted.count(), 1);
        QCOMPARE(acted[0][0].toString(), QString("fill"));
        QCOMPARE(pixelAt({300, 300}), Paint);
        QCOMPARE(pixelAt({300, 240}), Paint);
        QCOMPARE(pixelAt({300, 450}), doc->background);
        shot("bucket-1-filled");

        canvas->undo();
        QCOMPARE(doc->strokes().size(), 1);
        QVERIFY(!doc->strokes()[0].fill);
        canvas->redo();
        QCOMPARE(doc->strokes().size(), 2);
    }

    void secondClickRecoloursInsteadOfStacking()
    {
        drag(canvas, circle({300, 300}, 80));
        canvas->setTool(Tool::Bucket);
        canvas->settings.fillColor = Paint;
        click(canvas, {300, 300});
        canvas->settings.fillColor = Qt::blue;
        click(canvas, {320, 330});
        QCOMPARE(doc->strokes().size(), 2);
        QCOMPARE(doc->strokes()[0].color, QColor(Qt::blue));
        click(canvas, {320, 330});                  // already blue: not even an undo step
        canvas->undo();
        QCOMPARE(doc->strokes().size(), 2);
        QCOMPARE(doc->strokes()[0].color, Paint);
    }

    void gradientBecomesAPlainColour()
    {
        Stroke box = filled(QRectF(200, 150, 300, 200), Qt::green);
        box.brush = QBrush(QLinearGradient(200, 0, 500, 0));
        add(box);
        canvas->setTool(Tool::Bucket);
        canvas->settings.fillColor = Paint;
        click(canvas, {300, 250});
        QCOMPARE(doc->strokes().size(), 1);
        QCOMPARE(doc->strokes()[0].brush.style(), Qt::NoBrush);
        QCOMPARE(pixelAt({300, 250}), Paint);
        canvas->undo();
        QCOMPARE(doc->strokes()[0].brush.style(), Qt::LinearGradientPattern);
    }

    void openShapeSpreadsWithAHintAndCloseGapsHoldsIt()
    {
        add(pencil(arc({300, 300}, 80, 0.06, 2 * M_PI - 0.06)));
        canvas->setTool(Tool::Bucket);
        canvas->settings.fillColor = Paint;
        canvas->settings.closeGaps = 0;
        QSignalSpy notices(canvas, &Canvas::notice);
        click(canvas, {300, 300});
        QCOMPARE(pixelAt({700, 500}), Paint);       // filled anyway
        QCOMPARE(notices.count(), 1);
        QVERIFY(notices[0][0].toString().contains("not closed"));
        shot("bucket-2-spread");

        canvas->undo();
        QCOMPARE(doc->strokes().size(), 1);
        canvas->settings.closeGaps = 3;
        click(canvas, {300, 300});
        QCOMPARE(pixelAt({300, 300}), Paint);
        QCOMPARE(pixelAt({700, 500}), doc->background);
        QCOMPARE(notices.count(), 1);
        shot("bucket-3-gap-closed");
    }

    void clicksThatCannotFillChangeNothing()
    {
        add(pencil({{100, 300}, {300, 300}, {500, 300}}, 8));
        canvas->setTool(Tool::Bucket);
        QSignalSpy notices(canvas, &Canvas::notice);
        QSignalSpy acted(canvas, &Canvas::acted);
        click(canvas, {300, 300});                  // on the line itself
        QCOMPARE(notices.count(), 1);
        click(canvas, {-15, 300});                  // off the page
        QCOMPARE(doc->strokes().size(), 1);
        QCOMPARE(acted.count(), 0);
        canvas->undo();                             // the line goes: the clicks added no undo steps
        QCOMPARE(doc->strokes().size(), 0);
    }

    void closeGapsIsAChoiceInTheBar()
    {
        const QVector<ToolOption> options = canvas->toolObject(Tool::Bucket)->options();
        QCOMPARE(options.size(), 1);
        QCOMPARE(options[0].kind, ToolOption::Choice);
        QCOMPARE(options[0].choices, QStringList({"Off", "Small", "Medium", "Large"}));
        options[0].set(3);
        QCOMPARE(canvas->settings.closeGaps, 3);
        QCOMPARE(options[0].get(), 3);
    }

    void colouringAPencilDrawing()
    {
        // A face drawn with the real pencil: a head, two eyes, and a mouth line running out past both cheeks.
        drag(canvas, circle({400, 300}, 150));
        drag(canvas, circle({340, 250}, 25));
        drag(canvas, circle({460, 250}, 25));
        geo::Poly mouth;
        for (int i = 0; i <= 40; ++i)
            mouth.append(QPointF(240 + i * 8, 340 + 30 * std::sin(i * M_PI / 40)));
        drag(canvas, mouth);
        QCOMPARE(doc->strokes().size(), 4);

        canvas->setTool(Tool::Bucket);
        const QColor skin(250, 205, 160), eye(250, 250, 250), chin(240, 150, 130), sky(150, 200, 250);
        const QVector<QPair<QPointF, QColor>> pours = {
            {{400, 200}, skin}, {{340, 250}, eye}, {{460, 250}, eye}, {{400, 420}, chin}, {{50, 50}, sky}};
        for (const auto &pour : pours) {
            canvas->settings.fillColor = pour.second;
            click(canvas, pour.first);
        }
        QCOMPARE(doc->strokes().size(), 9);
        for (int i = 0; i < 9; ++i)
            QCOMPARE(doc->strokes()[i].fill, i < 5);        // every fill lies under every line
        for (const auto &pour : pours)
            QCOMPARE(pixelAt(pour.first), pour.second);
        QCOMPARE(pixelAt({300, 300}), skin);                // the cheek, round the far side of an eye
        QCOMPARE(pixelAt({700, 550}), sky);
        shot("bucket-5-face");
        canvas->zoomAt(canvas->toScreen({256, 341}), 14);   // where the mouth crosses the cheek
        shot("bucket-6-crossing");

        for (int i = 0; i < 5; ++i)
            canvas->undo();                                 // one undo per pour
        QCOMPARE(doc->strokes().size(), 4);
    }

    void thickOutlineWithAThinLineAcross()
    {
        canvas->settings.width = 14;
        drag(canvas, circle({400, 300}, 150));
        canvas->settings.width = 1;
        drag(canvas, {{230, 300}, {320, 302}, {400, 300}, {480, 298}, {570, 300}});
        canvas->setTool(Tool::Bucket);
        canvas->settings.fillColor = Paint;
        click(canvas, {400, 200});
        canvas->settings.fillColor = QColor(60, 90, 220);
        click(canvas, {400, 400});
        QCOMPARE(doc->strokes().size(), 4);
        shot("bucket-7-thick-and-thin");

        // From inside the top half out to the middle of the thick outline: paint, then line, never the page.
        const QPointF edge = doc->strokes()[2].path.pointAtPercent(0.7);
        const QPointF inward = (QPointF(400, 300) - edge) / 150;
        QVERIFY(edge.y() < 290);
        for (double d = 0; d < 12; d += 0.1) {
            const QColor c = pixelAt(edge + inward * d);
            QVERIFY2(c.green() < 60 && c.blue() < 80, qPrintable(QString("page shows %1 units in").arg(d)));
        }
        // Across the thin line the two colours meet under it and neither shows on the wrong side.
        QCOMPARE(pixelAt({400, 296}), Paint);
        QCOMPARE(pixelAt({400, 304}), QColor(60, 90, 220));
        canvas->zoomAt(canvas->toScreen({257, 300}), 10);
        shot("bucket-8-thick-and-thin-close");
    }

    void edgeStaysHiddenWhenZoomedRightIn()
    {
        drag(canvas, circle({300, 300}, 80));
        canvas->setTool(Tool::Bucket);
        canvas->settings.fillColor = Paint;
        click(canvas, {300, 300});
        const QPointF edge = doc->strokes()[1].path.pointAtPercent(0.4);
        const QPointF inward = (QPointF(300, 300) - edge) / 80;
        canvas->zoomAt(canvas->toScreen(edge), 60);
        // Walking in from the middle of the line there is only line, then paint: never the page showing.
        for (double d = 0; d < 6; d += 0.05) {
            const QColor c = pixelAt(edge + inward * d);
            QVERIFY2(c.green() < 60, qPrintable(QString("page shows %1 units inside the line").arg(d)));
        }
        QCOMPARE(pixelAt(edge - inward * 2.5), doc->background);
        shot("bucket-4-zoomed");
    }
};
DRIFT_TEST(BucketTests)

#include "test_bucket.moc"
