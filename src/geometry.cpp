#include "geometry.h"

#include <QLineF>
#include <QPolygonF>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace geo {
namespace {

double dot(QPointF a, QPointF b) { return a.x() * b.x() + a.y() * b.y(); }
double len(QPointF a) { return std::hypot(a.x(), a.y()); }
QPointF unit(QPointF a) { const double l = len(a); return l > 0 ? a / l : QPointF(0, 0); }
QPointF lerp(QPointF a, QPointF b, double t) { return a + (b - a) * t; }

// ---------- curve fitting (least-squares cubic with recursive splitting) ----------

Cubic leastSquares(const Poly &p, const QVector<double> &u, QPointF t1, QPointF t2)
{
    const QPointF first = p.first(), last = p.last();
    double c00 = 0, c01 = 0, c11 = 0, x0 = 0, x1 = 0;
    for (int i = 0; i < p.size(); ++i) {
        const double t = u[i], s = 1 - t;
        const double b0 = s * s * s, b1 = 3 * s * s * t, b2 = 3 * s * t * t, b3 = t * t * t;
        const QPointF a1 = t1 * b1, a2 = t2 * b2;
        const QPointF rest = p[i] - (first * (b0 + b1) + last * (b2 + b3));
        c00 += dot(a1, a1);
        c01 += dot(a1, a2);
        c11 += dot(a2, a2);
        x0 += dot(a1, rest);
        x1 += dot(a2, rest);
    }
    const double det = c00 * c11 - c01 * c01;
    double alpha1 = 0, alpha2 = 0;
    if (std::abs(det) > 1e-12) {
        alpha1 = (x0 * c11 - x1 * c01) / det;
        alpha2 = (c00 * x1 - c01 * x0) / det;
    }
    const double chord = len(last - first);
    const double total = polyLength(p);
    if (alpha1 <= chord * 1e-6 || alpha2 <= chord * 1e-6 || alpha1 > total || alpha2 > total)
        alpha1 = alpha2 = chord / 3;
    return {first, first + t1 * alpha1, last + t2 * alpha2, last};
}

void fit(const Poly &p, QPointF t1, QPointF t2, double tolerance, Chain &out, int depth)
{
    if (p.size() == 2) {
        const double d = len(p[1] - p[0]) / 3;
        out.append({p[0], p[0] + t1 * d, p[1] + t2 * d, p[1]});
        return;
    }
    QVector<double> u(p.size());
    u[0] = 0;
    for (int i = 1; i < p.size(); ++i)
        u[i] = u[i - 1] + len(p[i] - p[i - 1]);
    for (int i = 1; i < p.size(); ++i)
        u[i] /= u.last() > 0 ? u.last() : 1;

    Cubic c;
    int worst = p.size() / 2;
    for (int round = 0; round < 6; ++round) {
        c = leastSquares(p, u, t1, t2);
        double error = 0;
        for (int i = 1; i + 1 < p.size(); ++i) {
            const double d = len(c.at(u[i]) - p[i]);
            if (d > error) {
                error = d;
                worst = i;
            }
        }
        if (error <= tolerance) {
            out.append(c);
            return;
        }
        if (error > tolerance * 4)
            break;
        // Newton step: move each parameter closer to its nearest point on the curve.
        for (int i = 1; i + 1 < p.size(); ++i) {
            const double t = u[i], s = 1 - t;
            const QPointF d = c.at(t) - p[i];
            const QPointF d1 = (c.p1 - c.p0) * (3 * s * s) + (c.p2 - c.p1) * (6 * s * t)
                               + (c.p3 - c.p2) * (3 * t * t);
            const QPointF d2 = (c.p2 - c.p1 * 2 + c.p0) * (6 * s) + (c.p3 - c.p2 * 2 + c.p1) * (6 * t);
            const double den = dot(d1, d1) + dot(d, d2);
            if (std::abs(den) > 1e-12)
                u[i] = qBound(0.0, t - dot(d, d1) / den, 1.0);
        }
    }
    if (depth > 30) {
        out.append(c);
        return;
    }
    worst = qBound(1, worst, int(p.size()) - 2);
    QPointF middle = unit(p[worst - 1] - p[worst + 1]);
    if (middle.isNull())
        middle = unit(p[worst - 1] - p[worst]);
    fit(p.mid(0, worst + 1), t1, middle, tolerance, out, depth + 1);
    fit(p.mid(worst), -middle, t2, tolerance, out, depth + 1);
}

// Sharp turns are kept as corners instead of being rounded away.
QVector<int> findCorners(const Poly &p, int window)
{
    QVector<double> turn(p.size(), 0);
    for (int i = window; i + window < p.size(); ++i) {
        const QPointF a = unit(p[i] - p[i - window]), b = unit(p[i + window] - p[i]);
        turn[i] = std::acos(qBound(-1.0, dot(a, b), 1.0));
    }
    QVector<int> corners{0};
    for (int i = window; i + window < p.size(); ++i) {
        if (turn[i] < qDegreesToRadians(62.0))
            continue;
        bool peak = true;
        for (int j = i - window; j <= i + window && peak; ++j)
            peak = turn[j] < turn[i] || (turn[j] == turn[i] && j >= i);
        if (peak)
            corners.append(i);
    }
    corners.append(p.size() - 1);
    return corners;
}

QPainterPath fitPoints(const Poly &raw, double spacing, int passes, double tolerance)
{
    QPainterPath path;
    if (raw.isEmpty())
        return path;
    Poly p = resample(raw, spacing);
    if (p.size() < 2 || polyLength(p) < spacing) {       // a tap makes a dot
        path.moveTo(raw.first());
        path.lineTo(raw.first() + QPointF(spacing * 0.05, 0));
        return path;
    }
    const QVector<int> corners = findCorners(p, 5);
    Chain chain;
    for (int c = 0; c + 1 < corners.size(); ++c) {
        Poly part = p.mid(corners[c], corners[c + 1] - corners[c] + 1);
        for (int pass = 0; pass < passes; ++pass) {
            const Poly before = part;
            for (int i = 1; i + 1 < part.size(); ++i)
                part[i] = (before[i - 1] + before[i] * 2 + before[i + 1]) / 4;
        }
        if (part.size() < 2)
            continue;
        const int k = std::min(3, int(part.size()) - 1);
        fit(part, unit(part[k] - part[0]), unit(part[part.size() - 1 - k] - part.last()),
            tolerance, chain, 0);
    }
    appendChain(path, chain);
    return path;
}

// Keep only the points needed to stay within 'eps' of the original (Douglas-Peucker).
Poly simplify(const Poly &p, double eps)
{
    if (p.size() < 3)
        return p;
    double worst = 0;
    int at = 0;
    for (int i = 1; i + 1 < p.size(); ++i) {
        const double d = distanceToSegment(p[i], p.first(), p.last());
        if (d > worst) {
            worst = d;
            at = i;
        }
    }
    if (worst <= eps)
        return {p.first(), p.last()};
    Poly a = simplify(p.mid(0, at + 1), eps);
    a.removeLast();
    return a + simplify(p.mid(at), eps);
}

void flattenCubic(const Cubic &c, double t0, double t1, double tolerance, int depth,
                  QVector<double> &ts)
{
    const double d = std::max(distanceToSegment(c.p1, c.p0, c.p3), distanceToSegment(c.p2, c.p0, c.p3));
    if (d <= tolerance || depth >= 14) {
        ts.append(t1);
        return;
    }
    const double mid = (t0 + t1) / 2;
    flattenCubic(c.sub(0, 0.5), t0, mid, tolerance, depth + 1, ts);
    flattenCubic(c.sub(0.5, 1), mid, t1, tolerance, depth + 1, ts);
}

QVector<double> flatParams(const Cubic &c, double tolerance)
{
    QVector<double> ts{0};
    // Split once first so that loops and S-shapes are not mistaken for straight lines.
    flattenCubic(c.sub(0, 0.5), 0, 0.5, tolerance, 1, ts);
    flattenCubic(c.sub(0.5, 1), 0.5, 1, tolerance, 1, ts);
    return ts;
}

} // namespace

