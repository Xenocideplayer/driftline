// Vector geometry: curve fitting, shape tidying and line cutting.
#pragma once
#include <QPainterPath>
#include <QPointF>
#include <QVector>

namespace geo {

using Poly = QVector<QPointF>;

struct Cubic {
    QPointF p0, p1, p2, p3;
    QPointF at(double t) const;
    Cubic sub(double t0, double t1) const;
    static Cubic line(QPointF a, QPointF b);
    bool isStraight() const;
};
using Chain = QVector<Cubic>;                // one continuous subpath

QVector<Chain> toChains(const QPainterPath &path);
QPainterPath toPath(const QVector<Chain> &chains);
void appendChain(QPainterPath &path, const Chain &chain);
bool isClosed(const Chain &chain);

QVector<Poly> flatten(const QPainterPath &path, double tolerance);
double distanceToSegment(QPointF p, QPointF a, QPointF b);
double distanceToPoly(QPointF p, const Poly &poly);
double polyLength(const Poly &poly);
Poly resample(const Poly &poly, double spacing);

// pixel = size of one screen pixel in drawing units, so zoomed-in work keeps its detail.
QPainterPath smoothStroke(const Poly &raw, int amount, double pixel); // amount 0..100
QPainterPath inkStroke(const Poly &raw, double pixel);                // follow the hand closely
QPainterPath tidyStroke(const Poly &raw, double pixel);               // recognise simple shapes

// What is left of a path after removing everything within radius of the eraser trail.
QPainterPath cutPath(const QPainterPath &path, const Poly &trail, double radius, bool *removed);

} // namespace geo
