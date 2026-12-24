// How the pencil's three styles treat hand-drawn lines: noisy, small, closed, cornered, and at deep zoom.
#include "harness.h"

#include <QPainter>

namespace {

// A repeatable stand-in for an unsteady hand: values in -1..1.
double jitter(int i, int salt)
{
    unsigned x = unsigned(i) * 2654435761u + unsigned(salt) * 40503u;
    x ^= x >> 13;
    x *= 2246822519u;
    x ^= x >> 16;
    return (x % 2001) / 1000.0 - 1.0;
}

geo::Poly shaky(const geo::Poly &ideal, double amount, int salt)
{
    geo::Poly out = ideal;
    for (int i = 1; i + 1 < out.size(); ++i)
        out[i] += QPointF(jitter(i, salt), jitter(i, salt + 7)) * amount;
    return out;
}

geo::Poly arc(QPointF centre, double r, double fromDeg, double toDeg, int count)
{
    geo::Poly out;
    for (int i = 0; i <= count; ++i) {
        const double a = qDegreesToRadians(fromDeg + (toDeg - fromDeg) * i / count);
        out.append(centre + QPointF(std::cos(a), std::sin(a)) * r);
    }
    return out;
}

geo::Poly segments(const geo::Poly &corners, double step)
{
    geo::Poly out{corners.first()};
    for (int c = 1; c < corners.size(); ++c) {
        const int n = std::max(1, int(QLineF(corners[c - 1], corners[c]).length() / step));
        for (int i = 1; i <= n; ++i)
            out.append(corners[c - 1] + (corners[c] - corners[c - 1]) * (double(i) / n));
    }
    return out;
}

geo::Poly scaled(const geo::Poly &p, double by)
{
    geo::Poly out;
    for (const QPointF &q : p)
        out.append(q * by);
    return out;
}

double farthest(const QPainterPath &path, const geo::Poly &from, double tolerance)
{
    double worst = 0;
    for (const geo::Poly &poly : geo::flatten(path, tolerance))
        for (const QPointF &q : poly)
            worst = std::max(worst, geo::distanceToPoly(q, from));
    return worst;
}

double nearest(const QPainterPath &path, QPointF to, double tolerance)
{
    double best = 1e300;
    for (const geo::Poly &poly : geo::flatten(path, tolerance))
        best = std::min(best, geo::distanceToPoly(to, poly));
    return best;
}

// The sharpest change of direction between neighbouring pieces of a path, in degrees.
double sharpestJoin(const QPainterPath &path, bool wrap)
{
    double worst = 0;
    for (const geo::Chain &chain : geo::toChains(path)) {
        const int n = int(chain.size());
        for (int i = 0; i < (wrap ? n : n - 1); ++i) {
            const geo::Cubic &a = chain[i], &b = chain[(i + 1) % n];
            const QLineF in(a.p2 == a.p3 ? a.p0 : a.p2, a.p3), out(b.p0, b.p1 == b.p0 ? b.p3 : b.p1);
            double turn = std::abs(in.angleTo(out));
            if (turn > 180)
                turn = 360 - turn;
            worst = std::max(worst, turn);
        }
    }
    return worst;
}

bool hasCurve(const QPainterPath &path)
{
    for (int i = 0; i < path.elementCount(); ++i)
        if (path.elementAt(i).isCurveTo())
            return true;
    return false;
}

} // namespace

