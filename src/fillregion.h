// The paint bucket's thinking: which area a click should colour, worked out from the shapes themselves.
#pragma once
#include "document.h"

struct FillPlan {
    enum Kind { Nothing, Recolour, Insert };
    Kind kind = Nothing;
    int index = -1;         // Recolour: the fill to recolour. Insert: where the new fill goes in the drawing.
    QPainterPath path;      // Insert: the area to fill, reaching a little way under the lines around it
    QString reason;         // Nothing: why, in plain words
    bool spread = false;    // the colour ran from beside a line to every edge of the page: an open outline?
};

// frame: one drawing, bottom shape first. gap: breaks in an outline up to this size (page units) do not leak.
// pixel: the size of one screen pixel in page units, which sets how finely the edge is worked out.
FillPlan planFill(const Frame &frame, QPointF click, QSizeF page, double gap, double pixel);
