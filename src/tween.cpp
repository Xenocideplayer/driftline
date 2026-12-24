#include "tween.h"

#include <QPainter>

#include "geometry.h"

#include <QCoreApplication>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace {

double mix(double a, double b, double t) { return a + (b - a) * t; }
QPointF mix(QPointF a, QPointF b, double t) { return a + (b - a) * t; }

QColor mix(const QColor &a, const QColor &b, double t)
{
    return QColor::fromRgbF(float(mix(a.redF(), b.redF(), t)), float(mix(a.greenF(), b.greenF(), t)),
                            float(mix(a.blueF(), b.blueF(), t)), float(mix(a.alphaF(), b.alphaF(), t)));
}

QColor faded(QColor c, double amount)
{
    c.setAlphaF(float(c.alphaF() * amount));
    return c;
}

// ---------- moving, sizing and turning ----------

// A 2x2 change of shape taken apart into a turn, two sizes and a slant, which can each be blended.
struct Parts {
    double angle, sx, slant, sy;
};

Parts takeApart(const QTransform &m)
{
    const double angle = std::atan2(m.m12(), m.m11());
    const double c = std::cos(angle), s = std::sin(angle);
    return {angle, std::hypot(m.m11(), m.m12()), c * m.m21() + s * m.m22(), c * m.m22() - s * m.m21()};
}

double shortWay(double from, double to) { return from + std::remainder(to - from, 2 * M_PI); }

// The change part of the way from one placement to another. `pivot` (in the coordinates both map from) travels
// in a straight line while the rest turns and grows around it.
QTransform blend(const QTransform &a, const QTransform &b, QPointF pivot, double t)
{
    const Parts from = takeApart(a);
    Parts to = takeApart(b);
    // Flipping a shape over: go through flat, rather than turning half way round as well.
    if ((from.sy < 0) != (to.sy < 0)) {
        const Parts other{to.angle + M_PI, -to.sx, -to.slant, -to.sy};
        if (std::abs(std::remainder(other.angle - from.angle, 2 * M_PI))
            < std::abs(std::remainder(to.angle - from.angle, 2 * M_PI)))
            to = other;
    }
    const double angle = mix(from.angle, shortWay(from.angle, to.angle), t);
    const double sx = mix(from.sx, to.sx, t), slant = mix(from.slant, to.slant, t), sy = mix(from.sy, to.sy, t);
    const double c = std::cos(angle), s = std::sin(angle);
    const double m11 = c * sx, m12 = s * sx, m21 = c * slant - s * sy, m22 = s * slant + c * sy;
    const QPointF at = mix(a.map(pivot), b.map(pivot), t);
    return QTransform(m11, m12, m21, m22, at.x() - (m11 * pivot.x() + m21 * pivot.y()),
                      at.y() - (m12 * pivot.x() + m22 * pivot.y()));
}

// ---------- matching one outline with another ----------

QVector<QPointF> pointsOf(const QPainterPath &path)
{
    QVector<QPointF> out;
    out.reserve(path.elementCount());
    for (int i = 0; i < path.elementCount(); ++i)
        out.append(path.elementAt(i));
    return out;
}

bool sameBuild(const QPainterPath &a, const QPainterPath &b)
{
    if (a.elementCount() != b.elementCount())
        return false;
    for (int i = 0; i < a.elementCount(); ++i)
        if (a.elementAt(i).type != b.elementAt(i).type)
            return false;
    return true;
}

QPainterPath withPoints(const QPainterPath &like, const QVector<QPointF> &points)
{
    QPainterPath out = like;
    for (int i = 0; i < points.size(); ++i)
        out.setElementPositionAt(i, points[i].x(), points[i].y());
    return out;
}

struct Fit {
    QTransform matrix;          // takes the first outline as near to the second as it can
    double error = 0;           // the typical distance still left, compared with the outline's size
    QPointF middle;
};

