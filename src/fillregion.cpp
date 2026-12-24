#include "fillregion.h"

#include "geometry.h"

#include <QPainterPathStroker>
#include <algorithm>
#include <cmath>

namespace {

using Loop = QPolygonF;

// Past this many straight pieces the path maths takes too long to wait for.
constexpr int MaxPieces = 60000;

double length(QPointF a) { return std::hypot(a.x(), a.y()); }
QPointF unit(QPointF a) { return a / length(a); }

// Positive or negative by the direction the loop runs in.
double signedArea(const Loop &loop)
{
    double twice = 0;
    for (int i = 0; i < loop.size(); ++i) {
        const QPointF a = loop[i], b = loop[(i + 1) % loop.size()];
        twice += a.x() * b.y() - b.x() * a.y();
    }
    return twice / 2;
}

// The same outline in straight pieces no further than tolerance from its curves, so that Qt's path maths
// (which would otherwise cut curves up coarsely by itself) is exact at any zoom. Adds to the piece count.
QPainterPath straightened(const QPainterPath &path, double tolerance, int &pieces)
{
    QPainterPath out;
    out.setFillRule(path.fillRule());
    for (int i = 0; i < path.elementCount(); ++i) {
        const QPainterPath::Element e = path.elementAt(i);
        if (e.isMoveTo()) {
            out.moveTo(e);
        } else if (e.isLineTo()) {
            out.lineTo(e);
            ++pieces;
        } else {
            const geo::Cubic c{out.currentPosition(), e, path.elementAt(i + 1), path.elementAt(i + 2)};
            // How far a cubic bends away from n equal chords shrinks with n squared.
            const double bend = std::max(length(c.p0 - 2 * c.p1 + c.p2), length(c.p1 - 2 * c.p2 + c.p3));
            const int n = qBound(1, int(std::ceil(std::sqrt(0.75 * bend / tolerance))), 256);
            for (int k = 1; k <= n; ++k)
                out.lineTo(c.at(double(k) / n));
            pieces += n;
            i += 2;
        }
    }
    return out;
}

// The area a line covers on the page (round ends and corners), fattened by extra to bridge gaps.
QPainterPath inkOf(const Stroke &line, double extra, double tolerance)
{
    QPainterPathStroker pen;
    pen.setWidth(line.width + extra);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    pen.setCurveThreshold(tolerance / pen.width());      // Qt measures this against the line's thickness
    return pen.createStroke(line.path);
}

bool onLine(const Stroke &line, QPointF at, double pixel)
{
    const double reach = line.width / 2;
    if (!line.path.controlPointRect().adjusted(-reach, -reach, reach, reach).contains(at))
        return false;
    for (const geo::Poly &poly : geo::flatten(line.path, std::min(line.width / 16, pixel / 4)))   // to the pixel when zoomed in
        if (geo::distanceToPoly(at, poly) <= reach)
            return true;
    return false;
}

// An area as its separate closed edges. The path maths leaves them not crossing each other.
struct Loops {
    QVector<Loop> loops;
    QVector<QRectF> bounds;

    explicit Loops(const QPainterPath &area)
    {
        for (const Loop &raw : area.toSubpathPolygons()) {
            Loop loop;
            for (const QPointF &q : raw)
                if (loop.isEmpty() || length(q - loop.last()) > 0)
                    loop.append(q);
            if (loop.size() > 1 && length(loop.first() - loop.last()) == 0)
                loop.removeLast();
            if (loop.size() < 3)
                continue;
            loops.append(loop);
            bounds.append(loop.boundingRect());
        }
    }

    bool holds(int loop, QPointF at) const
    {
        return bounds[loop].contains(at) && loops[loop].containsPoint(at, Qt::OddEvenFill);
    }

    bool inside(int inner, int outer) const
    {
        return inner != outer && bounds[outer].contains(bounds[inner]) && holds(outer, loops[inner].first());
    }

    // A click that just misses the area (on fattened ink, or a hair inside an edge) moves to the nearest
    // open spot within reach.
    QPointF nearestSpot(QPointF click, double reach, double step) const
    {
        QPointF best = click;
        double bestDistance = reach;
        for (const Loop &loop : loops) {
            for (int i = 0; i < loop.size(); ++i) {
                const QPointF a = loop[i], d = loop[(i + 1) % loop.size()] - a;
                const double t = qBound(0.0, QPointF::dotProduct(click - a, d) / QPointF::dotProduct(d, d), 1.0);
                const QPointF q = a + d * t;
                if (length(q - click) < bestDistance) {
                    bestDistance = length(q - click);
                    best = q;
                }
            }
        }
        const double away = length(best - click);
        return away > 0 ? best + (best - click) / away * step : click;
    }

