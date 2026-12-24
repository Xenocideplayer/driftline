// How new and picked shapes are filled: one colour, a blend of colours, or a picture. A style is described
// against the box of the shape it fills, so the same style suits shapes of any size.
#pragma once
#include <QBrush>
#include <QImage>
#include <QPointF>
#include <QRectF>

struct FillStyle {
    enum Kind { Plain, Straight, Round, Picture };
    Kind kind = Plain;
    QGradientStops stops{{0, QColor(0, 150, 150)}, {1, QColor(Qt::white)}};
    QImage picture;
    QPointF shift{0, 0};       // the middle of the blend or picture, away from the box's, in box widths/heights
    double size = 1;           // 1 = just fits the shape
    double angle = 0;          // degrees, clockwise

    // The brush that fills a shape with this box. Plain (and Picture without a picture) gives Qt::NoBrush.
    QBrush brush(const QRectF &box) const;
    // The style a brush on a shape with this box was made with (nearest match for imported ones).
    static FillStyle of(const QBrush &brush, const QRectF &box);
};
