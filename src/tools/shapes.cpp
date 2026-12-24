// The Line, Rectangle and Oval tools: press, drag, release.
#include "canvas.h"

#include <QLineF>
#include <QtMath>
#include <algorithm>
#include <cmath>

// The geometry of a drag, kept apart from the tools so it can be tested on its own (tests/test_shapes.cpp).
namespace shapes {

// Where a line from `from` ends when it may only run flat, upright or diagonally: the spot on the nearest
// of those eight directions that is closest to the pointer.
QPointF snapAngle(QPointF from, QPointF to)
{
    const QPointF d = to - from;
    const double step = M_PI / 4, angle = std::round(std::atan2(d.y(), d.x()) / step) * step;
    const QPointF along(std::cos(angle), std::sin(angle));
    return from + along * QPointF::dotProduct(d, along);
}

// The box a rectangle or oval fills for a drag. square: both sides as long as the longer pull.
// centred: the press point is the middle instead of a corner.
QRectF dragBox(QPointF from, QPointF to, bool square, bool centred)
{
    QPointF d = to - from;
    if (square) {
        const double side = std::max(std::abs(d.x()), std::abs(d.y()));
        d = QPointF(d.x() < 0 ? -side : side, d.y() < 0 ? -side : side);
    }
    return QRectF(centred ? from - d : from, from + d).normalized();
}

// radius is cut down to what fits, so a big amount on a small box gives a pill, never a tangle.
QPainterPath roundedRect(const QRectF &box, double radius)
{
    const double r = qBound(0.0, radius, std::min(box.width(), box.height()) / 2);
    QPainterPath path;
    if (r > 0)
        path.addRoundedRect(box, r, r);
    else
        path.addRect(box);
    return path;
}

} // namespace shapes

namespace {

class ShapeTool : public CanvasTool {
public:
    enum Kind { Line, Rect, Oval };
    ShapeTool(Canvas *canvas, Kind kind) : CanvasTool(canvas), m_kind(kind) {}

    QVector<ToolOption> options() override
    {
        Canvas *c = canvas;
        QVector<ToolOption> all{thicknessOption(canvas)};
        if (m_kind != Line)
            all.append(checkOption("Fill", [c] { return int(c->settings.shapeFill); },
                                   [c](int on) { c->settings.shapeFill = on; },
                                   "Colour the inside with the fill colour."));
        if (m_kind == Rect)
            all.append(sliderOption("Round corners", 0, 100, [c] { return int(c->settings.cornerRadius); },
                                    [c](int v) { c->settings.cornerRadius = v; },
                                    "How round the corners are. All the way left makes them sharp."));
        return all;
    }

    bool press(const Pointer &p) override
    {
        m_from = m_to = p;
        m_dragging = true;
        return true;
    }

    void drag(const Pointer &p) override { m_to = p; }

    // Shift or Alt pressed or let go mid-drag reshapes the preview straight away.
    void modifiersChanged(const Pointer &p) override
    {
        if (m_dragging)
            m_to = p;
    }

    void release(const Pointer &p) override
    {
        m_to = p;
        const Frame made = shape();
        m_dragging = false;
        const ToolSettings &set = canvas->settings;
        if (m_kind != Line && !set.shapeLine && !set.shapeFill)
            emit canvas->notice("Line and fill are both set to no colour, so there is nothing to draw.");
        if (made.isEmpty())
            return;
        doc->checkpoint();
        doc->strokes() += made;
        doc->commit();
        static const char *const Words[] = {"line", "rect", "oval"};
        emit canvas->acted(Words[m_kind]);
    }

    void cancel() override { m_dragging = false; }

    // The preview is painted from the very shapes a release would add, so it cannot differ from the result.
    void paint(QPainter &p, const QRectF &visible) override
    {
        if (m_dragging)
            Canvas::paintFrame(p, shape(), visible);
    }

private:
    // What the drag so far makes, bottom first: the filled inside (if wanted), then the outline.
    Frame shape() const
    {
        Frame made;
        // A slip of the hand while clicking should not leave a speck on the page.
        if (QLineF(m_from.screen, m_to.screen).length() < 3)
            return made;
        const ToolSettings &set = canvas->settings;
        const bool shift = m_to.mods & Qt::ShiftModifier, alt = m_to.mods & Qt::AltModifier;
        QPainterPath path;
        if (m_kind == Line) {
            path.moveTo(m_from.doc);
            path.lineTo(shift ? shapes::snapAngle(m_from.doc, m_to.doc) : m_to.doc);
        } else {
            const QRectF box = shapes::dragBox(m_from.doc, m_to.doc, shift, alt);
            if (box.isEmpty())      // a box with no inside is not a shape
                return made;
            if (m_kind == Rect)
                path = shapes::roundedRect(box, set.cornerRadius);
            else
                path.addEllipse(box);
            if (set.shapeFill && set.fillColor.isValid()) {
                Stroke inside{path, set.fillColor};
                inside.fill = true;
                inside.brush = set.fillStyle.brush(path.boundingRect());
                made.append(inside);
            }
        }
        // "No colour" for the line leaves just the filled inside.
        if (set.color.isValid() && (m_kind == Line || set.shapeLine))
            made.append({path, set.color, set.width});
        return made;
    }

    const Kind m_kind;
    Pointer m_from, m_to;
    bool m_dragging = false;
};

} // namespace

CanvasTool *makeLineTool(Canvas *canvas) { return new ShapeTool(canvas, ShapeTool::Line); }
CanvasTool *makeRectTool(Canvas *canvas) { return new ShapeTool(canvas, ShapeTool::Rect); }
CanvasTool *makeOvalTool(Canvas *canvas) { return new ShapeTool(canvas, ShapeTool::Oval); }
