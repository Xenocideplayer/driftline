// The paint bucket: one click pours the fill colour into the area under the pointer.
#include "canvas.h"
#include "fillregion.h"

namespace {

class BucketTool : public CanvasTool {
public:
    using CanvasTool::CanvasTool;

    QVector<ToolOption> options() override
    {
        Canvas *c = canvas;
        return {choiceOption("Close gaps", {"Off", "Small", "Medium", "Large"},
                             [c] { return c->settings.closeGaps; }, [c](int v) { c->settings.closeGaps = v; },
                             "Fills a shape even when its outline has small breaks in it.")};
    }

    bool press(const Pointer &p) override
    {
        static const double gapPixels[] = {0, 3, 6, 12};
        const double pixel = canvas->pixel();
        const double gap = gapPixels[qBound(0, canvas->settings.closeGaps, 3)] * pixel;
        const Frame &drawing = std::as_const(*doc).strokes();
        const FillPlan plan = planFill(drawing, p.doc, doc->page, gap, pixel);
        const QColor color = canvas->settings.fillColor;

        if (plan.kind == FillPlan::Nothing) {
            emit canvas->notice(plan.reason);
            return false;
        }
        const FillStyle &style = canvas->settings.fillStyle;
        if (plan.kind == FillPlan::Recolour && drawing[plan.index].color == color
            && drawing[plan.index].brush == style.brush(drawing[plan.index].path.boundingRect()))
            return false;       // already filled like this: nothing to undo
        doc->checkpoint();
        if (plan.kind == FillPlan::Recolour) {
            Stroke &shape = doc->strokes()[plan.index];
            shape.color = color;
            shape.brush = style.brush(shape.path.boundingRect());
        } else {
            Stroke shape;
            shape.path = plan.path;
            shape.color = color;
            shape.fill = true;
            shape.brush = style.brush(shape.path.boundingRect());
            doc->strokes().insert(plan.index, shape);
        }
        doc->commit();
        emit canvas->acted("fill");
        if (plan.spread)
            emit canvas->notice("That shape is not closed, so the colour spread. "
                                "Undo, then try Close gaps or finish the outline.");
        return false;           // a click does it all; there is no drag
    }
};

} // namespace

CanvasTool *makeBucketTool(Canvas *canvas) { return new BucketTool(canvas); }
