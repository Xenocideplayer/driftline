// The colour picker: click a line or a filled area to use its colour.
#include "canvas.h"
#include "palette.h"

#include <QPainter>

namespace {

// One colour standing for a whole gradient: each colour counts for as much of the gradient as it covers.
QColor average(const QGradientStops &stops)
{
    if (stops.isEmpty())
        return QColor(128, 128, 128);       // Qt draws a gradient without colours from black to white
    double sum[4] = {0, 0, 0, 0}, at = 0;
    QColor last = stops.first().second;
    auto cover = [&](double to, const QColor &next) {
        const double share = (to - at) / 2;
        sum[0] += share * (last.redF() + next.redF());
        sum[1] += share * (last.greenF() + next.greenF());
        sum[2] += share * (last.blueF() + next.blueF());
        sum[3] += share * (last.alphaF() + next.alphaF());
        at = to;
        last = next;
    };
    for (const QGradientStop &stop : stops)
        cover(stop.first, stop.second);
    cover(1, last);
    return QColor::fromRgbF(float(sum[0]), float(sum[1]), float(sum[2]), float(sum[3]));
}

QColor colorOf(const Stroke &s)
{
    if (const QGradient *gradient = s.brush.gradient())     // lines can be drawn with a blend or picture too
        return average(gradient->stops());
    if (s.brush.style() == Qt::TexturePattern)      // a picture: shrinking it to one dot blends all of it
        return s.brush.textureImage().scaled(1, 1, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).pixelColor(0, 0);
    return s.color;
}

// What a click would pick up; an invalid colour means there is nothing there.
struct Pick {
    QColor color;
    bool fill = false;
};

class EyedropperTool : public CanvasTool {
public:
    using CanvasTool::CanvasTool;

    bool worksOnLockedLayers() const override { return true; }   // it only looks

    bool press(const Pointer &p) override
    {
        const Pick pick = pickAt(p.doc);
        if (!pick.color.isValid())
            return false;
        if (pick.fill)
            canvas->setFillColor(pick.color);
        else
            canvas->setLineColor(pick.color);
        swatches::remember(pick.color);
        emit canvas->acted("pick");
        canvas->usePreviousTool();
        return false;
    }

    // A small swatch beside the pointer shows what a click would pick up.
    void paintScreen(QPainter &p) override
    {
        const Pick pick = canvas->underMouse() ? pickAt(canvas->pointer().doc) : Pick();
        if (!pick.color.isValid())
            return;
        const QRectF box(canvas->pointer().screen + QPointF(14, 14), QSizeF(24, 24));
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);              // a white rim keeps it readable over any drawing
        p.drawRoundedRect(box.adjusted(-2, -2, 2, 2), 6, 6);
        swatches::paint(p, box, pick.color);
    }

private:
    // The topmost shape under a point on the page, looking through every layer that is showing.
    Pick pickAt(QPointF at) const
    {
        const Frame shown = doc->expanded(doc->flattened(doc->current()));
        const double pixel = canvas->pixel();
        for (int i = shown.size() - 1; i >= 0; --i) {
            const Stroke &s = shown[i];
            if (!(s.fill ? s.path.contains(at) : touchesLine(s, at, pixel)))
                continue;
            const QColor color = colorOf(s);
            if (color.alpha() > 0)          // a shape nobody can see has no colour to give
                return {color, s.fill};
        }
        return {};
    }

    static bool touchesLine(const Stroke &s, QPointF at, double pixel)
    {
        // Thin lines get a few pixels of slack so they are not fiddly to hit.
        const double reach = s.width / 2 + 3 * pixel;
        if (!s.path.controlPointRect().adjusted(-reach, -reach, reach, reach).contains(at))
            return false;
        const QVector<geo::Poly> polys = geo::flatten(s.path, pixel / 4);
        for (const geo::Poly &poly : polys)
            if (geo::distanceToPoly(at, poly) <= reach)
                return true;
        return false;
    }
};

} // namespace

CanvasTool *makeEyedropperTool(Canvas *canvas) { return new EyedropperTool(canvas); }
