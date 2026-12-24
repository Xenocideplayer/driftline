// The brush: paint solid marks in the fill colour; a pen's pressure makes them wider and narrower.
#include "brushstroke.h"
#include "canvas.h"

#include <QPainter>
#include <QSettings>
#include <algorithm>
#include <cmath>

namespace {

// How much wider a leaning pen paints: like the side of a pencil lead, the touching end is stretched the
// way the pen leans (up to 2.5 times), so strokes across the lean widen and strokes along it do not.
// A pen held the way one writes (under 15 degrees) is not widened.
double leanFactor(QPointF tilt, QPointF heading)
{
    const double lean = std::hypot(tilt.x(), tilt.y());
    const double stretch = 1 + 1.5 * qBound(0.0, (lean - 15) / 45, 1.0);
    const double length = std::hypot(heading.x(), heading.y());
    if (stretch <= 1)
        return 1;
    if (length <= 0)
        return (1 + stretch) / 2;      // a dot has no direction yet
    const double along = QPointF::dotProduct(heading, tilt) / (length * lean);
    return std::sqrt(stretch * stretch * (1 - std::min(1.0, along * along)) + along * along);
}

class BrushTool : public CanvasTool {
public:
    using CanvasTool::CanvasTool;

    QVector<ToolOption> options() override
    {
        Canvas *c = canvas;
        return {
            sliderOption("Size", 2, 120, [c] { return int(c->settings.brushSize); },
                         [c](int v) { c->settings.brushSize = v; }, "How wide the brush is."),
            sliderOption("Smoothing", 0, 100, [c] { return c->settings.brushSmoothing; },
                         [c](int v) { c->settings.brushSmoothing = v; },
                         "Low keeps every detail of your hand; high makes flowing curves."),
            checkOption("Pressure", [c] { return int(c->settings.brushPressure); },
                        [c](int on) { c->settings.brushPressure = on; },
                        "With a drawing tablet, pressing harder paints a wider mark."),
            sliderOption("Pen firmness", 0, 100, [c] { return c->settings.penFirmness; },
                         [c](int v) {
                             c->settings.penFirmness = v;
                             QSettings().setValue("pen/firmness", v);
                         },
                         "For drawing tablets. Low: a light touch already paints wide. "
                         "High: you press harder for a wide mark."),
            checkOption("Tilt", [c] { return int(c->settings.brushTilt); },
                        [c](int on) { c->settings.brushTilt = on; },
                        "With a drawing tablet, leaning the pen over paints wider, "
                        "like shading with the side of a pencil."),
            checkOption("Paint behind", [c] { return int(c->settings.paintBehind); },
                        [c](int on) { c->settings.paintBehind = on; },
                        "New paint goes underneath what is already in this drawing."),
        };
    }

    bool press(const Pointer &p) override
    {
        m_pixel = canvas->pixel();
        m_heading = QPointF();
        m_trail = {{p.doc, width(p)}};
        m_last = p.screen;
        doc->checkpoint();
        show();
        return true;
    }

    void drag(const Pointer &p) override
    {
        if (QLineF(p.screen, m_last).length() >= 1) {      // one point per screen pixel is plenty
            // Looking a few points back keeps the direction steady.
            m_heading = p.doc - m_trail[std::max(0, int(m_trail.size()) - 3)].pos;
            if (m_trail.size() == 1 && p.pen && canvas->settings.brushTilt)      // now the dot has a direction
                m_trail[0].width *= leanFactor(p.tilt, m_heading) / leanFactor(p.tilt, {});
            m_trail.append({p.doc, width(p)});
            m_last = p.screen;
        } else if (width(p) > m_trail.last().width) {
            m_trail.last().width = width(p);               // pressing harder on the spot
        } else {
            return;
        }
        show();
    }

    void release(const Pointer &p) override
    {
        drag(p);
        show(true);         // tidied up once, now that the mark is complete
        m_trail.clear();
        doc->commit();
        emit canvas->acted("brush");
    }

    void cancel() override
    {
        m_trail.clear();
        doc->restoreCheckpoint();
        doc->dropCheckpoint();
    }

    QCursor cursor() const override { return Qt::BlankCursor; }

    // The pointer is a ring the size of the brush.
    void paintScreen(QPainter &p) override
    {
        if (!canvas->underMouse())
            return;
        const double r = canvas->settings.brushSize / 2;
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(Qt::white, 3));
        p.drawEllipse(canvas->pointer().screen, r, r);
        p.setPen(QPen(QColor(40, 40, 40), 1));
        p.drawEllipse(canvas->pointer().screen, r, r);
    }

private:
    // Size is in screen pixels, so zooming in paints finer marks. A pen presses it down to a fifth, and
    // leaning it over widens it.
    double width(const Pointer &p) const
    {
        const ToolSettings &set = canvas->settings;
        return set.brushSize * m_pixel * (p.pen && set.brushPressure ? 0.2 + 0.8 * p.pressure : 1.0)
               * (p.pen && set.brushTilt ? leanFactor(p.tilt, m_heading) : 1.0);
    }

    // The mark goes into the real drawing while it is being painted, so it already looks exactly as it
    // will when the button is let go. Each step starts again from the untouched drawing. Merging the outline
    // where it overlaps changes nothing to look at and is slow for a long scribble, so it waits for the end.
    void show(bool finished = false)
    {
        const ToolSettings &set = canvas->settings;
        doc->restoreCheckpoint();
        Stroke mark;
        mark.path = brush::outline(m_trail, set.brushSmoothing, m_pixel, finished);
        mark.color = set.fillColor;
        mark.fill = true;
        mark.brush = set.fillStyle.brush(mark.path.boundingRect());
        Frame &drawing = doc->strokes();
        drawing.insert(set.paintBehind ? 0 : drawing.size(), mark);
        canvas->update();
    }

    brush::Trail m_trail;
    QPointF m_last;          // screen position of the last point kept
    QPointF m_heading;       // which way the mark is going, for the tilt
    double m_pixel = 1;      // the zoom when the mark was started
};

} // namespace

CanvasTool *makeBrushTool(Canvas *canvas) { return new BrushTool(canvas); }
