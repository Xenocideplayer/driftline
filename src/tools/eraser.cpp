// The eraser: rubs out the parts of lines and fills it passes over, or whole shapes at a touch.
#include "canvas.h"

#include <QPainter>
#include <QPainterPathStroker>

namespace {

class EraserTool : public CanvasTool {
public:
    using CanvasTool::CanvasTool;

    QVector<ToolOption> options() override
    {
        Canvas *c = canvas;
        return {
            sliderOption("Size", 6, 120, [c] { return int(c->settings.eraserSize); },
                         [c](int v) { c->settings.eraserSize = v; }, "How big the eraser is."),
            checkOption("Whole lines", [c] { return int(c->settings.eraseWhole); },
                        [c](int on) {
                            c->settings.eraseWhole = on;
                            if (on)
                                emit c->acted("wholeerase");
                        },
                        "One touch removes the entire line or shape."),
        };
    }

    bool press(const Pointer &p) override
    {
        m_trail = {p.doc};
        m_pixel = canvas->pixel();
        m_toldAboutCopy = false;
        m_last = p.screen;
        doc->checkpoint();
        erase(true);
        return true;
    }

    void drag(const Pointer &p) override
    {
        if (QLineF(p.screen, m_last).length() < 2)
            return;
        m_trail.append(p.doc);
        m_last = p.screen;
        erase(false);
    }

    void release(const Pointer &) override
    {
        if (m_trail.size() > 2)
            erase(true);
        m_trail.clear();
        if (m_erased) {
            doc->commit();
            emit canvas->acted("erase");
        } else {
            doc->dropCheckpoint();
        }
    }

    void cancel() override
    {
        m_trail.clear();
        doc->restoreCheckpoint();
        doc->dropCheckpoint();
    }

    QCursor cursor() const override { return Qt::BlankCursor; }

    // The pointer is a ring the size of the eraser.
    void paintScreen(QPainter &p) override
    {
        if (!canvas->underMouse())
            return;
        const double r = canvas->settings.eraserSize / 2;
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(Qt::white, 3));
        p.drawEllipse(canvas->pointer().screen, r, r);
        p.setPen(QPen(QColor(40, 40, 40), 1));
        p.drawEllipse(canvas->pointer().screen, r, r);
    }

private:
    bool touchesCopy(const Stroke &copy, const QPainterPath &swept, const geo::Poly &trail, double radius) const
    {
        const Frame parts = doc->expanded(Frame{copy});
        for (const Stroke &part : parts) {
            bool touched = false;
            if (part.fill)
                touched = swept.intersects(part.path);
            else
                geo::cutPath(part.path, trail, radius + part.width / 2, &touched);
            if (touched)
                return true;
        }
        return false;
    }

    // While dragging, only the newest stretch is rubbed out of what is already on the page, so a long drag
    // does not get slower and slower. Letting go does it once more, whole, from the untouched drawing.
    void erase(bool whole)
    {
        const geo::Poly trail = whole ? m_trail : m_trail.mid(m_trail.size() - 2);
        if (whole) {
            doc->restoreCheckpoint();
            m_erased = false;
        }
        const ToolSettings &set = canvas->settings;
        const double radius = set.eraserSize / 2 * m_pixel;
        Frame result;

        // The area the eraser has swept, for cutting into filled shapes. It is worked out in screen pixels
        // and then put on the page, so that it is as round far zoomed in as anywhere else.
        const QTransform toPage(m_pixel, 0, 0, m_pixel, trail.first().x(), trail.first().y());
        QPainterPath swept;
        if (trail.size() == 1) {
            swept.addEllipse(QPointF(0, 0), set.eraserSize / 2, set.eraserSize / 2);
        } else {
            QPainterPath line(QPointF(0, 0));
            for (const QPointF &q : std::as_const(trail))
                line.lineTo((q - trail.first()) / m_pixel);
            QPainterPathStroker stroker;
            stroker.setWidth(set.eraserSize);
            stroker.setCapStyle(Qt::RoundCap);
            stroker.setJoinStyle(Qt::RoundJoin);
            stroker.setCurveThreshold(0.1);
            swept = stroker.createStroke(line);
            swept.setFillRule(Qt::WindingFill);
        }
        swept = toPage.map(swept);

        for (const Stroke &s : std::as_const(doc->strokes())) {
            const double reach = radius + s.width / 2;
            const QRectF area = QPolygonF(trail).boundingRect().adjusted(-reach, -reach, reach, reach);
            const QRectF box = s.path.controlPointRect().adjusted(-1e-3, -1e-3, 1e-3, 1e-3);
            if (!box.intersects(area)) {
                result.append(s);
                continue;
            }
            if (s.fill) {
                Stroke rest = s;
                bool touched = false;
                if (s.isInstance())                           // by what it shows, not the box around it
                    touched = touchesCopy(s, swept, trail, radius);
                else
                    rest.path = geo::cutArea(s.path, swept, m_pixel, &touched);
                if (!touched) {
                    result.append(s);
                    continue;
                }
                if (s.isInstance() && !set.eraseWhole) {      // a placed symbol cannot be rubbed out in part
                    if (!m_toldAboutCopy)
                        emit canvas->notice("A copy of a symbol can't be partly rubbed out. Break it apart "
                                            "first (Ctrl+B), or edit the symbol.");
                    m_toldAboutCopy = true;
                    result.append(s);
                    continue;
                }
                m_erased = true;
                rest.words.reset();                           // cut lettering can no longer be retyped
                if (!set.eraseWhole && !rest.path.isEmpty())
                    result.append(rest);
                continue;
            }
            // The eraser removes whatever part of the drawn line (including its thickness) it covers.
            Stroke rest = s;
            bool touched = false;
            rest.path = geo::cutPath(s.path, trail, reach, &touched);
            if (touched)
                rest.words.reset();
            m_erased = m_erased || touched;
            if (!touched)
                result.append(s);
            else if (!set.eraseWhole && !rest.path.isEmpty())
                result.append(rest);
        }
        doc->strokes() = result;
        canvas->update();
    }

    geo::Poly m_trail;
    double m_pixel = 1;  // one screen pixel on the page, as the drag began
    QPointF m_last;      // screen position of the last point kept
    bool m_erased = false;
    bool m_toldAboutCopy = false;   // said once for each time the button goes down
};

} // namespace

CanvasTool *makeEraserTool(Canvas *canvas) { return new EraserTool(canvas); }
