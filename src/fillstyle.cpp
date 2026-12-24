#include "fillstyle.h"

#include <QTransform>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace {

struct Box {
    double w, h;
    QPointF centre;
    explicit Box(const QRectF &r)
        : w(std::max(r.width(), 1e-6)), h(std::max(r.height(), 1e-6)), centre(r.center())
    {
    }
    // Half the length of a straight blend that just covers the box at this angle.
    double reach(double radians) const
    {
        return (std::abs(w * std::cos(radians)) + std::abs(h * std::sin(radians))) / 2;
    }
};

} // namespace

QBrush FillStyle::brush(const QRectF &rect) const
{
    const Box box(rect);
    const QPointF middle = box.centre + QPointF(shift.x() * box.w, shift.y() * box.h);
    if (kind == Straight) {
        const double a = qDegreesToRadians(angle);
        const QPointF half = QPointF(std::cos(a), std::sin(a)) * box.reach(a) * size;
        QLinearGradient g(middle - half, middle + half);
        g.setStops(stops);
        return QBrush(g);
    }
    if (kind == Round) {
        QRadialGradient g(middle, std::max(box.w, box.h) / 2 * size);
        g.setStops(stops);
        return QBrush(g);
    }
    if (kind == Picture && !picture.isNull()) {
        const double fit = std::max(box.w / picture.width(), box.h / picture.height()) * size;
        QTransform place;
        place.translate(middle.x(), middle.y());
        place.rotate(angle);
        place.scale(fit, fit);
        place.translate(-picture.width() / 2.0, -picture.height() / 2.0);
        QBrush made(picture);
        made.setTransform(place);
        return made;
    }
    return QBrush();
}

FillStyle FillStyle::of(const QBrush &brush, const QRectF &rect)
{
    FillStyle style;
    const Box box(rect);
    const QTransform t = brush.transform();
    QPointF middle = box.centre;
    const QGradient *g = brush.gradient();
    if (g && g->type() == QGradient::LinearGradient) {
        const auto *linear = static_cast<const QLinearGradient *>(g);
        const QPointF from = t.map(linear->start()), to = t.map(linear->finalStop()), d = to - from;
        const double a = std::atan2(d.y(), d.x());
        style.kind = Straight;
        style.angle = qRadiansToDegrees(a);
        style.size = std::hypot(d.x(), d.y()) / 2 / std::max(box.reach(a), 1e-9);
        middle = (from + to) / 2;
    } else if (g && g->type() == QGradient::RadialGradient) {
        const auto *radial = static_cast<const QRadialGradient *>(g);
        style.kind = Round;
        style.size = radial->radius() * std::sqrt(std::abs(t.determinant())) / (std::max(box.w, box.h) / 2);
        middle = t.map(radial->center());
    } else if (brush.style() == Qt::TexturePattern && !brush.textureImage().isNull()) {
        style.kind = Picture;
        style.picture = brush.textureImage();
        const double w = style.picture.width(), h = style.picture.height();
        style.angle = qRadiansToDegrees(std::atan2(t.m12(), t.m11()));
        style.size = std::sqrt(std::abs(t.determinant())) / std::max(box.w / w, box.h / h);
        middle = t.map(QPointF(w / 2, h / 2));
    } else {
        return style;
    }
    if (g)
        style.stops = g->stops();
    style.shift = QPointF((middle.x() - box.centre.x()) / box.w, (middle.y() - box.centre.y()) / box.h);
    return style;
}