    // The connected piece holding a point: the smallest edge around it, then the holes directly inside that.
    QVector<Loop> pieceAt(QPointF at) const
    {
        int outer = -1;
        for (int i = 0; i < loops.size(); ++i)
            if (holds(i, at) && (outer < 0 || bounds[outer].contains(bounds[i])))
                outer = i;
        if (outer < 0)
            return {};
        QVector<Loop> piece{loops[outer]};
        QVector<int> within;
        for (int i = 0; i < loops.size(); ++i)
            if (inside(i, outer))
                within.append(i);
        for (int hole : std::as_const(within))
            if (std::none_of(within.begin(), within.end(), [&](int other) { return inside(hole, other); }))
                piece.append(loops[hole]);
        return piece;
    }

    // How many separate pieces of at least this size the area is in.
    int pieceCount(double minArea) const
    {
        int count = 0;
        for (int i = 0; i < loops.size(); ++i) {
            if (std::abs(signedArea(loops[i])) < minArea)
                continue;
            int around = 0;
            for (int other = 0; other < loops.size(); ++other)
                around += inside(i, other);
            count += around % 2 == 0;      // an outer edge, not a hole
        }
        return count;
    }
};

// The middle of a line near the area being filled, for telling which line each corner of the area lies along.
struct Wire {
    geo::Poly middle;
    QRectF box;         // everywhere the line's edge can be
    double half;        // half the line's thickness
};

// How far a corner of the area may grow under the line it lies along: to the middle of that line. Where lines
// meet it could be either, so the thinner one counts; a corner on no line gets the fallback.
double underAt(QPointF corner, const QVector<Wire> &wires, double edge, double slack, double fallback)
{
    double half = 0;
    for (const Wire &w : wires) {
        if (!w.box.contains(corner) || std::abs(geo::distanceToPoly(corner, w.middle) - edge - w.half) > slack)
            continue;
        half = half > 0 ? std::min(half, w.half) : w.half;
    }
    return half > 0 ? half : fallback;
}

// A loop with its corners moved by the amount each is given, away from the loop's inside (towards it when
// direction is -1). Each corner slides along the line that halves its angle, far enough that both edges
// meeting there move sideways by the full amount (a long straight edge has no other corners to carry it);
// only a corner sharper than a triangle's is held back, so it cannot spike out through the far side of a line.
Loop pushed(const Loop &loop, const QVector<double> &amounts, double direction)
{
    const int n = loop.size();
    const double side = signedArea(loop) > 0 ? direction : -direction;
    Loop out;
    out.reserve(n);
    for (int i = 0; i < n; ++i) {
        const QPointF before = unit(loop[i] - loop[(i + n - 1) % n]), after = unit(loop[(i + 1) % n] - loop[i]);
        const QPointF a(before.y(), -before.x()), b(after.y(), -after.x());     // the edges' outward directions
        out.append(loop[i] + (a + b) * (side * amounts[i] / std::max(1 + QPointF::dotProduct(a, b), 0.5)));
    }
    return out;
}

// The piece (outer edge first, then holes) taken back out over the gap allowance and on under the lines
// around it, each as far as its middle (or a pixel under the fills on top when no line is near), so no
// hairline of background shows. The outer edge moves out and the holes get smaller.
QPainterPath grown(const QVector<Loop> &piece, const Frame &cutters, double gap, double pixel, double tolerance)
{
    const QRectF around = piece.first().boundingRect();
    QVector<Wire> wires;
    double thinnest = 0, thickest = 0;
    for (const Stroke &s : cutters) {
        const double pad = s.width + gap;
        const QRectF box = s.path.controlPointRect().adjusted(-pad, -pad, pad, pad);
        if (s.fill || !box.intersects(around))
            continue;
        thinnest = thinnest > 0 ? std::min(thinnest, s.width / 2) : s.width / 2;
        thickest = std::max(thickest, s.width / 2);
        for (const geo::Poly &middle : geo::flatten(s.path, tolerance))
            wires.append({middle, box, s.width / 2});
    }
    if (thickest == thinnest)
        wires.clear();          // one thickness all round: no need to ask which line a corner is on
    const double fallback = thinnest > 0 ? thinnest : pixel;
    QPainterPath wide;
    for (int i = 0; i < piece.size(); ++i) {
        QVector<double> amounts;
        for (const QPointF &corner : piece[i])
            amounts.append(gap / 2 + underAt(corner, wires, gap / 2, 4 * tolerance, fallback));
        wide.addPolygon(pushed(piece[i], amounts, i == 0 ? 1 : -1));
        wide.closeSubpath();
    }
    return wide;
}

// Gap closing keeps the colour out of every place narrower than the gap, which leaves sharp corners and
// narrow nooks of the area bare. This is each part of the true area that the fill missed (seen: what is open
// with the lines at half their thickness, so that an edge only just under a line counts as missed too and no
// hairline shows), grown by under further beneath its lines, unless it leads on to another area: that is a leak
// through a gap. outside (if given) is set when a part reaches beyond the part looked at.
QPainterPath nooks(const QPainterPath &full, const QPainterPath &seen, QPointF spot, const Loops &areas,
                   double under, double tolerance, const QRectF &reachable, bool *outside)
{
    QPainterPath whole;
    for (const Loop &loop : Loops(seen).pieceAt(spot)) {
        whole.addPolygon(loop);
        whole.closeSubpath();
    }
    const Loops missed(whole.subtracted(full));
    QVector<int> depth(missed.loops.size(), 0);
    for (int i = 0; i < missed.loops.size(); ++i)
        for (int other = 0; other < missed.loops.size(); ++other)
            depth[i] += missed.inside(i, other);
    QPainterPathStroker pen;
    pen.setWidth(2 * under);
    pen.setJoinStyle(Qt::RoundJoin);
    QPainterPath parts;         // they do not overlap, so they are all rounded out and added in one go
    for (int i = 0; i < missed.loops.size(); ++i) {
        const QRectF box = missed.bounds[i];
        if (depth[i] % 2 || std::abs(signedArea(missed.loops[i])) < tolerance * tolerance / 1000)
            continue;           // a hole, or a sliver left by the arithmetic that is far too small to see
        bool leads = false;
        for (int area = 0; area < areas.loops.size() && !leads; ++area) {
            if (!box.intersects(areas.bounds[area]))
                continue;
            for (const QPointF &corner : areas.loops[area])
                if ((leads = missed.holds(i, corner)))
                    break;
        }
        if (leads)
            continue;
        if (outside && !reachable.contains(box))
            *outside = true;
        for (int k = 0; k < missed.loops.size(); ++k) {
            if (k == i || (depth[k] == depth[i] + 1 && missed.inside(k, i))) {
                parts.addPolygon(missed.loops[k]);
                parts.closeSubpath();
            }
        }
    }
    if (parts.isEmpty())
        return parts;
    // Round their edges out under the lines beside them, as far as the middle of the thinnest.
    int pieces = 0;
    return parts.united(straightened(pen.createStroke(parts), tolerance, pieces));
}

FillPlan refusal(const QString &reason)
{
    FillPlan plan;
    plan.reason = reason;
    return plan;
}

// The plan, worked out from only the shapes that reach into the part of the page given. top is the topmost
// fill under the click, or -1; the shapes above it are what can cut the area. When the area found does not
// stay inside that part, a shape that was left out might matter: there is no plan, and escaped (if given)
// says so.
FillPlan planWithin(const Frame &frame, int top, QPointF click, const QRectF &sheet, double gap, double pixel,
                    const QRectF &reachable, bool *escaped)
{
    Frame cutters;
    double thinnest = 0;
    bool besideLine = false;
    for (int i = top + 1; i < frame.size(); ++i) {
        Stroke s = frame[i];
        if (!s.fill && s.width <= 0)
            s.width = pixel;        // the page draws a line with no thickness one screen pixel wide
        const double pad = s.fill ? 0 : (s.width + gap) / 2;
        if (s.path.isEmpty() || !s.path.controlPointRect().adjusted(-pad, -pad, pad, pad).intersects(reachable))
            continue;
        cutters.append(s);
        if (s.fill)
            continue;
        if (onLine(s, click, pixel))
            return refusal("That is a line. Click inside a shape to fill it.");
        thinnest = thinnest > 0 ? std::min(thinnest, s.width) : s.width;
        besideLine = besideLine || s.path.controlPointRect().contains(click);
    }

    // Fine enough to stay hidden under the thinnest line. Never coarser than a quarter of a screen pixel,
    // unless the part being looked at is thousands of pixels across, which would take too long that finely.
    const double coarsest = std::max(pixel / 4, std::max(reachable.width(), reachable.height()) / 8000);
    const double tolerance = thinnest > 0 ? qBound(pixel / 64, thinnest / 8, coarsest) : coarsest;
    int pieces = 0;
    QPainterPath ink;
    ink.setFillRule(Qt::WindingFill);
    QVector<QPainterPath> covers;
    for (const Stroke &s : std::as_const(cutters)) {
        if (s.fill)
            covers.append(straightened(s.path, tolerance, pieces));
        else
            ink.addPath(straightened(inkOf(s, gap, tolerance), tolerance, pieces));
        if (pieces > MaxPieces)
            return refusal("There is too much drawing here for the paint bucket to work through. "
                           "Nothing was changed.");
    }

    // The page edge closes gaps the way a line would, so it is drawn in by half a gap for the cutting.
    QPainterPath base, open;
    if (top >= 0) {
        base = straightened(frame[top].path, tolerance / 4, pieces);
        open = base;
    } else {
        base.addRect(sheet);
        open.addRect(sheet.adjusted(gap / 2, gap / 2, -gap / 2, -gap / 2));
    }
    open = open.subtracted(ink);
    for (const QPainterPath &cover : std::as_const(covers))
        open = open.subtracted(cover);

    const Loops loops(open);
    const QPointF spot = open.contains(click) ? click : loops.nearestSpot(click, gap / 2 + 4 * tolerance, tolerance);
    // Gap closing has sealed the space clicked in: filling the swollen ink would leave a halo round the lines.
    // (Asked of the lines themselves: round a very small loop, Qt's outline of fat ink has a hole that is not there.)
    const bool sealed = gap > 0 && std::any_of(cutters.cbegin(), cutters.cend(), [&](Stroke s) {
        if (s.fill)
            return false;
        s.width += gap - 4 * tolerance;
        return onLine(s, spot, pixel);
    });
    if (gap > 0 && (sealed || !open.contains(spot)))
        return planWithin(frame, top, click, sheet, 0, pixel, reachable, escaped);
    const QVector<Loop> piece = loops.pieceAt(spot);
    const QString tooSmall = "That spot is too small to fill. Zoom in, or turn Close gaps down.";
    if (piece.isEmpty() && top >= 0 && gap > 0)      // a narrow part of a fill: there is nothing to leak from
        return planWithin(frame, top, click, sheet, 0, pixel, reachable, escaped);
    if (piece.isEmpty())
        return refusal(tooSmall);
    const QRectF around = piece.first().boundingRect();
    if (escaped && !reachable.contains(around)) {
        *escaped = true;
        return {};
    }

    // The fill under the click is simply recoloured when no other piece of it worth the name is left showing.
    FillPlan plan;
    const double speck = 4 * pixel * pixel + gap * gap;
    const int mine = std::abs(signedArea(piece.first())) >= speck ? 1 : 0;
    if (top >= 0 && loops.pieceCount(speck) == mine) {
        plan.kind = FillPlan::Recolour;
        plan.index = top;
        return plan;
    }

    QPainterPath full = grown(piece, cutters, gap, pixel, tolerance).intersected(base);
    if (gap > 0) {
        QPainterPath thin;
        thin.setFillRule(Qt::WindingFill);
        for (const Stroke &s : std::as_const(cutters))
            if (!s.fill)
                thin.addPath(straightened(inkOf(s, -s.width / 2, tolerance), tolerance, pieces));
        QPainterPath seen = base.subtracted(thin);
        for (const QPainterPath &cover : std::as_const(covers))
            seen = seen.subtracted(cover);
        bool outside = false;
        full = full.united(nooks(full, seen, spot, loops, thinnest / 4, tolerance, reachable, &outside)
                               .intersected(base));
        if (escaped && outside) {
            *escaped = true;
            return {};
        }
    }
    if (full.isEmpty() || !full.contains(click))
        return refusal(tooSmall);
    plan.kind = FillPlan::Insert;
    plan.index = top + 1;
    plan.path = full;
    const QRectF covered = full.boundingRect().adjusted(-pixel, -pixel, pixel, pixel);
    plan.spread = top < 0 && besideLine && covered.contains(sheet);
    return plan;
}

} // namespace

