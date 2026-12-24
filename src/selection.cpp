#include "selection.h"

#include <QLineF>
#include <QtMath>
#include <algorithm>
#include <array>
#include <cmath>

namespace sel {
namespace {

// A join where the outline turns by more than this is a corner; gentler joins are part of a curve.
const double CornerTurn = qDegreesToRadians(30.0);

double dot(QPointF a, QPointF b) { return a.x() * b.x() + a.y() * b.y(); }
double len(QPointF a) { return std::hypot(a.x(), a.y()); }
QPointF unit(QPointF a) { const double l = len(a); return l > 0 ? a / l : QPointF(0, 0); }

struct Near {
    double t = 0;
    double distance = 1e300;
};

// The closest point of a curve: a coarse walk along it, then closing in around the best step.
Near nearest(const geo::Cubic &c, QPointF point)
{
    const int steps = 32;
    int best = 0;
    double bestDistance = 1e300;
    for (int i = 0; i <= steps; ++i) {
        const double d = len(c.at(double(i) / steps) - point);
        if (d < bestDistance) {
            bestDistance = d;
            best = i;
        }
    }
    double lo = std::max(0.0, (best - 1.0) / steps), hi = std::min(1.0, (best + 1.0) / steps);
    for (int round = 0; round < 40; ++round) {
        const double a = lo + (hi - lo) / 3, b = hi - (hi - lo) / 3;
        if (len(c.at(a) - point) < len(c.at(b) - point))
            hi = b;
        else
            lo = a;
    }
    const double t = (lo + hi) / 2;
    return {t, len(c.at(t) - point)};
}

// A curve never leaves the box around its four points, so most curves are ruled out cheaply.
bool outOfReach(const geo::Cubic &c, QPointF point, double reach)
{
    const auto [minX, maxX] = std::minmax({c.p0.x(), c.p1.x(), c.p2.x(), c.p3.x()});
    const auto [minY, maxY] = std::minmax({c.p0.y(), c.p1.y(), c.p2.y(), c.p3.y()});
    return point.x() < minX - reach || point.x() > maxX + reach || point.y() < minY - reach
           || point.y() > maxY + reach;
}

bool outlineWithin(const QPainterPath &path, QPointF point, double reach)
{
    for (const geo::Chain &chain : geo::toChains(path))
        for (const geo::Cubic &c : chain)
            if (!outOfReach(c, point, reach) && nearest(c, point).distance <= reach)
                return true;
    return false;
}

bool segmentTouches(QPointF a, QPointF b, const QRectF &box)
{
    if (box.contains(a) || box.contains(b))
        return true;
    const QPointF corners[] = {box.topLeft(), box.topRight(), box.bottomRight(), box.bottomLeft()};
    for (int i = 0; i < 4; ++i)
        if (QLineF(a, b).intersects(QLineF(corners[i], corners[(i + 1) % 4])) == QLineF::BoundedIntersection)
            return true;
    return false;
}

bool lineTouches(const QPainterPath &path, const QRectF &box)
{
    // Fine enough that a box never catches a curve it visibly misses.
    const double tolerance = std::max((box.width() + box.height()) / 400, 1e-6);
    for (const geo::Poly &poly : geo::flatten(path, tolerance))
        for (int i = 0; i + 1 < poly.size(); ++i)
            if (segmentTouches(poly[i], poly[i + 1], box))
                return true;
    return false;
}

// The direction a curve sets off in, and the direction it arrives in.
QPointF leaving(const geo::Cubic &c)
{
    for (QPointF q : {c.p1, c.p2, c.p3})
        if (len(q - c.p0) > 1e-9)
            return unit(q - c.p0);
    return {};
}

QPointF arriving(const geo::Cubic &c)
{
    for (QPointF q : {c.p2, c.p1, c.p0})
        if (len(c.p3 - q) > 1e-9)
            return unit(c.p3 - q);
    return {};
}

int joinCount(const geo::Chain &chain) { return geo::isClosed(chain) ? chain.size() : chain.size() + 1; }
QPointF joinPoint(const geo::Chain &chain, int k) { return k < chain.size() ? chain[k].p0 : chain.last().p3; }

// A join is a corner when the outline turns sharply there, or simply stops.
bool isCorner(const geo::Chain &chain, int k)
{
    if (!geo::isClosed(chain) && (k == 0 || k == chain.size()))
        return true;
    const geo::Cubic &before = chain[(k + chain.size() - 1) % chain.size()];
    return dot(arriving(before), leaving(chain[k])) < std::cos(CornerTurn);
}

// The end of a curve follows its join: a straight piece stays straight, a curve keeps its direction there.
void moveEnd(geo::Cubic &c, bool start, QPointF to)
{
    if (c.isStraight()) {
        c = start ? geo::Cubic::line(to, c.p3) : geo::Cubic::line(c.p0, to);
    } else if (start) {
        c.p1 += to - c.p0;
        c.p0 = to;
    } else {
        c.p2 += to - c.p3;
        c.p3 = to;
    }
}

void moveJoin(geo::Chain &chain, int k, QPointF to)
{
    const bool closed = geo::isClosed(chain);
    const int count = chain.size();
    if (k < count)
        moveEnd(chain[k], true, to);
    if (k > 0)
        moveEnd(chain[k - 1], false, to);
    else if (closed)
        moveEnd(chain[count - 1], false, to);
}

double length(const geo::Cubic &c)
{
    double total = 0;
    QPointF last = c.p0;
    for (int i = 1; i <= 16; ++i) {
        const QPointF next = c.at(i / 16.0);
        total += len(next - last);
        last = next;
    }
    return total;
}

// How far along a curve (0..1) a given length of it reaches.
double paramAtLength(const geo::Cubic &c, double want)
{
    double lo = 0, hi = 1;
    for (int round = 0; round < 30; ++round) {
        const double mid = (lo + hi) / 2;
        (length(c.sub(0, mid)) < want ? lo : hi) = mid;
    }
    return (lo + hi) / 2;
}

// The curves that bend together when one of them is pulled: everything up to the nearest corner each
// way, in order. A closed outline with no corner anywhere is held at the far side from the pull.
QVector<int> runAround(const geo::Chain &chain, int index, double t)
{
    const int count = chain.size();
    const bool closed = geo::isClosed(chain);
    QVector<int> run{index};
    while (run.size() < count && !isCorner(chain, run.first()))
        run.prepend((run.first() + count - 1) % count);
    while (run.size() < count && !isCorner(chain, closed ? (run.last() + 1) % count : run.last() + 1))
        run.append((run.last() + 1) % count);
    if (!closed || isCorner(chain, run.first()))
        return run;

    double total = 0;
    for (const geo::Cubic &c : chain)
        total += length(c);
    int last = index;                // the run will end with the curve that stops nearest to half way round
    double walked = length(chain[index].sub(t, 1)), nearest = 1e300;
    for (int i = 0, k = index; i < count; ++i, k = (k + 1) % count, walked += length(chain[k])) {
        if (std::abs(walked - total / 2) < nearest) {
            nearest = std::abs(walked - total / 2);
            last = k;
        }
    }
    for (int i = 0; i < count; ++i)
        run[i] = (last + 1 + i) % count;
    return run;
}

// Pulls a point of the outline to `target`. The whole smooth run around it follows, most at the pull
// and not at all at the ends of the run, and every smooth join in it stays smooth.
void bend(geo::Chain &chain, int index, double t, QPointF target)
{
    const QVector<int> run = runAround(chain, index, t);
    const bool ring = geo::isClosed(chain) && !isCorner(chain, run.first());
    QVector<double> starts{0};       // how far along the run each curve begins, then the whole length
    for (int i : run)
        starts.append(starts.last() + length(chain[i]));
    const double total = starts.last();
    int held = run.indexOf(index);
    const double grabbed = starts[held] + length(chain[index].sub(0, t));
    // Close to an end one handle would have to fly far away to reach the pointer, so the curve is
    // held a little further in instead.
    const double peak = qBound(0.2 * total, grabbed, 0.8 * total);
    const int grabHeld = held;
    const double grabT = t;
    if (peak != grabbed) {
        held = 0;
        while (starts[held + 1] < peak)
            ++held;
        t = paramAtLength(chain[run[held]], peak - starts[held]);
    }

    // How closely a point at a given length along the run follows the pull, and how fast that changes.
    // A ring eases in from its fixed point so no corner appears there; otherwise the ends are corners already.
    struct Follow {
        double weight, slope;
    };
    const auto follow = [&](double at) -> Follow {
        const bool before = at <= peak;
        const double span = before ? peak : total - peak;
        const double x = (before ? at : total - at) / span, sign = before ? 1 : -1;
        if (ring)
            return {x * x * (3 - 2 * x), sign * 6 * x * (1 - x) / span};
        return {x * (2 - x), sign * 2 * (1 - x) / span};
    };
    // Handles beside a join follow it along the same slope, which is what keeps a smooth join smooth.
    QVector<std::array<double, 4>> weights;
    for (int k = 0; k < run.size(); ++k) {
        const geo::Cubic &c = chain[run[k]];
        const Follow a = follow(starts[k]), b = follow(starts[k + 1]);
        weights.append(std::array<double, 4>{a.weight, a.weight + a.slope * len(c.p1 - c.p0),
                                             b.weight - b.slope * len(c.p3 - c.p2), b.weight});
    }
    const std::array<double, 4> &w = weights[grabHeld];
    const double s = 1 - grabT, u = grabT;
    const double reached = w[0] * s * s * s + 3 * w[1] * s * s * u + 3 * w[2] * s * u * u + w[3] * u * u * u;
    if (total <= 0 || reached < 1e-9)
        return;
    // The point grabbed is what follows the pointer. Right at an end it barely moves, so the pull is limited.
    const QPointF pull = (target - chain[run[grabHeld]].at(grabT)) / std::max(reached, 0.25);
    for (int k = 0; k < run.size(); ++k) {
        geo::Cubic &c = chain[run[k]];
        c.p0 += pull * weights[k][0];
        c.p1 += pull * weights[k][1];
        c.p2 += pull * weights[k][2];
        c.p3 += pull * weights[k][3];
    }
}

Frame changed(const Frame &frame, const QVector<int> &which, const QTransform &matrix)
{
    Frame out = frame;
    for (int i : which)
        out[i] = transformed(frame[i], matrix);
    return out;
}

} // namespace

int shapeAt(const Frame &frame, QPointF point, double tolerance)
{
    for (int i = frame.size() - 1; i >= 0; --i) {
        const Stroke &s = frame[i];
        const double reach = s.fill ? tolerance : tolerance + s.width / 2;
        if (!s.path.controlPointRect().adjusted(-reach, -reach, reach, reach).contains(point))
            continue;
        if ((s.fill && s.path.contains(point)) || outlineWithin(s.path, point, reach))
            return i;
    }
    return -1;
}

QVector<int> shapesTouching(const Frame &frame, const QRectF &box)
{
    QVector<int> found;
    for (int i = 0; i < frame.size(); ++i) {
        const Stroke &s = frame[i];
        const double half = s.fill ? 0 : s.width / 2;
        if (s.fill ? s.path.intersects(box) : lineTouches(s.path, box.adjusted(-half, -half, half, half)))
            found.append(i);
    }
    return found;
}

Grab grabAt(const QPainterPath &path, QPointF point, double tolerance)
{
    const QVector<geo::Chain> chains = geo::toChains(path);
    Grab grab;
    double closest = tolerance;
    for (int c = 0; c < chains.size(); ++c) {
        for (int k = 0; k < joinCount(chains[c]); ++k) {
            const QPointF join = joinPoint(chains[c], k);
            if (isCorner(chains[c], k) && len(join - point) <= closest) {
                closest = len(join - point);
                grab = {Grab::Corner, c, k, 0, join};
            }
        }
    }
    if (grab.kind == Grab::Corner)      // a corner wins over the curves that meet at it
        return grab;
    for (int c = 0; c < chains.size(); ++c) {
        for (int i = 0; i < chains[c].size(); ++i) {
            if (outOfReach(chains[c][i], point, closest))
                continue;
            const Near spot = nearest(chains[c][i], point);
            if (spot.distance <= closest) {
                closest = spot.distance;
                grab = {Grab::Bend, c, i, spot.t, chains[c][i].at(spot.t)};
            }
        }
    }
    return grab;
}

QPainterPath reshaped(const QPainterPath &path, const Grab &grab, QPointF target)
{
    QVector<geo::Chain> chains = geo::toChains(path);
    if (grab.kind == Grab::None || grab.chain >= chains.size() || grab.index > chains[grab.chain].size())
        return path;
    geo::Chain &chain = chains[grab.chain];
    if (grab.kind == Grab::Corner)
        moveJoin(chain, grab.index, target);
    else if (grab.index < chain.size())
        bend(chain, grab.index, grab.t, target);
    QPainterPath out = geo::toPath(chains);
    out.setFillRule(path.fillRule());
    return out;
}

Frame mapped(const Frame &frame, const QVector<int> &which, const QTransform &matrix)
{
    return changed(frame, which, matrix);
}

Frame moved(const Frame &frame, const QVector<int> &which, QPointF by)
{
    return changed(frame, which, QTransform::fromTranslate(by.x(), by.y()));
}

Frame scaled(const Frame &frame, const QVector<int> &which, QPointF fixed, double sx, double sy)
{
    return changed(frame, which, QTransform::fromTranslate(-fixed.x(), -fixed.y()) * QTransform::fromScale(sx, sy)
                                     * QTransform::fromTranslate(fixed.x(), fixed.y()));
}

QRectF bounds(const Frame &frame, const QVector<int> &which)
{
    QRectF box;
    for (int i : which)
        box |= frame[i].path.boundingRect();
    return box;
}

} // namespace sel
