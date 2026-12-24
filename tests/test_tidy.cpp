// Tidy shapes: what the pencil makes of rough circles, ovals, boxes, triangles and lines, and what it
// must leave alone. These call geo::tidyStroke directly with hand-like strokes (one page unit = one pixel).
#include "harness.h"

#include <QTransform>

namespace {

// A repeatable hand tremor: a few page units of smooth wander, different for every seed.
QPointF shake(double along, int seed, double amount)
{
    return QPointF(std::sin(along * 0.051 + seed * 1.7) + 0.6 * std::sin(along * 0.137 + seed * 0.9),
                   std::cos(along * 0.043 + seed * 2.3) + 0.6 * std::sin(along * 0.171 + seed * 1.1))
           * (amount / 1.6);
}

// Walks a polyline by hand: a point every 2 units, with tremor.
geo::Poly hand(const geo::Poly &corners, int seed = 1, double amount = 2)
{
    geo::Poly out;
    double along = 0;
    for (int i = 0; i + 1 < corners.size(); ++i) {
        const double l = QLineF(corners[i], corners[i + 1]).length();
        const int n = std::max(1, int(l / 2));
        for (int k = 0; k < n; ++k)
            out.append(corners[i] + (corners[i + 1] - corners[i]) * (double(k) / n)
                       + shake(along + l * k / n, seed, amount));
        along += l;
    }
    out.append(corners.last() + shake(along, seed, amount));
    return out;
}

// An arc of an oval from angle a0 to a1 (degrees), tilted by 'tilt' degrees.
geo::Poly arc(QPointF c, double rx, double ry, double a0, double a1, double tilt = 0, int seed = 1,
              double amount = 2)
{
    geo::Poly flat;
    const int n = std::max(8, int(std::abs(a1 - a0) / 360 * 2 * M_PI * std::max(rx, ry) / 2));
    QTransform turn;
    turn.rotate(tilt);
    for (int i = 0; i <= n; ++i) {
        const double a = qDegreesToRadians(a0 + (a1 - a0) * i / n);
        flat.append(c + turn.map(QPointF(rx * std::cos(a), ry * std::sin(a)))
                    + shake(i * 2.0, seed, amount));
    }
    return flat;
}

geo::Poly turned(const geo::Poly &p, QPointF about, double degrees)
{
    QTransform t;
    t.translate(about.x(), about.y());
    t.rotate(degrees);
    t.translate(-about.x(), -about.y());
    return t.map(QPolygonF(p));
}

// Names what came out: "line", "oval", "box", "polygon N" (closed, N corners), "polyline N" (open, N points)
// or "curve".
QString kind(const QPainterPath &path)
{
    bool curves = false;
    for (int i = 0; i < path.elementCount(); ++i)
        curves = curves || path.elementAt(i).isCurveTo();
    const int n = path.elementCount();
    const bool closed = n > 2 && QLineF(path.elementAt(0), path.elementAt(n - 1)).length() < 1e-6;
    if (curves) {
        // An oval is four curves, each the mirror image of the one across the middle.
        bool oval = closed && n == 13;
        for (int i = 0; oval && i < 6; ++i) {
            const QPointF middle = (QPointF(path.elementAt(0)) + QPointF(path.elementAt(6))) / 2;
            oval = QLineF(QPointF(path.elementAt(i)) + QPointF(path.elementAt(i + 6)), middle * 2).length() < 1e-6;
        }
        return oval ? "oval" : "curve";
    }
    if (n == 2)
        return "line";
    if (!closed)
        return QString("polyline %1").arg(n);
    if (n == 5) {
        bool level = true;
        for (int i = 0; i < 4; ++i) {
            const QPointF e = QPointF(path.elementAt(i + 1)) - QPointF(path.elementAt(i));
            level = level && (std::abs(e.x()) < 1e-6 || std::abs(e.y()) < 1e-6);
        }
        if (level)
            return "box";
    }
    return QString("polygon %1").arg(n - 1);
}

QString tidy(const geo::Poly &p) { return kind(geo::tidyStroke(p, 1)); }

geo::Poly boxAt(QRectF r, int startCorner = 0, bool clockwise = true)
{
    const QPointF c[] = {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()};
    geo::Poly out;
    for (int i = 0; i <= 4; ++i)
        out.append(c[((startCorner + (clockwise ? i : -i)) % 4 + 4) % 4]);
    return out;
}

} // namespace

