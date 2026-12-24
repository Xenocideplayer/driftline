// The thinking behind the Select tool: what a click lands on, which shapes a box touches, and how
// a line bends or a corner moves when it is dragged. No widgets here, only shapes.
#pragma once
#include "document.h"
#include "geometry.h"

class Canvas;

namespace sel {

// The topmost shape at a point, or -1. A line counts when the point is within 'tolerance' of its
// ink, a fill when the point is inside it or that close to its edge.
int shapeAt(const Frame &frame, QPointF point, double tolerance);

// Every shape a rectangle touches, bottom first.
QVector<int> shapesTouching(const Frame &frame, const QRectF &box);

// What a press on an outline takes hold of: a curve to bend, or a corner (or loose end) to move.
struct Grab {
    enum Kind { None, Bend, Corner };
    Kind kind = None;
    int chain = 0;      // which continuous piece of the outline
    int index = 0;      // Bend: which curve of the chain. Corner: which join; join k is where curve k
                        // starts, and the far end of an open chain is join number chain.size()
    double t = 0;       // Bend: how far along the curve, 0..1
    QPointF point;      // the spot on the outline that was grabbed
};
Grab grabAt(const QPainterPath &path, QPointF point, double tolerance);

// The outline after dragging what was grabbed to 'target'. A corner or loose end simply moves there,
// straight edges staying straight. A bend pulls the line through 'target': the whole smooth stretch
// around the grab follows, as far as the nearest corner or loose end each way, and those stay put.
// Always start from the outline as it was when the drag began, so a long drag does not pile up
// small errors.
QPainterPath reshaped(const QPainterPath &path, const Grab &grab, QPointF target);

Frame moved(const Frame &frame, const QVector<int> &which, QPointF by);
// Carried along by any matrix: turned, slanted and so on.
Frame mapped(const Frame &frame, const QVector<int> &which, const QTransform &matrix);
// Stretched or squeezed by sx across and sy down, the point 'fixed' staying where it is.
Frame scaled(const Frame &frame, const QVector<int> &which, QPointF fixed, double sx, double sy);
QRectF bounds(const Frame &frame, const QVector<int> &which);

// The shapes of the current drawing that the Select tool is holding right now, lowest first.
QVector<int> selection(const Canvas *canvas);
// Has the Select tool (which must be the active one) pick these shapes of the current drawing.
void select(Canvas *canvas, const QVector<int> &shapes);

// Fills the picked shapes the way the fill settings say. join: one undo step with the change before.
void setFill(Canvas *canvas, bool join);
// A slider was let go: the next thickness change to what is picked is an undo step of its own.
void endSlide(Canvas *canvas);

} // namespace sel