// The best affine change (any stretch or slant), or with `rigid` the best turn, size and move only.
Fit fit(const QVector<QPointF> &p, const QVector<QPointF> &q, bool rigid)
{
    QPointF mp, mq;
    for (int i = 0; i < p.size(); ++i) {
        mp += p[i];
        mq += q[i];
    }
    mp /= p.size();
    mq /= p.size();
    double xx = 0, xy = 0, yy = 0, ux = 0, uy = 0, vx = 0, vy = 0;
    for (int i = 0; i < p.size(); ++i) {
        const QPointF a = p[i] - mp, b = q[i] - mq;
        xx += a.x() * a.x();
        xy += a.x() * a.y();
        yy += a.y() * a.y();
        ux += a.x() * b.x();
        uy += a.y() * b.x();
        vx += a.x() * b.y();
        vy += a.y() * b.y();
    }
    double m11 = 1, m12 = 0, m21 = 0, m22 = 1;
    const double det = xx * yy - xy * xy;
    if (!rigid && det > 1e-6 * (xx + yy) * (xx + yy)) {
        m11 = (ux * yy - uy * xy) / det;
        m21 = (uy * xx - ux * xy) / det;
        m12 = (vx * yy - vy * xy) / det;
        m22 = (vy * xx - vx * xy) / det;
    } else if (xx + yy > 1e-12) {       // also for straight lines, which say nothing about stretching across
        m11 = m22 = (ux + vy) / (xx + yy);
        m12 = (vx - uy) / (xx + yy);
        m21 = -m12;
    }
    Fit out;
    out.middle = mp;
    out.matrix = QTransform(m11, m12, m21, m22, mq.x() - (m11 * mp.x() + m21 * mp.y()),
                            mq.y() - (m12 * mp.x() + m22 * mp.y()));
    double off = 0, spread = 0;
    for (int i = 0; i < p.size(); ++i) {
        const QPointF d = out.matrix.map(p[i]) - q[i], e = q[i] - mq;
        off += d.x() * d.x() + d.y() * d.y();
        spread += e.x() * e.x() + e.y() * e.y();
    }
    out.error = std::sqrt(off / std::max(spread, 1.0));
    return out;
}

// n points evenly spaced along a polyline. A closed one does not repeat its first point at the end.
QVector<QPointF> spread(const geo::Poly &poly, int n, bool closed)
{
    QVector<QPointF> out;
    out.reserve(n);
    const double total = geo::polyLength(poly);
    int seg = 1;
    double walked = 0;
    for (int i = 0; i < n; ++i) {
        const double want = total * i / (closed ? n : n - 1);
        double step = 0;
        while (seg < poly.size()) {
            step = QLineF(poly[seg - 1], poly[seg]).length();
            if (walked + step >= want || seg == poly.size() - 1)
                break;
            walked += step;
            ++seg;
        }
        const double u = step > 0 ? qBound(0.0, (want - walked) / step, 1.0) : 0;
        out.append(poly.size() > 1 ? mix(poly[seg - 1], poly[seg], u) : poly.value(0));
    }
    return out;
}

QPointF centreOf(const QVector<QPointF> &p)
{
    QPointF c;
    for (const QPointF &q : p)
        c += q;
    return p.isEmpty() ? c : c / p.size();
}