class SmoothingTests : public QObject {
    Q_OBJECT
private slots:
    void closedLoopsDoNotShowWhereTheyJoin()
    {
        geo::Poly loop = shaky(arc({100, 80}, 55, 100, 460, 110), 1.0, 3);
        loop.last() = loop.first();
        QVERIFY2(sharpestJoin(geo::smoothStroke(loop, 50, 1), true) < 12,
                 qPrintable(QString::number(sharpestJoin(geo::smoothStroke(loop, 50, 1), true))));
        QVERIFY(sharpestJoin(geo::smoothStroke(loop, 0, 1), true) < 12);
        QVERIFY(farthest(geo::smoothStroke(loop, 50, 1), arc({100, 80}, 55, 0, 360, 90), 0.2) < 4);
        // The same far zoomed in.
        QVERIFY(sharpestJoin(geo::smoothStroke(scaled(loop, 1e-4), 50, 1e-4), true) < 12);

        // A box begun in the middle of a side: the join vanishes, the four corners stay sharp.
        const geo::Poly corners{{100, 40}, {160, 40}, {160, 120}, {40, 120}, {40, 40}, {100, 40}};
        const QPainterPath box = geo::smoothStroke(shaky(segments(corners, 2), 0.6, 4), 50, 1);
        for (int i = 1; i < 5; ++i)
            QVERIFY2(nearest(box, corners[i], 0.2) < 2.5, qPrintable(QString::number(i)));
        QVERIFY(nearest(box, {100, 40}, 0.2) < 4);
        QCOMPARE(geo::toChains(box).size(), 1);
        QVERIFY(geo::isClosed(geo::toChains(box)[0]));
        int sharp = 0;
        const geo::Chain chain = geo::toChains(box)[0];
        for (int i = 0; i < chain.size(); ++i) {
            QPainterPath pair;
            geo::appendChain(pair, {chain[i], chain[(i + 1) % chain.size()]});
            sharp += sharpestJoin(pair, false) > 45;
        }
        QCOMPARE(sharp, 4);

        // A drop that ends in a point keeps its point.
        geo::Poly drop = segments({{100, 20}, {70, 90}}, 2) + arc({100, 100}, 31.6, 198, -18, 60)
                         + segments({{130, 90}, {100, 20}}, 2);
        QVERIFY(sharpestJoin(geo::smoothStroke(drop, 50, 1), true) > 30);

        // Also when the hand began half way down one side, not at the point.
        geo::Poly side = drop.mid(20, drop.size() - 21) + drop.mid(0, 21);
        for (int amount : {0, 50}) {
            const QPainterPath made = geo::smoothStroke(side, amount, 1);
            QVERIFY2(sharpestJoin(made, true) > 30, qPrintable(QString::number(sharpestJoin(made, true))));
            QVERIFY2(nearest(made, {100, 20}, 0.2) < 2.5, qPrintable(QString::number(nearest(made, {100, 20}, 0.2))));
        }
    }

    void tidyKeepsBendsRound()
    {
        const geo::Poly ideal = arc({100, 150}, 110, 200, 340, 220);
        const QPainterPath bend = geo::tidyStroke(shaky(ideal, 1.3, 1), 1);
        QVERIFY(hasCurve(bend));
        QVERIFY(sharpestJoin(bend, false) < 12);
        QVERIFY(farthest(bend, ideal, 0.2) < 3);
        QVERIFY(hasCurve(geo::tidyStroke(scaled(shaky(ideal, 1.3, 1), 1e-4), 1e-4)));

        geo::Poly wave;                        // crests of about 40 px radius; much tighter ones can still kink
        for (int i = 0; i <= 360; ++i)
            wave.append(QPointF(10 + i, 160 + 80 * std::sin(i / 56.0)));
        QVERIFY(sharpestJoin(geo::tidyStroke(shaky(wave, 1.0, 5), 1), false) < 12);

        // A straight run into a bend: one of each, meeting where the hand left the straight.
        const QPainterPath hook = geo::tidyStroke(
            shaky(segments({{30, 30}, {150, 30}}, 2) + arc({150, 70}, 40, -90, 90, 50), 0.8, 15), 1);
        QVERIFY(hasCurve(hook));
        QVERIFY(farthest(hook, segments({{30, 30}, {150, 30}}, 2) + arc({150, 70}, 40, -90, 90, 50), 0.2) < 5);
        QCOMPARE(geo::toChains(hook).size(), 1);
    }

    void tidyKeepsCornersSharp()
    {
        const geo::Poly zigzag{{15, 120}, {50, 30}, {85, 125}, {120, 30}, {155, 125}, {190, 35}};
        const QPainterPath zig = geo::tidyStroke(shaky(segments(zigzag, 2), 0.8, 9), 1);
        QVERIFY(!hasCurve(zig));
        QCOMPARE(zig.elementCount(), 6);
        const geo::Poly house{{40, 130}, {40, 60}, {100, 20}, {160, 60}, {160, 130}};
        for (int salt = 13; salt < 19; ++salt) {
            const QPainterPath h = geo::tidyStroke(shaky(segments(house, 2), 0.9, salt), 1);
            QVERIFY2(!hasCurve(h), qPrintable(QString::number(salt)));
            QCOMPARE(h.elementCount(), 5);
        }
        // An open, wide-angled bend made of two straight strokes stays two lines.
        const QPainterPath wide = geo::tidyStroke(shaky(segments({{20, 100}, {110, 80}, {200, 100}}, 2), 0.8, 2), 1);
        QVERIFY(!hasCurve(wide));
        QCOMPARE(wide.elementCount(), 3);
    }