class TidyTests : public QObject {
    Q_OBJECT
private slots:
    void roundThingsBecomeOvals()
    {
        for (double r : {15.0, 30.0, 80.0, 250.0})
            for (int seed : {1, 2, 3})
                QCOMPARE(tidy(arc({300, 300}, r, r, 20.0 * seed, 20.0 * seed + 360, 0, seed)), QString("oval"));
        for (double gap : {-40.0, -20.0, 15.0, 30.0})          // past the start, or short of it
            QCOMPARE(tidy(arc({300, 300}, 80, 80, 0, 360 - gap)), QString("oval"));
    }

    // An oval drawn at a slant used to come out as a diamond or a five-sided shape.
    void leaningOvalsStayOvals()
    {
        for (double ratio : {1.5, 3.0, 6.0}) {
            for (double tilt : {0.0, 10.0, 20.0, 30.0, 45.0, 70.0, 90.0, 135.0}) {
                const geo::Poly drawn = arc({300, 300}, 120, 120 / ratio, 0, 360, tilt);
                const QPainterPath path = geo::tidyStroke(drawn, 1);
                const QByteArray where = QString("1:%1 leaning %2").arg(ratio).arg(tilt).toLatin1();
                QVERIFY2(kind(path) == "oval", where.constData());
                // It lies where it was drawn: every part of the hand's line is close to the neat one.
                const geo::Poly neat = geo::flatten(path, 0.5).first();
                for (const QPointF &q : drawn)
                    QVERIFY2(geo::distanceToPoly(q, neat) < 7, where.constData());
            }
        }
    }

    void boxesTrianglesAndLines()
    {
        for (double w : {60.0, 200.0, 400.0})
            for (double h : {60.0, 200.0})
                for (int start : {0, 2})
                    QCOMPARE(tidy(hand(boxAt({100, 100, w, h}, start, start == 0), start + 1)), QString("box"));
        QCOMPARE(tidy(hand({{200, 100}, {300, 100}, {300, 220}, {100, 220}, {100, 100}, {200, 100}})), QString("box"));
        QCOMPARE(tidy(hand({{100, 100}, {300, 100}, {300, 220}, {100, 220}, {100, 100}, {140, 100}})), QString("box"));
        QCOMPARE(tidy(hand({{100, 100}, {300, 100}, {300, 220}, {100, 220}, {100, 125}})), QString("box"));
        QCOMPARE(tidy(turned(hand(boxAt({100, 100, 200, 120})), {200, 160}, 45)), QString("polygon 4"));
        for (int seed : {1, 2, 3}) {
            QCOMPARE(tidy(hand({{200, 100}, {300, 260}, {100, 260}, {200, 100}}, seed)), QString("polygon 3"));
            QCOMPARE(tidy(hand({{200, 260}, {100, 260}, {200, 100}, {300, 260}, {200, 260}}, seed)), QString("polygon 3"));
            QCOMPARE(tidy(hand({{100, 100}, {400, 130}, {100, 160}, {100, 100}}, seed)), QString("polygon 3"));
            QCOMPARE(tidy(hand({{100, 200}, {400, 200}, {300, 150}, {100, 200}}, seed)), QString("polygon 3"));
        }
        for (double l : {14.0, 30.0, 100.0, 500.0})
            for (double angle : {0.0, 33.0, 90.0})
                QCOMPARE(tidy(turned(hand({{100, 300}, {100 + l, 300}}, 2), {100, 300}, angle)), QString("line"));
        QCOMPARE(tidy(hand({{100, 300}, {500, 300}}, 3, 4)), QString("line"));
    }