// Puts b's points in the order that suits a's: the same way round and, for closed outlines, starting at the
// place that matches. Turning is allowed for, so a shape drawn again at a slant turns instead of folding up;
// among orders that fit about as well, the one that turns least wins.
QVector<QPointF> lineUp(const QVector<QPointF> &a, const QVector<QPointF> &b, bool closed)
{
    const int n = a.size();
    const QPointF ca = centreOf(a), cb = centreOf(b);
    double size = 0;
    for (int i = 0; i < n; ++i) {
        const QPointF d = a[i] - ca, e = b[i] - cb;
        size += QPointF::dotProduct(d, d) + QPointF::dotProduct(e, e);
    }
    double best = 0;
    bool found = false;
    int bestShift = 0, bestWay = 1;
    for (int way : {1, -1}) {
        for (int shift = 0; shift < (closed ? n : 1); ++shift) {
            double along = 0, across = 0;
            for (int i = 0; i < n; ++i) {
                const int j = closed ? ((shift + way * i) % n + n) % n : (way > 0 ? i : n - 1 - i);
                const QPointF d = a[i] - ca, e = b[j] - cb;
                along += d.x() * e.x() + d.y() * e.y();
                across += d.x() * e.y() - d.y() * e.x();
            }
            const double match = std::hypot(along, across);
            const double turn = match > 0 ? 1 - along / match : 0;
            const double cost = size - 2 * match + 0.15 * size * turn;
            if (!found || cost < best - 1e-9 * size) {
                found = true;
                best = cost;
                bestShift = shift;
                bestWay = way;
            }
        }
    }
    QVector<QPointF> out;
    out.reserve(n);
    for (int i = 0; i < n; ++i)
        out.append(b[closed ? ((bestShift + bestWay * i) % n + n) % n : (bestWay > 0 ? i : n - 1 - i)]);
    return out;
}

// Points part of the way to their partners: the whole turns, sizes and moves while it changes shape. When the
// two are too unlike for a turn to mean anything, it only moves and reshapes.
QVector<QPointF> travelled(const QVector<QPointF> &p, const QVector<QPointF> &q, Fit f, double t)
{
    if (f.error > 0.35 || !f.matrix.isInvertible())
        f.matrix = QTransform::fromTranslate(centreOf(q).x() - f.middle.x(), centreOf(q).y() - f.middle.y());
    const QTransform back = f.matrix.inverted(), m = blend(QTransform(), f.matrix, f.middle, t);
    QVector<QPointF> now;
    now.reserve(p.size());
    for (int i = 0; i < p.size(); ++i)
        now.append(m.map(mix(p[i], back.map(q[i]), t)));
    return now;
}

// Outlines built differently (a square becoming a circle): both become the same number of points.
QPainterPath morph(const QPainterPath &a, const QPainterPath &b, double t)
{
    const QVector<geo::Poly> from = geo::flatten(a, 0.25), to = geo::flatten(b, 0.25);
    QPainterPath out;
    out.setFillRule(a.fillRule());
    if (from.isEmpty() || to.isEmpty())
        return t < 0.5 ? a : b;
    // A loop drawn by hand seldom meets its own start exactly: a small gap still counts as closed.
    const auto closed = [](const geo::Poly &p) {
        return p.size() > 2 && QLineF(p.first(), p.last()).length() < qBound(0.01, 0.06 * geo::polyLength(p), 12.0);
    };
    const int count = std::max(from.size(), to.size());
    if (count > 2000)           // only a made-up file has this many parts; matching them would freeze the program
        return t < 0.5 ? a : b;
    double longest = 0;
    for (const geo::Poly &p : from + to)
        longest = std::max(longest, geo::polyLength(p));
    // Long scribbles need more points, or their bends turn into corners.
    const int detail = count > 8 ? 48 : int(qBound(96.0, longest / 6, 320.0));
    for (int k = 0; k < count; ++k) {
        // A part with no partner shrinks to, or grows from, its own middle.
        const bool hasFrom = k < from.size(), hasTo = k < to.size();
        const bool round = (!hasFrom || closed(from[k])) && (!hasTo || closed(to[k]));
        QVector<QPointF> p, q;
        const auto sampled = [&](geo::Poly poly) {
            if (round)
                poly.append(poly.first());      // the small gap is part of the way round
            return spread(poly, detail, round);
        };
        if (hasFrom)
            p = sampled(from[k]);
        if (hasTo)
            q = sampled(to[k]);
        if (!hasFrom)
            p = QVector<QPointF>(detail, centreOf(q));
        if (!hasTo)
            q = QVector<QPointF>(detail, centreOf(p));
        q = lineUp(p, q, round);
        const QVector<QPointF> now = travelled(p, q, fit(p, q, true), t);
        for (int i = 0; i < detail; ++i)
            i ? out.lineTo(now[i]) : out.moveTo(now[i]);
        if (round)
            out.closeSubpath();
    }
    return out;
}

