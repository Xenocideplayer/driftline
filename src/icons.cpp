#include "icons.h"
#include "appicon.h"

#include <QPainter>
#include <QPainterPath>

namespace {

const QColor Ink(38, 50, 66);
const QColor Teal(0, 150, 150);
const QColor Coral(240, 110, 90);
const QColor Sun(255, 190, 70);

template <typename F>
QIcon make(F draw)
{
    QPixmap pm(64, 64);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(Ink, 4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    draw(p);
    p.end();
    return QIcon(pm);
}

QPainterPath poly(std::initializer_list<QPointF> pts)
{
    QPainterPath path;
    path.addPolygon(QPolygonF(QVector<QPointF>(pts)));
    path.closeSubpath();
    return path;
}

} // namespace

QIcon toolIcon(Tool tool)
{
    return make([tool](QPainter &p) {
        switch (tool) {
        case Tool::Select:
            p.setBrush(Qt::white);
            p.drawPath(poly({{16, 6}, {16, 48}, {27, 39}, {35, 57}, {43, 53}, {35, 36}, {49, 35}}));
            break;
        case Tool::Pencil:
            p.setBrush(Sun);
            p.drawPath(poly({{42, 8}, {56, 22}, {26, 52}, {12, 38}}));
            p.setBrush(Qt::white);
            p.drawPath(poly({{12, 38}, {26, 52}, {8, 57}}));
            break;
        case Tool::Brush: {
            p.setBrush(Sun);
            p.drawPath(poly({{47, 6}, {58, 17}, {38, 39}, {26, 27}}));
            QPainterPath tip(QPointF(26, 27));
            tip.lineTo(38, 39);
            tip.cubicTo(36, 54, 20, 59, 7, 57);
            tip.cubicTo(16, 50, 13, 36, 26, 27);
            p.setBrush(Teal);
            p.drawPath(tip);
            break;
        }
        case Tool::Line:
            p.drawLine(QPointF(13, 51), QPointF(51, 13));
            p.setBrush(Qt::white);
            p.drawEllipse(QPointF(13, 51), 6, 6);
            p.drawEllipse(QPointF(51, 13), 6, 6);
            break;
        case Tool::Rect:
            p.setBrush(QColor(140, 212, 208));
            p.drawRect(QRectF(9, 15, 46, 34));
            break;
        case Tool::Oval:
            p.setBrush(QColor(250, 176, 160));
            p.drawEllipse(QPointF(32, 32), 24, 18);
            break;
        case Tool::Bucket: {
            p.setBrush(Qt::white);
            p.drawPath(poly({{10, 30}, {30, 10}, {52, 32}, {32, 52}}));
            p.setBrush(Teal);
            p.drawPath(poly({{15, 35}, {47, 35}, {32, 50}}));
            QPainterPath drop(QPointF(54, 38));
            drop.cubicTo(62, 50, 60, 58, 54, 58);
            drop.cubicTo(48, 58, 46, 50, 54, 38);
            p.drawPath(drop);
            p.drawLine(QPointF(30, 10), QPointF(22, 4));
            break;
        }
        case Tool::Eraser:
            p.setBrush(Coral);
            p.drawPath(poly({{34, 10}, {55, 31}, {33, 53}, {12, 32}}));
            p.setBrush(Qt::white);
            p.drawPath(poly({{12, 32}, {22, 22}, {43, 43}, {33, 53}}));
            p.drawLine(QPointF(30, 57), QPointF(56, 57));
            break;
        case Tool::Eyedropper:
            p.setBrush(Qt::white);
            p.drawPath(poly({{36, 20}, {44, 28}, {22, 50}, {12, 52}, {14, 42}}));
            p.setBrush(Coral);
            p.drawPath(poly({{40, 12}, {52, 24}, {46, 30}, {34, 18}}));
            p.drawEllipse(QPointF(50, 14), 8, 8);
            break;
        case Tool::Text:
            p.setPen(QPen(Ink, 7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawLine(QPointF(14, 14), QPointF(50, 14));
            p.drawLine(QPointF(32, 14), QPointF(32, 52));
            p.setPen(QPen(Teal, 4, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(22, 52), QPointF(42, 52));
            break;
        }
    });
}

QIcon appIcon()
{
    QIcon icon;
    for (int size : appIconSizes())
        icon.addPixmap(QPixmap::fromImage(appIconImage(size)));
    return icon;
}

QIcon swatchIcon(const QColor &color)
{
    return make([&](QPainter &p) {
        p.setPen(QPen(QColor(90, 90, 90), 3));
        p.setBrush(color);
        p.drawRoundedRect(QRectF(6, 6, 52, 52), 8, 8);
    });
}