QPointF Cubic::at(double t) const
{
    const double s = 1 - t;
    return p0 * (s * s * s) + p1 * (3 * s * s * t) + p2 * (3 * s * t * t) + p3 * (t * t * t);
}

Cubic Cubic::sub(double t0, double t1) const
{
    auto blossom = [this](double a, double b, double c) {
        const QPointF q0 = lerp(p0, p1, a), q1 = lerp(p1, p2, a), q2 = lerp(p2, p3, a);
        return lerp(lerp(q0, q1, b), lerp(q1, q2, b), c);
    };
    return {blossom(t0, t0, t0), blossom(t0, t0, t1), blossom(t0, t1, t1), blossom(t1, t1, t1)};
}

Cubic Cubic::line(QPointF a, QPointF b) { return {a, lerp(a, b, 1.0 / 3), lerp(a, b, 2.0 / 3), b}; }

bool Cubic::isStraight() const
{
    return len(p1 - lerp(p0, p3, 1.0 / 3)) < 1e-7 && len(p2 - lerp(p0, p3, 2.0 / 3)) < 1e-7;
}

QVector<Chain> toChains(const QPainterPath &path)
{
    QVector<Chain> chains;
    Chain current;
    QPointF pos;
    for (int i = 0; i < path.elementCount(); ++i) {
        const QPainterPath::Element e = path.elementAt(i);
        if (e.isMoveTo()) {
            if (!current.isEmpty())
                chains.append(current);
            current.clear();
            pos = e;
        } else if (e.isLineTo()) {
            if (QPointF(e) != pos)
                current.append(Cubic::line(pos, e));
            pos = e;
        } else {
            const QPointF c2 = path.elementAt(i + 1), end = path.elementAt(i + 2);
            current.append({pos, e, c2, end});
            pos = end;
            i += 2;
        }
    }
    if (!current.isEmpty())
        chains.append(current);
    return chains;
}