// ---------- colours and fills ----------

QGradientStops stopsMixed(const QGradientStops &a, const QGradientStops &b, double t)
{
    QGradientStops out;
    for (int i = 0; i < a.size(); ++i)
        out.append({mix(a[i].first, b[i].first, t), mix(a[i].second, b[i].second, t)});
    return out;
}

// The gradient or picture of a shape part way to its partner's. `a` and `b` are the two shapes' colours, which
// stand in for a fill that one side does not have.
QBrush mixBrush(const QBrush &from, const QBrush &to, const QColor &a, const QColor &b, double t)
{
    const QGradient *g = from.gradient(), *h = to.gradient();
    if (from.style() == Qt::NoBrush && to.style() == Qt::NoBrush)
        return QBrush();
    const bool plainFrom = from.style() == Qt::NoBrush, plainTo = to.style() == Qt::NoBrush;
    const QGradient *shape = g ? g : h;
    const bool same = g && h && g->type() == h->type() && g->stops().size() == h->stops().size();
    if (!shape || !(same || plainFrom || plainTo))
        return t < 0.5 ? from : to;
    QGradientStops first = g ? g->stops() : h->stops(), second = h ? h->stops() : g->stops();
    if (!g)
        for (QGradientStop &s : first)
            s.second = a;
    if (!h)
        for (QGradientStop &s : second)
            s.second = b;
    QGradient made = *shape;
    made.setStops(stopsMixed(first, second, t));
    QBrush out(made);
    out.setTransform(g ? from.transform() : to.transform());
    return out;
}

// The same gradient written as unit geometry (0,0 to 1,0, or a circle of radius 1) plus a transform.
QBrush unitGradient(const QBrush &brush)
{
    const QGradient *g = brush.gradient();
    if (g->type() == QGradient::LinearGradient) {
        const auto *line = static_cast<const QLinearGradient *>(g);
        const QPointF s = line->start(), d = line->finalStop() - s;
        if (d.isNull())
            return brush;
        QLinearGradient made(0, 0, 1, 0);
        made.setStops(g->stops());
        made.setSpread(g->spread());
        QBrush out(made);
        out.setTransform(QTransform(d.x(), d.y(), -d.y(), d.x(), s.x(), s.y()) * brush.transform());
        return out;
    }
    if (g->type() == QGradient::RadialGradient) {
        const auto *round = static_cast<const QRadialGradient *>(g);
        const double r = round->radius();
        if (r <= 0)
            return brush;
        QRadialGradient made(QPointF(0, 0), 1, (round->focalPoint() - round->center()) / r);
        made.setStops(g->stops());
        made.setSpread(g->spread());
        QBrush out(made);
        out.setTransform(QTransform(r, 0, 0, r, round->center().x(), round->center().y()) * brush.transform());
        return out;
    }
    return brush;
}

// Whether two gradients are of one kind but drawn from different places in their own coordinates.
bool laidOutApart(const QBrush &from, const QBrush &to)
{
    const QGradient *g = from.gradient(), *h = to.gradient();
    if (!g || !h || g->type() != h->type())
        return false;
    if (g->type() == QGradient::LinearGradient) {
        const auto *a = static_cast<const QLinearGradient *>(g), *b = static_cast<const QLinearGradient *>(h);
        return a->start() != b->start() || a->finalStop() != b->finalStop();
    }
    if (g->type() == QGradient::RadialGradient) {
        const auto *a = static_cast<const QRadialGradient *>(g), *b = static_cast<const QRadialGradient *>(h);
        return a->center() != b->center() || a->radius() != b->radius();
    }
    return false;
}

