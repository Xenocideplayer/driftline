// The pencil: draw freehand; the line smooths out (or tidies into a shape) as you go.
#include "canvas.h"

#include <QPainter>

namespace {

class PencilTool : public CanvasTool {
public:
    using CanvasTool::CanvasTool;

    QVector<ToolOption> options() override
    {
        Canvas *c = canvas;
        return {
            choiceOption("Pencil style", {"Tidy shapes", "Smooth", "As drawn"},
                         [c] { return int(c->settings.pencilMode); },
                         [c](int v) {
                             c->settings.pencilMode = PencilMode(v);
                             if (c->settings.pencilMode == PencilMode::Tidy)
                                 emit c->acted("tidy");
                         },
                         "Tidy shapes turns rough lines, boxes and circles into neat ones."),
            sliderOption("Smoothing", 0, 100, [c] { return c->settings.smoothing; },
                         [c](int v) {
                             c->settings.smoothing = v;
                             emit c->acted("smoothing");
                         },
                         "Low keeps every detail of your hand; high makes flowing curves."),
            thicknessOption(canvas),
        };
    }

    bool press(const Pointer &p) override
    {
        m_trail = {p.doc};
        m_last = p.screen;
        return true;
    }

    void drag(const Pointer &p) override
    {
        if (QLineF(p.screen, m_last).length() >= 1) {      // one point per screen pixel is plenty
            m_trail.append(p.doc);
            m_last = p.screen;
        }
    }

    void release(const Pointer &p) override
    {
        if (QLineF(p.screen, m_last).length() >= 1)
            m_trail.append(p.doc);
        finish();
        m_trail.clear();
    }

    void cancel() override { m_trail.clear(); }

    // The line being drawn is already smoothed, settling behind the pointer.
    void paint(QPainter &p, const QRectF &) override
    {
        if (m_trail.isEmpty())
            return;
        const ToolSettings &set = canvas->settings;
        const QPainterPath live = set.pencilMode == PencilMode::AsDrawn
                                      ? geo::inkStroke(m_trail, canvas->pixel())
                                      : geo::smoothStroke(m_trail, set.smoothing, canvas->pixel());
        p.strokePath(live, QPen(set.color, set.width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    }

private:
    void finish()
    {
        const ToolSettings &set = canvas->settings;
        const double pixel = canvas->pixel();
        // Close the loop if the line ends near where it began.
        if (m_trail.size() > 4 && geo::polyLength(m_trail) > 30 * pixel
            && QLineF(m_trail.first(), m_trail.last()).length() < 12 * pixel)
            m_trail.last() = m_trail.first();

        QPainterPath path;
        switch (set.pencilMode) {
        case PencilMode::Tidy: path = geo::tidyStroke(m_trail, pixel); break;
        case PencilMode::Smooth: path = geo::smoothStroke(m_trail, set.smoothing, pixel); break;
        case PencilMode::AsDrawn: path = geo::inkStroke(m_trail, pixel); break;
        }
        doc->checkpoint();
        doc->strokes().append({path, set.color, set.width});
        doc->commit();
        canvas->settle(int(doc->strokes().size()) - 1, m_trail);
        emit canvas->acted("pencil");
    }

    geo::Poly m_trail;
    QPointF m_last;      // screen position of the last point kept
};

} // namespace

CanvasTool *makePencilTool(Canvas *canvas) { return new PencilTool(canvas); }