void appendChain(QPainterPath &path, const Chain &chain)
{
    if (chain.isEmpty())
        return;
    path.moveTo(chain.first().p0);
    for (const Cubic &c : chain) {
        if (c.isStraight())
            path.lineTo(c.p3);
        else
            path.cubicTo(c.p1, c.p2, c.p3);
    }
}

QPainterPath toPath(const QVector<Chain> &chains)
{
    QPainterPath path;
    for (const Chain &c : chains)
        appendChain(path, c);
    return path;
}

bool isClosed(const Chain &chain)
{
    return !chain.isEmpty() && len(chain.first().p0 - chain.last().p3) < 1e-6;
}

QVector<Poly> flatten(const QPainterPath &path, double tolerance)
{
    QVector<Poly> out;
    for (const Chain &chain : toChains(path)) {
        Poly poly{chain.first().p0};
        for (const Cubic &c : chain) {
            const QVector<double> ts = flatParams(c, tolerance);
            for (int i = 1; i < ts.size(); ++i)
                poly.append(c.at(ts[i]));
        }
        out.append(poly);
    }
    return out;
}

double distanceToSegment(QPointF p, QPointF a, QPointF b)
{
    const QPointF d = b - a;
    const double l2 = dot(d, d);
    const double t = l2 > 0 ? qBound(0.0, dot(p - a, d) / l2, 1.0) : 0;
    return len(p - (a + d * t));
}

double distanceToPoly(QPointF p, const Poly &poly)
{
    if (poly.size() == 1)
        return len(p - poly.first());
    double best = 1e300;
    for (int i = 0; i + 1 < poly.size(); ++i)
        best = std::min(best, distanceToSegment(p, poly[i], poly[i + 1]));
    return best;
}

double polyLength(const Poly &poly)
{
    double total = 0;
    for (int i = 1; i < poly.size(); ++i)
        total += len(poly[i] - poly[i - 1]);
    return total;
}

Poly resample(const Poly &poly, double spacing)
{
    if (poly.size() < 2 || spacing <= 0)
        return poly;
    const double total = polyLength(poly);
    const int count = qBound(1, int(std::ceil(total / spacing)), 4000);
    const double step = total / count;
    Poly out{poly.first()};
    double walked = 0, next = step;
    for (int i = 1; i < poly.size(); ++i) {
        const double d = len(poly[i] - poly[i - 1]);
        while (d > 0 && next <= walked + d && out.size() < count) {
            out.append(lerp(poly[i - 1], poly[i], (next - walked) / d));
            next += step;
        }
        walked += d;
    }
    out.append(poly.last());
    return out;
}

QPainterPath smoothStroke(const Poly &raw, int amount, double pixel)
{
    return fitPoints(raw, 3 * pixel, 1 + amount / 8, (0.8 + amount * 0.045) * pixel);
}

QPainterPath inkStroke(const Poly &raw, double pixel)
{
    return fitPoints(raw, 2 * pixel, 1, 0.6 * pixel);
}

