#include "brushstroke.h"

#include "geometry.h"

#include <QtMath>
#include <algorithm>
#include <cmath>
#include <numeric>

namespace brush {
namespace {

constexpr int MaxPoints = 4000;      // along the middle of one mark
constexpr double MaxLean = 0.8;      // a mark cannot widen faster than this per unit of travel
constexpr double FoldReach = 3.2;    // in half-widths of the mark: just over half a turn (pi)

double len(QPointF a) { return std::hypot(a.x(), a.y()); }

// The middle of the mark, evenly spaced, with half the width at each point.
struct Spine {
    geo::Poly c;
    QVector<double> r;
};

struct RimPoint {
    QPointF p;
    int owner;       // the spine point whose circle it lies on
};

double trailLength(const Trail &trail)
{
    double total = 0;
    for (int i = 1; i < trail.size(); ++i)
        total += len(trail[i].pos - trail[i - 1].pos);
    return total;
}

Spine resample(const Trail &trail, double total, double spacing, double thinnest)
{
    const int count = qBound(1, int(std::ceil(total / spacing)), MaxPoints);
    Spine s;
    int seg = 1;
    double before = 0, span = len(trail[1].pos - trail[0].pos);
    for (int k = 0; k <= count; ++k) {
        const double want = total * k / count;
        while (seg < trail.size() - 1 && before + span < want) {
            before += span;
            ++seg;
            span = len(trail[seg].pos - trail[seg - 1].pos);
        }
        const double t = span > 0 ? qBound(0.0, (want - before) / span, 1.0) : 0;
        const Sample &a = trail[seg - 1], &b = trail[seg];
        s.c.append(a.pos + (b.pos - a.pos) * t);
        s.r.append(std::max((a.width + (b.width - a.width) * t) / 2, thinnest));
    }
    return s;
}

void smooth(Spine &s, int passes)
{
    for (int pass = 0; pass < passes; ++pass) {
        const Spine before = s;
        for (int i = 1; i + 1 < s.c.size(); ++i) {
            s.c[i] = (before.c[i - 1] + before.c[i] * 2 + before.c[i + 1]) / 4;
            s.r[i] = (before.r[i - 1] + before.r[i] * 2 + before.r[i + 1]) / 4;
        }
    }
}

// A thin part that lies wholly inside a fat part next to it counts as that fat: the paint is the same, and
// a heavy dab that began lightly (as every pen stroke does) is not thinned down to its first touch.
void swallow(Spine &s)
{
    for (int i = 1; i < s.c.size(); ++i)
        s.r[i] = std::max(s.r[i], s.r[i - 1] - len(s.c[i] - s.c[i - 1]));
    for (int i = s.c.size() - 2; i >= 0; --i)
        s.r[i] = std::max(s.r[i], s.r[i + 1] - len(s.c[i] - s.c[i + 1]));
}

// Where the width jumps faster than the mark travels, the fat part would swallow the thin part whole.
// Thinning the fat part into a taper keeps both sides of the outline well defined.
void taper(Spine &s)
{
    for (int i = 1; i < s.c.size(); ++i)
        s.r[i] = std::min(s.r[i], s.r[i - 1] + MaxLean * len(s.c[i] - s.c[i - 1]));
    for (int i = s.c.size() - 2; i >= 0; --i)
        s.r[i] = std::min(s.r[i], s.r[i + 1] + MaxLean * len(s.c[i] - s.c[i + 1]));
}

// Every point the outline might pass through, in order: up one side, round the far end, back down
// the other side and round the near end. Each lies on the circle around one spine point.
QVector<RimPoint> rim(const Spine &s)
{
    const int n = s.c.size(), end = n - 1;
    QVector<double> heading(end);    // the direction of each step along the spine, as an angle
    QVector<double> stride(end);
    for (int i = 0; i < end; ++i) {
        const QPointF d = s.c[i + 1] - s.c[i];
        stride[i] = len(d);
        heading[i] = stride[i] > 0 ? std::atan2(d.y(), d.x()) : (i ? heading[i - 1] : 0.0);
    }
    QVector<RimPoint> out;
    out.reserve(2 * n + 80);
    const double fine = qDegreesToRadians(10.0);
    auto add = [&](int i, double angle) {
        out.append({s.c[i] + QPointF(std::cos(angle), std::sin(angle)) * s.r[i], i});
    };
    // Points round spine point i between two angles, not counting the angles themselves.
    auto arc = [&](int i, double from, double to) {
        const int steps = int(std::ceil(std::abs(to - from) / fine));
        for (int k = 1; k < steps; ++k)
            add(i, from + (to - from) * k / steps);
    };
    // One side of the mark at spine point i: a single point where the mark runs on smoothly, and a
    // fan round the point where it turns sharply, which rounds the outside of the turn.
    // Returns the angle from the direction of travel at which the side touches the circle.
    auto side = [&](int i, double sign) {
        const int a = std::max(i - 1, 0), b = std::min(i, end - 1);
        const double turn = std::remainder(heading[b] - heading[a], 2 * M_PI);
        const double run = stride[a] + (b > a ? stride[b] : 0.0);
        // Where the mark is widening, the sides touch a little behind the middle of the circle.
        const double touch = std::acos(run > 0 ? -qBound(-MaxLean, (s.r[b + 1] - s.r[a]) / run, MaxLean) : 0.0);
        const double before = heading[a] + sign * touch, after = before + turn;
        const double first = sign > 0 ? before : after, last = sign > 0 ? after : before;
        if (std::abs(turn) <= fine) {
            add(i, (first + last) / 2);
        } else {
            add(i, first);
            arc(i, first, last);
            add(i, last);
        }
        return touch;
    };
    double touch = 0;
    for (int i = 0; i < n; ++i)
        touch = side(i, 1);
    arc(end, heading[end - 1] + touch, heading[end - 1] - touch);
    for (int i = end; i >= 0; --i)
        touch = side(i, -1);
    arc(0, heading[0] - touch, heading[0] + touch - 2 * M_PI);
    return out;
}

// True for a rim point that lies inside the mark itself, within `reach` spine points of its own.
// On the inside of a tight turn the side folds back on itself like this, and an outline that
// followed the fold would have notches and holes.
bool buried(const Spine &s, const RimPoint &q, int reach, double pixel)
{
    const int from = std::max(0, q.owner - reach), to = std::min(int(s.c.size()) - 1, q.owner + reach);
    for (int j = from; j <= to; ++j) {
        const double inside = s.r[j] - std::min(0.05 * s.r[j], 0.2 * pixel);
        const QPointF d = q.p - s.c[j];
        if (j != q.owner && d.x() * d.x() + d.y() * d.y() < inside * inside)
            return true;
    }
    return false;
}

// ---------- merging what overlaps ----------

// The ring of a mark that runs over itself (a loop, a scribble) crosses itself. These cut it at every crossing
// and keep only the pieces with paint on one side and none on the other, which leaves clean outlines: one round
// the outside and one round each real opening, none of them crossing.

struct Crossing {
    double t;      // how far along the segment
    int vertex;
};

double cross(QPointF a, QPointF b) { return a.x() * b.y() - a.y() * b.x(); }

double area(const geo::Poly &loop)
{
    double twice = 0;
    for (int i = 0; i < loop.size(); ++i)
        twice += cross(loop[i] - loop[0], loop[(i + 1) % loop.size()] - loop[0]);
    return twice / 2;
}

// The clean outlines of a closed ring under the winding rule, each without its first point repeated.
// Empty when the ring never crosses itself, and so is clean already.
QVector<geo::Poly> merged(const geo::Poly &ring, double pixel)
{
    const int n = ring.size();
    geo::Poly points = ring;
    // Sides that lie exactly on top of each other (rubbing back and forth) are nudged apart by a hair.
    quint32 noise = 2463534242u;
    auto hair = [&noise, pixel] {
        noise ^= noise << 13;
        noise ^= noise >> 17;
        noise ^= noise << 5;
        return (noise / 4294967295.0 - 0.5) * 2e-4 * pixel;
    };
    for (QPointF &p : points) {
        const double x = hair();
        p += QPointF(x, hair());
    }

    QVector<int> order(n);
    std::iota(order.begin(), order.end(), 0);
    auto left = [&](int i) { return std::min(points[i].x(), points[(i + 1) % n].x()); };
    auto right = [&](int i) { return std::max(points[i].x(), points[(i + 1) % n].x()); };
    std::sort(order.begin(), order.end(), [&](int a, int b) { return left(a) < left(b); });
    QVector<QVector<Crossing>> cuts(n);
    bool crosses = false;
    for (int k = 0; k < n; ++k) {
        const int i = order[k];
        const QPointF a = points[i], r = points[(i + 1) % n] - a;
        const double end = right(i);
        for (int m = k + 1; m < n && left(order[m]) <= end; ++m) {
            const int j = order[m];
            if (j == (i + 1) % n || i == (j + 1) % n)
                continue;
            const QPointF c = points[j], s = points[(j + 1) % n] - c;
            const double den = cross(r, s);
            if (den == 0)
                continue;
            const double t = cross(c - a, s) / den, u = cross(c - a, r) / den;
            if (t < 0 || t >= 1 || u < 0 || u >= 1)
                continue;
            const int vertex = points.size();
            points.append(a + r * t);
            cuts[i].append({t, vertex});
            cuts[j].append({u, vertex});
            crosses = true;
        }
    }
    if (!crosses)
        return {};

    // Which segments reach each horizontal band, so a winding count only looks at those.
    double top = points[0].y(), bottom = top;
    for (const QPointF &p : std::as_const(points)) {
        top = std::min(top, p.y());
        bottom = std::max(bottom, p.y());
    }
    const int bands = qBound(1, n / 8, 1024);
    const double tall = std::max((bottom - top) / bands, 1e-12);
    auto band = [&](double y) { return qBound(0, int((y - top) / tall), bands - 1); };
    QVector<QVector<int>> near(bands);
    for (int i = 0; i < n; ++i) {
        const double y0 = points[i].y(), y1 = points[(i + 1) % n].y();
        for (int b = band(std::min(y0, y1)); b <= band(std::max(y0, y1)); ++b)
            near[b].append(i);
    }

    struct Edge {
        int from, to;
        bool used;
    };
    QVector<Edge> edges;
    QVector<QVector<int>> leaving(points.size());
    for (int i = 0; i < n; ++i) {
        std::sort(cuts[i].begin(), cuts[i].end(), [](const Crossing &a, const Crossing &b) { return a.t < b.t; });
        int from = i;
        for (int k = 0; k <= cuts[i].size(); ++k) {
            const int to = k < cuts[i].size() ? cuts[i][k].vertex : (i + 1) % n;
            const QPointF mid = (points[from] + points[to]) / 2;
            int winding = 0;       // just to the right (greater x) of this piece
            for (int j : std::as_const(near[band(mid.y())])) {
                if (j == i)
                    continue;
                const QPointF a = points[j], b = points[(j + 1) % n];
                if ((a.y() <= mid.y()) == (b.y() <= mid.y()))
                    continue;
                if (a.x() + (b.x() - a.x()) * (mid.y() - a.y()) / (b.y() - a.y()) > mid.x())
                    winding += b.y() > a.y() ? 1 : -1;
            }
            const bool down = points[to].y() > points[from].y();
            const int other = winding + (down ? 1 : -1);      // just to the left of it
            if ((winding == 0) != (other == 0)) {
                // Kept pieces all run the same way round the paint.
                const bool paintRight = winding != 0;
                const Edge e = paintRight == down ? Edge{from, to, false} : Edge{to, from, false};
                leaving[e.from].append(edges.size());
                edges.append(e);
            }
            from = to;
        }
    }

    QVector<geo::Poly> loops;
    for (int first = 0; first < edges.size(); ++first) {
        if (edges[first].used)
            continue;
        geo::Poly loop;
        for (int at = first; at >= 0;) {
            edges[at].used = true;
            loop.append(points[edges[at].from]);
            const QPointF back = points[edges[at].from] - points[edges[at].to];
            // Where outlines meet, the sharpest turn keeps them from crossing over each other.
            int next = -1;
            double best = 10;
            for (int e : std::as_const(leaving[edges[at].to])) {
                if (edges[e].used)
                    continue;
                const QPointF out = points[edges[e].to] - points[edges[e].from];
                double turn = std::atan2(cross(back, out), QPointF::dotProduct(back, out));
                if (turn <= 0)
                    turn += 2 * M_PI;
                if (turn < best) {
                    best = turn;
                    next = e;
                }
            }
            at = next;
        }
        // Specks and pinholes thinner than the eye can see are dropped.
        if (loop.size() >= 3 && std::abs(area(loop)) > 4 * pixel * pixel)
            loops.append(loop);
    }
    return loops;
}

// The curve fitting always breaks where a ring starts, so start each one at its sharpest turn, where a break
// is wanted anyway.
void startAtCorner(geo::Poly &loop, double reach)
{
    const int n = loop.size();
    int best = 0;
    double sharpest = -1;
    for (int i = 0; i < n; ++i) {
        int back = (i + n - 1) % n, ahead = (i + 1) % n;
        while (back != i && std::hypot(loop[i].x() - loop[back].x(), loop[i].y() - loop[back].y()) < reach)
            back = (back + n - 1) % n;
        while (ahead != i && std::hypot(loop[ahead].x() - loop[i].x(), loop[ahead].y() - loop[i].y()) < reach)
            ahead = (ahead + 1) % n;
        const QPointF in = loop[i] - loop[back], out = loop[ahead] - loop[i];
        const double turn = std::abs(std::atan2(cross(in, out), QPointF::dotProduct(in, out)));
        if (turn > sharpest) {
            sharpest = turn;
            best = i;
        }
    }
    std::rotate(loop.begin(), loop.begin() + best, loop.end());
}

QPainterPath dot(QPointF centre, double radius)
{
    QPainterPath path;
    path.addEllipse(centre, radius, radius);
    path.setFillRule(Qt::WindingFill);
    return path;
}

} // namespace

QPainterPath outline(const Trail &trail, int smoothing, double pixel, bool merge)
{
    if (trail.isEmpty())
        return {};
    const double thinnest = 0.05 * pixel;
    double widest = thinnest;
    for (const Sample &sample : trail)
        widest = std::max(widest, sample.width / 2);
    const double total = trailLength(trail);
    if (total < 0.5 * pixel)
        return dot(trail.first().pos, widest);

    Spine s = resample(trail, total, std::max(2 * pixel, widest / 6), thinnest);
    swallow(s);
    smooth(s, 1 + smoothing / 8);
    taper(s);

    // A fold hides rim no further along the mark than half a turn of the tightest curl, so only that
    // far is checked. Where far-apart parts of the mark cross, merged() joins them up afterwards.
    const QVector<RimPoint> candidates = rim(s);
    const int reach = int(std::ceil(FoldReach * widest * (s.c.size() - 1) / total)) + 1;
    // The outline is one closed ring. It begins halfway along a side, where the join shows least.
    int start = 0;
    while (candidates[start].owner < s.c.size() / 2)
        ++start;
    geo::Poly ring;
    for (int k = 0; k < candidates.size(); ++k) {
        const int at = (start + k) % candidates.size();
        if (!buried(s, candidates[at], reach, pixel))
            ring.append(candidates[at].p);
    }
    if (ring.size() < 3)
        return dot(s.c.first(), widest);
    QVector<geo::Poly> loops = merge ? merged(ring, pixel) : QVector<geo::Poly>();
    if (loops.isEmpty())
        loops = {ring};
    else
        for (geo::Poly &loop : loops)
            startAtCorner(loop, 4 * pixel);

    // The pencil's curve fitting, asked to follow the outline closely: it is already smooth.
    QPainterPath path;
    for (geo::Poly &loop : loops) {
        loop.append(loop.first());
        path.addPath(geo::smoothStroke(loop, 0, std::min(pixel, widest) / 3));
        path.closeSubpath();
    }
    path.setFillRule(Qt::WindingFill);
    return path;
}

} // namespace brush
