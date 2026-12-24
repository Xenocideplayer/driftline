#include "textshape.h"

#include <QFontMetricsF>

Stroke textShape(const QString &text, const QFont &font, double size, QPointF topLeft, const QColor &color)
{
    // Outlines are taken at a large fixed size and scaled, so they are smooth curves, free of the small
    // adjustments fonts make to fit the screen's pixels.
    const double drawn = 256;
    QFont f = font;
    f.setPixelSize(int(drawn));
    f.setHintingPreference(QFont::PreferNoHinting);
    f.setStyleStrategy(QFont::ForceOutline);
    const QFontMetricsF metrics(f);

    QPainterPath path;
    double y = metrics.ascent();
    const QStringList lines = text.split(QChar('\n'));
    for (const QString &line : lines) {
        path.addText(QPointF(0, y), f, line);
        y += metrics.lineSpacing();
    }
    path.setFillRule(Qt::WindingFill);      // letters are made of overlapping outlines

    Stroke shape;
    const double scale = size / drawn;
    shape.path = QTransform::fromTranslate(topLeft.x(), topLeft.y()).scale(scale, scale).map(path);
    shape.path.setFillRule(Qt::WindingFill);
    shape.color = color;
    shape.width = 0;
    shape.fill = true;
    return shape;
}