FillPlan planFill(const Frame &drawn, QPointF click, QSizeF page, double gap, double pixel)
{
    // Placed symbols take no part: they are not areas to colour. Blanked, not removed, so places stay the same.
    Frame frame = drawn;
    for (int i = 0; i < drawn.size(); ++i)
        if (drawn[i].isInstance())
            frame[i] = Stroke();
    const QRectF sheet(QPointF(0, 0), page);
    if (!sheet.contains(click))
        return refusal("The paint bucket only fills on the page.");

    int top = -1;
    for (int i = frame.size() - 1; i >= 0 && top < 0; --i)
        if (frame[i].fill && frame[i].path.contains(click))
            top = i;

    // Most areas are small, so look at the shapes near the click first and then four times further out each
    // time: an area that stays inside the part looked at cannot be touched by anything outside it, so the
    // answer is the same as looking at everything.
    const QRectF everywhere = top >= 0 ? frame[top].path.controlPointRect() : sheet;
    double reach = 100 * pixel;
    for (int round = 0; round < 12; ++round, reach *= 4) {
        const QRectF window = QRectF(click - QPointF(reach, reach), QSizeF(reach * 2, reach * 2)) & everywhere;
        if (window.width() * window.height() * 4 > everywhere.width() * everywhere.height())
            break;          // hardly less work than looking at everything
        bool escaped = false;
        const FillPlan plan = planWithin(frame, top, click, sheet, gap, pixel, window, &escaped);
        if (!escaped)
            return plan;
    }
    return planWithin(frame, top, click, sheet, gap, pixel, everywhere, nullptr);
}
