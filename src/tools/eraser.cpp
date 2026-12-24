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
        m_toldAboutCopy = false;
        m_last = p.screen;
        doc->checkpoint();
        erase();
        return true;
    }

    void drag(const Pointer &p) override
    {
        if (QLineF(p.screen, m_last).length() < 2)
            return;
        m_trail.append(p.doc);
        m_last = p.screen;
        erase();
    }

    void release(const Pointer &) override
    {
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
    void erase()
    {
        // Always erase from the untouched drawing, using the whole trail so far.
        doc->restoreCheckpoint();
        const ToolSettings &set = canvas->settings;
        const double radius = set.eraserSize / 2 * canvas->pixel();
        Frame result;
        m_erased = false;

        // The area the eraser has swept, for cutting into filled shapes.
        QPainterPath swept;
        swept.addEllipse(m_trail.first(), radius, radius);
        if (m_trail.size() > 1) {
            QPainterPath line(m_trail.first());
            for (const QPointF &q : std::as_const(m_trail))
                line.lineTo(q);
            QPainterPathStroker stroker;
            stroker.setWidth(radius * 2);
            stroker.setCapStyle(Qt::RoundCap);
            stroker.setJoinStyle(Qt::RoundJoin);
            stroker.setCurveThreshold(radius / 50);
            swept = swept.united(stroker.createStroke(line).simplified());
        }

        for (const Stroke &s : std::as_const(doc->strokes())) {
            const double reach = radius + s.width / 2;
            const QRectF area = QPolygonF(m_trail).boundingRect().adjusted(-reach, -reach, reach, reach);
            const QRectF box = s.path.controlPointRect().adjusted(-1e-3, -1e-3, 1e-3, 1e-3);
            if (!box.intersects(area)) {
                result.append(s);
                continue;
            }
            if (s.fill) {
                if (!swept.intersects(s.path)) {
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
                Stroke rest = s;
                rest.words.reset();                           // cut lettering can no longer be retyped
                rest.path = s.path.subtracted(swept);
                if (!set.eraseWhole && !rest.path.isEmpty())
                    result.append(rest);
                continue;
            }
            // The eraser removes whatever part of the drawn line (including its thickness) it covers.
            Stroke rest = s;
            bool touched = false;
            rest.path = geo::cutPath(s.path, m_trail, reach, &touched);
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
    QPointF m_last;      // screen position of the last point kept
    bool m_erased = false;
    bool m_toldAboutCopy = false;   // said once for each time the button goes down
};

} // namespace

CanvasTool *makeEraserTool(Canvas *canvas) { return new EraserTool(canvas); }