// Whether two placements put things in the same spot, near enough that nobody could see the difference.
bool samePlace(const QTransform &a, const QTransform &b)
{
    for (const QPointF &p : {QPointF(0, 0), QPointF(100, 0), QPointF(0, 100)})
        if (QLineF(a.map(p), b.map(p)).length() > 0.5)
            return false;
    return true;
}

// Where the gradient or picture of an in-between shape goes, so that it stays with the outline. `travel` is
// how the outline as a whole got from `a` to `b`, when it did nothing but move, size, turn or slant.
QTransform paintPlace(const Stroke &a, const Stroke &b, const QPainterPath &now, const QTransform *travel, double t)
{
    const bool has = a.brush.style() != Qt::NoBrush, will = b.brush.style() != Qt::NoBrush;
    const QPointF here = now.controlPointRect().center();
    const QPointF start = a.path.controlPointRect().center(), end = b.path.controlPointRect().center();
    if (has && will) {
        const QTransform from = a.brush.transform(), to = b.brush.transform();
        if (travel && samePlace(from * *travel, to))
            return from * blend(QTransform(), *travel, start, t);
        if (from.isInvertible())
            return blend(from, to, from.inverted().map(start), t);
        return t < 0.5 ? from : to;
    }
    const QPointF slide = here - (has ? start : end);
    return (has ? a : b).brush.transform() * QTransform::fromTranslate(slide.x(), slide.y());
}

// ---------- one shape to another ----------

Stroke inBetween(const Stroke &a, const Stroke &b, double t)
{
    if (a.use) {                    // two copies of the same symbol: only where and how they are placed
        const QPointF middle = a.use->place.inverted().map(a.path.controlPointRect().center());
        const QTransform place = blend(a.use->place, b.use->place, middle, t);
        const QTransform change = a.use->place.inverted() * place;
        return transformed(a, change);
    }
    Stroke out = a;
    out.words.reset();
    QTransform travel;
    QTransform step;                // ...and how far along that the in-between is
    bool moved = false;             // the outline only moved, sized, turned or slanted: `travel` says how
    bool matched = sameBuild(a.path, b.path) && a.path.elementCount() > 0;
    if (matched) {
        const QVector<QPointF> p = pointsOf(a.path), q = pointsOf(b.path);
        Fit f = fit(p, q, false);
        if (f.error < 0.002) {      // simply moved, sized, turned or slanted
            const QTransform m = blend(QTransform(), f.matrix, f.middle, t);
            out = transformed(out, m);
            step = m;
            travel = f.matrix;
            moved = true;
        } else {                    // reshaped, perhaps turned as well
            f = fit(p, q, true);
            // Points nowhere near their partners: two hand-drawn lines that only happen to have as many pieces
            // (the same loop begun somewhere else, say).
            matched = f.error <= 0.7;
            if (matched)
                out.path = withPoints(a.path, travelled(p, q, f, t));
        }
    }
    if (!matched)
        out.path = morph(a.path, b.path, t);
    out.width = mix(a.width, b.width, t);
    out.color = mix(a.color, b.color, t);
    Stroke first = a, last = b;
    if (laidOutApart(a.brush, b.brush)) {
        first.brush = unitGradient(a.brush);
        last.brush = unitGradient(b.brush);
    }
    const QBrush brush = mixBrush(first.brush, last.brush, a.color, b.color, t);
    out.brush = brush;
    if (brush.style() != Qt::NoBrush) {
        // Moved as one with its outline, the paint takes the very same step; otherwise it is placed by itself.
        if (moved && first.brush.style() != Qt::NoBrush && last.brush.style() != Qt::NoBrush
            && samePlace(first.brush.transform() * travel, last.brush.transform()))
            out.brush.setTransform(first.brush.transform() * step);
        else
            out.brush.setTransform(paintPlace(first, last, out.path, moved ? &travel : nullptr, t));
    }
    if (t >= 0.5) {                 // line ends cannot be blended, so they change over half-way
        out.cap = b.cap;
        out.join = b.join;
    }
    return out;
}

