// Words on the page: typed text is turned into ordinary filled shapes, so it zooms, moves and erases like
// everything else.
#pragma once
#include "document.h"

#include <QFont>

// `size` is the height of the lettering in page units. The first line's top-left corner sits at `topLeft`.
// Returns a shape with an empty path when there is nothing to show.
Stroke textShape(const QString &text, const QFont &font, double size, QPointF topLeft, const QColor &color);