QPainterPath tidyStroke(const Poly &raw, double pixel)
{
    const Poly p = resample(raw, 3 * pixel);
    const double total = polyLength(p);
    if (p.size() < 3 || total < 12 * pixel)
        return inkStroke(raw, pixel);

    QPainterPath path;
    const double chord = len(p.last() - p.first());
    double bend = 0;
    for (const QPointF &q : p)
        bend = std::max(bend, distanceToSegment(q, p.first(), p.last()));
    if (bend < std::max(5 * pixel, chord * 0.06) && chord > total * 0.85) {
        path.moveTo(p.first());
        path.lineTo(p.last());
        return path;
    }

    const QRectF box = QPolygonF(p).boundingRect();
    const double diag = std::hypot(box.width(), box.height());
    const bool closed = chord < std::max(total * 0.12, 12 * pixel);
    if (closed && box.width() > 8 * pixel && box.height() > 8 * pixel) {
        const QPointF c = box.center();
        double error = 0;
        for (const QPointF &q : p)
            error += std::abs(std::hypot((q.x() - c.x()) / (box.width() / 2),
                                         (q.y() - c.y()) / (box.height() / 2)) - 1);
        if (error / p.size() < 0.075) {
            path.addEllipse(box);
            return path;
        }
        // Start the outline at the point farthest from the centre, which is a true corner.
        Poly loop = p;
        if (chord < 3 * pixel)
            loop.removeLast();
        int start = 0;
        for (int i = 1; i < loop.size(); ++i)
            if (len(loop[i] - c) > len(loop[start] - c))
                start = i;
        Poly turned = loop.mid(start) + loop.mid(0, start);
        turned.append(turned.first());
        int far = 0;
        for (int i = 1; i < turned.size(); ++i)
            if (len(turned[i] - turned[0]) > len(turned[far] - turned[0]))
                far = i;
        Poly corners = simplify(turned.mid(0, far + 1), diag * 0.07);
        corners.removeLast();
        corners += simplify(turned.mid(far), diag * 0.07);
        corners.removeLast();
        if (corners.size() == 4) {
            bool square = true;
            for (int i = 0; i < 4; ++i) {
                const QPointF e = corners[(i + 1) % 4] - corners[i];
                const double a = std::abs(std::atan2(e.y(), e.x())) * 180 / M_PI;
                const double off = std::min({a, std::abs(a - 90), std::abs(a - 180)});
                square = square && off < 13;
            }
            if (square) {
                path.addRect(box);
                return path;
            }
        }
        if (corners.size() >= 3 && corners.size() <= 6) {
            path.moveTo(corners.first());
            for (int i = 1; i < corners.size(); ++i)
                path.lineTo(corners[i]);
            path.lineTo(corners.first());
            return path;
        }
        return smoothStroke(raw, 60, pixel);
    }

    const Poly straight = simplify(p, std::max(7 * pixel, diag * 0.04));
    if (straight.size() > 8)
        return smoothStroke(raw, 60, pixel);
    path.moveTo(straight.first());
    for (int i = 1; i < straight.size(); ++i)
        path.lineTo(straight[i]);
    return path;
}

QPainterPath cutPath(const QPainterPath &path, const Poly &trail, double radius, bool *removed)
{
    *removed = false;
    if (trail.isEmpty())
        return path;
    auto erased = [&](QPointF q) { return distanceToPoly(q, trail) <= radius; };
    const QRectF reach = QPolygonF(trail).boundingRect().adjusted(-radius, -radius, radius, radius);
    QVector<Chain> kept;
    for (const Chain &chain : toChains(path)) {
        QVector<Chain> pieces;
        Chain current;
        auto finish = [&] {
            if (!current.isEmpty())
                pieces.append(current);
            current.clear();
        };
        for (const Cubic &c : chain) {
            const double approx = len(c.p1 - c.p0) + len(c.p2 - c.p1) + len(c.p3 - c.p2);
            const QRectF hull = QPolygonF({c.p0, c.p1, c.p2, c.p3}).boundingRect();
            if (hull.right() < reach.left() || hull.left() > reach.right()
                || hull.bottom() < reach.top() || hull.top() > reach.bottom()) {
                current.append(c);
                continue;
            }
            const int steps = qBound(8, int(approx / (radius / 4)) + 1, 2000);
            auto boundary = [&](double a, double b) {   // erased state differs at a and b
                const bool at = erased(c.at(a));
                for (int i = 0; i < 30; ++i) {
                    const double m = (a + b) / 2;
                    (erased(c.at(m)) == at ? a : b) = m;
                }
                return (a + b) / 2;
            };
            double start = 0;
            bool inside = erased(c.at(0));
            if (inside) {
                *removed = true;
                finish();
            }
            for (int i = 1; i <= steps; ++i) {
                const double t = double(i) / steps;
                const bool now = erased(c.at(t));
                if (now == inside)
                    continue;
                const double edge = boundary(double(i - 1) / steps, t);
                if (now) {
                    *removed = true;
                    if (edge - start > 1e-6)
                        current.append(c.sub(start, edge));
                    finish();
                } else {
                    start = edge;
                }
                inside = now;
            }
            if (!inside) {
                if (start == 0)
                    current.append(c);
                else if (1 - start > 1e-6)
                    current.append(c.sub(start, 1));
            }
        }
        finish();
        // A closed loop cut in one place should stay one piece.
        if (pieces.size() > 1 && isClosed(chain)
            && len(pieces.last().last().p3 - pieces.first().first().p0) < 1e-6) {
            pieces.first() = pieces.last() + pieces.first();
            pieces.removeLast();
        }
        kept += pieces;
    }
    return toPath(kept);
}

} // namespace geo