Stroke fading(Stroke s, double amount)
{
    s.words.reset();
    if (s.use)
        return s;                   // a placed symbol has no see-through setting: it stays until the next frame
    s.color = faded(s.color, amount);
    if (s.brush.style() == Qt::TexturePattern) {
        QImage faint = s.brush.textureImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QPainter paint(&faint);
        paint.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        paint.fillRect(faint.rect(), QColor(0, 0, 0, qBound(0, qRound(255 * amount), 255)));
        paint.end();
        s.brush.setTextureImage(faint);
    } else if (const QGradient *g = s.brush.gradient()) {
        QGradient made = *g;
        QGradientStops stops = g->stops();
        for (QGradientStop &stop : stops)
            stop.second = faded(stop.second, amount);
        made.setStops(stops);
        const QTransform place = s.brush.transform();
        s.brush = QBrush(made);
        s.brush.setTransform(place);
    }
    return s;
}

// ---------- which shape becomes which ----------

bool canPair(const Stroke &a, const Stroke &b)
{
    if (a.use || b.use)
        return a.use && b.use && a.use->symbol == b.use->symbol && a.use->place.isInvertible();
    return a.fill == b.fill;
}

// For each shape of `from`, the shape of `to` it turns into, or -1.
QVector<int> partners(const Frame &from, const Frame &to)
{
    QVector<int> of(from.size(), -1);
    // A copied frame whose shapes were moved about keeps them in the same order.
    bool inOrder = from.size() == to.size();
    for (int i = 0; inOrder && i < from.size(); ++i)
        inOrder = canPair(from[i], to[i]) && (from[i].use || sameBuild(from[i].path, to[i].path));
    // ...unless one of them sits unchanged in another place in the list: something was taken out and something
    // else added. (Not checked for enormous drawings, where the search would slow playback down.)
    for (int i = 0; inOrder && from.size() <= 2000 && i < from.size(); ++i) {
        if (sameStroke(from[i], to[i]))
            continue;
        for (int j = 0; inOrder && j < to.size(); ++j)
            inOrder = j == i || !sameStroke(from[i], to[j]);
    }
    if (inOrder) {
        for (int i = 0; i < from.size(); ++i)
            of[i] = i;
        return of;
    }
    // Shapes were added or removed: the most alike find each other first (same colour and build, then the same
    // colour, then the same build), and among equals the nearest.
    QVector<bool> taken(to.size(), false);
    // Shapes nobody touched stay exactly where they are.
    for (int i = 0; from.size() <= 2000 && i < from.size(); ++i) {
        for (int j = 0; j < to.size(); ++j) {
            if (!taken[j] && sameStroke(from[i], to[j]) && canPair(from[i], to[j])) {
                of[i] = j;
                taken[j] = true;
                break;
            }
        }
    }
    for (int pass = 0; pass < 4; ++pass) {
        for (int i = 0; i < from.size(); ++i) {
            if (of[i] >= 0)
                continue;
            int best = -1;
            double nearest = 0;
            for (int j = 0; j < to.size(); ++j) {
                if (taken[j] || !canPair(from[i], to[j]))
                    continue;
                if (!from[i].use && (((pass == 0 || pass == 2) && !sameBuild(from[i].path, to[j].path))
                                     || (pass < 2 && from[i].color != to[j].color)))
                    continue;
                const double far = QLineF(from[i].path.controlPointRect().center(),
                                          to[j].path.controlPointRect().center()).length();
                if (best < 0 || far < nearest) {
                    best = j;
                    nearest = far;
                }
            }
            if (best >= 0) {
                of[i] = best;
                taken[best] = true;
            }
        }
    }
    return of;
}