    // Every kind of line side by side, for looking at: grey is the hand, then Tidy, Smooth, As drawn.
    void gallery()
    {
        const QString folder = qEnvironmentVariable("DRIFTLINE_SHOTS");
        if (folder.isEmpty())
            QSKIP("set DRIFTLINE_SHOTS to draw the gallery");
        struct Sample { const char *name; geo::Poly trail; double pixel; };
        geo::Poly loop = shaky(arc({100, 80}, 55, 100, 460, 110), 1.2, 3);
        loop.last() = loop.first();
        geo::Poly wave;
        for (int i = 0; i <= 180; ++i)
            wave.append(QPointF(10 + i, 80 + 40 * std::sin(i / 28.0)));
        geo::Poly fast;
        for (int i = 0; i <= 9; ++i)
            fast.append(QPointF(10 + i * 20, 80 + 45 * std::sin(i / 1.4)));
        geo::Poly spiral;
        for (int i = 0; i <= 260; ++i)
            spiral.append(QPointF(100, 80) + QPointF(std::cos(i / 14.0), std::sin(i / 14.0)) * (6 + i * 0.25));
        const geo::Poly zigzag = segments({{15, 120}, {50, 30}, {85, 125}, {120, 30}, {155, 125}, {190, 35}}, 2);
        const geo::Poly smallV = segments({{90, 70}, {96, 84}, {103, 70}}, 1);
        const geo::Poly smallM = segments({{85, 90}, {89, 72}, {95, 86}, {101, 72}, {105, 90}}, 1);
        const QVector<Sample> samples = {
            {"slow shaky arc", shaky(arc({100, 150}, 110, 200, 340, 220), 1.3, 1), 1},
            {"shaky closed loop", loop, 1},
            {"wave", shaky(wave, 1.0, 5), 1},
            {"fast, few points", fast, 1},
            {"zigzag", shaky(zigzag, 0.8, 9), 1},
            {"spiral", shaky(spiral, 0.7, 11), 1},
            {"tiny V (x4)", smallV, 1},
            {"tiny M (x4)", smallM, 1},
            {"house", shaky(segments({{40, 130}, {40, 60}, {100, 20}, {160, 60}, {160, 130}}, 2), 0.9, 13), 1},
            {"hook", shaky(segments({{30, 30}, {150, 30}}, 2) + arc({150, 70}, 40, -90, 90, 50), 0.8, 15), 1},
            {"deep zoom arc", scaled(shaky(arc({100, 150}, 110, 200, 340, 220), 1.3, 1), 1e-4), 1e-4},
            {"huge wave", scaled(shaky(wave, 1.0, 5), 40), 1},
        };
        const int cellW = 220, cellH = 170;
        QImage image(cellW * 4, cellH * int(samples.size()), QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing);
        for (int row = 0; row < samples.size(); ++row) {
            const Sample &s = samples[row];
            const QPainterPath made[3] = {geo::tidyStroke(s.trail, s.pixel), geo::smoothStroke(s.trail, 50, s.pixel),
                                          geo::inkStroke(s.trail, s.pixel)};
            QRectF box = QPolygonF(s.trail).boundingRect();
            const double fit = std::min({(cellW - 30) / std::max(box.width(), 1e-9),
                                         (cellH - 40) / std::max(box.height(), 1e-9), 4.0 / s.pixel});
            for (int col = 0; col < 4; ++col) {
                p.save();
                p.translate(col * cellW + 15, row * cellH + 28);
                p.scale(fit, fit);
                p.translate(-box.topLeft());
                QPen pen(col ? QColor(20, 30, 60) : QColor(150, 150, 150), 0);
                pen.setWidthF(col ? 1.6 / fit : 1 / fit);
                p.setPen(pen);
                if (col == 0)
                    p.drawPolyline(QPolygonF(s.trail));
                else
                    p.drawPath(made[col - 1]);
                p.restore();
                p.setPen(Qt::darkRed);
                p.drawText(col * cellW + 6, row * cellH + 14,
                           col == 0 ? QString(s.name)
                                    : QString("%1: %2 el").arg(QStringList{"Tidy", "Smooth", "As drawn"}[col - 1])
                                          .arg(made[col - 1].elementCount()));
            }
        }
        p.end();
        QVERIFY(image.save(folder + "/smoothing-gallery.png"));
    }
};
DRIFT_TEST(SmoothingTests)
#include "test_smoothing.moc"
