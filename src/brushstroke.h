// The brush: turns the trail of a painted mark into the outline of the shape it leaves.
#pragma once
#include <QPainterPath>
#include <QPointF>
#include <QVector>

namespace brush {

struct Sample {
    QPointF pos;
    double width;   // how wide the mark is here, in page units
};
using Trail = QVector<Sample>;

// The outline of the mark with round ends, made of a few curves. Overlapping parts are merged, so no two
// outlines cross: one goes round the outside and one round each opening. It is meant to be filled with the
// winding rule (already set on the result).
// smoothing 0..100 steadies the hand; pixel = size of one screen pixel in page units.
// With merge off the outline may cross itself: it fills the same but costs far less for a long scribble,
// which is what a mark still being painted needs.
QPainterPath outline(const Trail &trail, int smoothing, double pixel, bool merge = true);

} // namespace brush