// Playing, exporting and onion skin ask about the same two drawings again and again, and on a big drawing the
// answers are slow to work out, so the last few are kept. A drawing is known by the block of memory holding its
// shapes: the copy kept here shares it, so any change to the drawing moves it to a new block.
struct Pairing { Frame from, to; QVector<int> of; };
struct Between { Frame from, to; double t; Frame out; };
QVector<Pairing> pairings;      // newest first
QVector<Between> betweens;

void forgetKept()               // pictures in brushes must not outlive the application
{
    pairings.clear();
    betweens.clear();
}

QVector<int> keptPartners(const Frame &from, const Frame &to)
{
    for (int i = 0; i < pairings.size(); ++i)
        if (pairings[i].from.constData() == from.constData() && pairings[i].to.constData() == to.constData()
            && pairings[i].from.size() == from.size() && pairings[i].to.size() == to.size()) {
            pairings.move(i, 0);
            return pairings.first().of;
        }
    static bool registered = false;
    if (!registered) {
        qAddPostRoutine(forgetKept);
        registered = true;
    }
    pairings.prepend({from, to, partners(from, to)});
    if (pairings.size() > 32)       // a glide on each of several layers, and the loop back to the start
        pairings.removeLast();
    return pairings.first().of;
}

} // namespace

double eased(double progress, int ease)
{
    const double t = qBound(0.0, progress, 1.0);
    return t + qBound(-100, ease, 100) / 100.0 * (t - t * t);
}

Frame between(const Frame &from, const Frame &to, double t)
{
    if (t <= 0)
        return from;
    if (t >= 1)
        return to;
    for (int i = 0; i < betweens.size(); ++i) {
        const Between &b = betweens[i];
        if (b.t == t && b.from.constData() == from.constData() && b.to.constData() == to.constData()
            && b.from.size() == from.size() && b.to.size() == to.size()) {
            betweens.move(i, 0);
            return betweens.first().out;
        }
    }
    const QVector<int> of = keptPartners(from, to);
    QVector<bool> paired(to.size(), false);
    for (int j : of)
        if (j >= 0)
            paired[j] = true;
    Frame out;
    int next = 0;       // newcomers are slipped in where they sit in the next drawing
    const auto arrivals = [&](int upTo) {
        for (; next < upTo; ++next)
            if (!paired[next] && !to[next].use)
                out.append(fading(to[next], t));
    };
    for (int i = 0; i < from.size(); ++i) {
        const int j = of[i];
        if (j < 0) {
            out.append(fading(from[i], 1 - t));
            continue;
        }
        arrivals(j);
        out.append(sameStroke(from[i], to[j]) ? from[i] : inBetween(from[i], to[j], t));
    }
    arrivals(to.size());
    betweens.prepend({from, to, t, out});
    if (betweens.size() > 8)        // onion skin asks for six at once
        betweens.removeLast();
    return out;
}

bool glides(const Document &doc, int layer, int frame)
{
    return frame + 1 < doc.frameCount() && doc.tween(layer, frame).on;
}

bool frameMoves(const Document &doc, int frame)
{
    if (frame < 0 || frame >= doc.frameCount() || doc.hold(frame) < 2)
        return false;
    for (int l = 0; l < doc.layerCount(); ++l)
        if (doc.layers()[l].visible && glides(doc, l, frame))
            return true;
    return false;
}

Frame drawingAt(const Document &doc, int layer, int frame, int tick)
{
    if (tick <= 0 || !glides(doc, layer, frame))
        return doc.drawing(layer, frame);
    const double t = eased(double(tick) / doc.hold(frame), doc.tween(layer, frame).ease);
    return between(doc.drawing(layer, frame), doc.drawing(layer, frame + 1), t);
}

QVector<Moment> moments(const Document &doc)
{
    QVector<Moment> all;
    for (int f = 0; f < doc.frameCount(); ++f) {
        if (!frameMoves(doc, f)) {
            all.append({f, 0, doc.hold(f)});
            continue;
        }
        for (int tick = 0; tick < doc.hold(f); ++tick)
            all.append({f, tick, 1});
    }
    return all;
}