    // An open curve used to be chopped into four or five straight pieces.
    void sweepingCurvesStayCurves()
    {
        QCOMPARE(tidy(arc({300, 300}, 150, 150, 0, 90)), QString("curve"));      // a quarter turn
        QCOMPARE(tidy(arc({300, 300}, 150, 150, 0, 180)), QString("curve"));     // half a circle
        QCOMPARE(tidy(arc({300, 300}, 150, 150, 180, 0)), QString("curve"));     // the other way round
        QCOMPARE(tidy(arc({300, 300}, 150, 60, 20, 160)), QString("curve"));     // a smile
        geo::Poly u = hand({{100, 100}, {100, 250}});
        u += arc({170, 250}, 70, 70, 180, 0);
        u += hand({{240, 250}, {240, 100}});
        QCOMPARE(tidy(u), QString("curve"));
        // The neat curve follows the hand.
        const geo::Poly drawn = arc({300, 300}, 150, 150, 0, 180);
        const geo::Poly neat = geo::flatten(geo::tidyStroke(drawn, 1), 0.5).first();
        for (const QPointF &q : drawn)
            QVERIFY(geo::distanceToPoly(q, neat) < 6);
    }

    // Lines with real corners are still straightened, and other shapes are not mistaken for ovals or boxes.
    void cornersAndOddShapes()
    {
        QCOMPARE(tidy(hand({{100, 100}, {100, 300}, {250, 300}})), QString("polyline 3"));                 // L
        QCOMPARE(tidy(hand({{100, 100}, {180, 300}, {260, 100}})), QString("polyline 3"));                 // V
        QCOMPARE(tidy(hand({{100, 100}, {260, 100}, {100, 300}, {260, 300}})), QString("polyline 4"));     // Z
        QCOMPARE(tidy(hand({{100, 100}, {150, 200}, {200, 100}, {250, 200}, {300, 100}, {350, 200}, {400, 100}})),
                 QString("polyline 7"));
        QCOMPARE(tidy(hand({{100, 100}, {100, 300}, {250, 300}, {250, 100}}, 1, 0)), QString("polyline 4"));  // a square U
        QCOMPARE(tidy(hand({{300, 150}, {420, 300}, {300, 450}, {180, 300}, {300, 150}})), QString("polygon 4"));
        // Gentle corners with straight sides between them stay straight.
        for (int seed : {1, 2, 3}) {
            QVERIFY(tidy(hand({{100, 250}, {180, 170}, {320, 170}, {400, 250}}, seed)).startsWith("polyline"));
            QVERIFY(tidy(hand({{100, 300}, {100, 220}, {170, 150}, {270, 150}, {340, 220}}, seed))
                             .startsWith("polyline"));
        }
        // Leaning boxes and triangles are not taken for leaning ovals.
        for (double tilt : {20.0, 30.0, 60.0})
            for (double h : {80.0, 150.0, 200.0}) {
                QCOMPARE(tidy(turned(hand(boxAt({100, 100, 200, h})), {200, 160}, tilt)), QString("polygon 4"));
                QCOMPARE(tidy(turned(hand({{200, 100}, {300, 100 + h}, {100, 100 + h}, {200, 100}}), {200, 160}, tilt)),
                         QString("polygon 3"));
            }
        geo::Poly heart, eight, spiral;
        for (int i = 0; i <= 300; ++i) {
            const double a = i * 2 * M_PI / 300;
            heart.append(QPointF(300 + 96 * std::pow(std::sin(a), 3),
                                 300 - 6 * (13 * std::cos(a) - 5 * std::cos(2 * a) - 2 * std::cos(3 * a) - std::cos(4 * a))));
            eight.append(QPointF(300 + 80 * std::sin(2 * a), 300 + 140 * std::sin(a)));
            spiral.append(QPointF(300, 300) + QPointF(std::cos(i * 0.05), std::sin(i * 0.05)) * (10 + i * 0.3));
        }
        QCOMPARE(tidy(heart), QString("curve"));
        QCOMPARE(tidy(eight), QString("curve"));
        QCOMPARE(tidy(spiral), QString("curve"));
    }
};

DRIFT_TEST(TidyTests)
#include "test_tidy.moc"
