// The eraser on every kind of shape, checked against the slow and obvious way of rubbing out: what the
// eraser passed over is gone, and everything else looks exactly as it did.
#include "harness.h"

#include "textshape.h"

#include <QElapsedTimer>
#include <QPainter>

class EraserTests : public GuiTest {
    Q_OBJECT

    // Looks closely at a point on the page; the point stays where it was on the screen.
    void lookAt(QPointF target, double zoom)
    {
        canvas->fitPage();
        canvas->zoomAt(QPointF(canvas->width() / 2.0, canvas->height() / 2.0), 1);
        canvas->zoomAt(canvas->toScreen(target), zoom / canvas->zoom());
    }

    QPointF px(double x, double y) const { return canvas->toDoc(QPointF(x, y)); }   // a screen pixel, on the page

    QImage view() const
    {
        QImage image(canvas->size(), QImage::Format_RGB32);
        image.fill(Qt::white);
        return image;
    }

    void aim(QPainter &p) const
    {
        const QPointF origin = canvas->toScreen({0, 0});
        p.translate(origin);
        p.scale(canvas->zoom(), canvas->zoom());
    }

    QImage picture() const
    {
        QImage image = view();
        QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing);             // so that a hair's difference is a faint one
        aim(p);
        Canvas::paintFrame(p, doc->strokes(), QRectF(px(0, 0), px(canvas->width(), canvas->height())), QColor(), 0,
                           doc->symbols());
        return image;
    }

    // Where a round eraser `extra` screen pixels bigger than the real one would have been.
    QImage rubbed(const geo::Poly &trail, double extra) const
    {
        QImage image = view();
        QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing);
        const double width = canvas->settings.eraserSize + extra;
        p.setPen(QPen(Qt::black, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::black);
        if (trail.size() == 1) {
            p.setPen(Qt::NoPen);
            p.drawEllipse(canvas->toScreen(trail[0]), width / 2, width / 2);
        } else {
            geo::Poly screen;
            for (const QPointF &q : trail)
                screen.append(canvas->toScreen(q));
            p.drawPolyline(screen);
        }
        return image;
    }

    static int apart(QRgb a, QRgb b)
    {
        return std::max({std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)), std::abs(qBlue(a) - qBlue(b))});
    }

    // Rubs along the trail with the real tool and returns a complaint, or nothing when all is well.
    QString rub(const geo::Poly &trail)
    {
        canvas->setTool(Tool::Eraser);
        const QImage before = picture();
        drag(canvas, trail);
        const QImage after = picture();
        // Where a drawn line is cut its new end is round, so half its thickness to each side may go too.
        double thick = 0;
        for (const Stroke &s : std::as_const(doc->strokes()))
            thick = std::max(thick, s.fill ? 0 : s.width * canvas->zoom());
        const QImage wide = rubbed(trail, 4 + 2 * thick), narrow = rubbed(trail, -4);
        int changed = 0, left = 0, cleared = 0;
        for (int y = 0; y < after.height(); ++y) {
            for (int x = 0; x < after.width(); ++x) {
                const QRgb was = before.pixel(x, y), is = after.pixel(x, y);
                if (qRed(wide.pixel(x, y)) > 250 && apart(was, is) > 48)
                    ++changed;                                   // away from the eraser: nothing may change
                if (qRed(narrow.pixel(x, y)) < 5) {              // under the eraser: clean paper
                    if (apart(is, qRgb(255, 255, 255)) > 48)
                        ++left;
                    else if (apart(was, is) > 48)
                        ++cleared;
                }
            }
        }
        if (!shots.isEmpty()) {
            before.save(shots + QString("/eraser-%1-a.png").arg(m_shot));
            after.save(shots + QString("/eraser-%1-b.png").arg(m_shot++));
        }
        if (changed || left)
            return QString("%1 pixels changed away from the eraser, %2 left under it").arg(changed).arg(left);
        if (!cleared)
            return "nothing was rubbed out";
        return {};
    }

    static Stroke filled(const QPainterPath &path, const QColor &color = QColor(0, 150, 150))
    {
        Stroke s;
        s.path = path;
        s.color = color;
        s.fill = true;
        return s;
    }

    static Stroke line(const QPainterPath &path, double width)
    {
        Stroke s;
        s.path = path;
        s.width = width;
        return s;
    }

    int m_shot = 0;

private slots:
    void aLongHairlineFarZoomedIn()
    {
        // A thin line right across the page, and the eraser a few thousandths of the page wide.
        QPainterPath path(QPointF(0, 300));
        path.lineTo(800, 300);
        doc->strokes().append(line(path, 0.002));
        const QPointF spot(412.3456, 300);
        lookAt(spot, 10000);
        const QPointF at = canvas->toScreen(spot);
        QCOMPARE(rub({px(at.x(), at.y() - 60), px(at.x(), at.y() + 60)}), QString());
        QCOMPARE(doc->strokes().size(), 1);
        QCOMPARE(geo::toChains(doc->strokes()[0].path).size(), 2);
        const QRectF gap(spot.x() - 0.01, 299, 0.02, 2);
        for (const geo::Chain &chain : geo::toChains(doc->strokes()[0].path))
            QVERIFY(!gap.contains(chain.first().p0) || !gap.contains(chain.last().p3));
        // The ends of the cut are where the edge of the eraser was.
        const double reach = (canvas->settings.eraserSize / 2) * canvas->pixel() + 0.001;
        const geo::Chain first = geo::toChains(doc->strokes()[0].path).first();
        QVERIFY(std::abs(first.last().p3.x() - (spot.x() - reach)) < 0.05 * canvas->pixel());
    }

    void aLongCurveFarZoomedIn()
    {
        QPainterPath path(QPointF(50, 500));
        path.cubicTo(300, -200, 500, 800, 750, 100);
        doc->strokes().append(line(path, 0.01));
        const QPointF spot = path.pointAtPercent(path.percentAtLength(path.length() * 0.37));
        for (double zoom : {300.0, 10000.0}) {
            lookAt(spot, zoom);
            const QPointF at = canvas->toScreen(spot);
            canvas->setTool(Tool::Eraser);
            click(canvas, px(at.x(), at.y()));
            QCOMPARE(geo::toChains(doc->strokes()[0].path).size(), 2);
            canvas->undo();
            canvas->settings.eraseWhole = true;
            click(canvas, px(at.x(), at.y()));
            QVERIFY(doc->strokes().isEmpty());
            canvas->undo();
            canvas->settings.eraseWhole = false;
        }
    }

    void fillsOfEveryKind_data()
    {
        QTest::addColumn<int>("kind");
        QTest::addColumn<double>("zoom");
        for (double zoom : {0.0, 12.0, 400.0}) {
            const QByteArray z = zoom > 0 ? QByteArray::number(zoom) : QByteArray("fit");
            int kind = 0;
            for (const char *name : {"box", "oval", "ring", "overlapping", "words", "brush mark", "blend"})
                QTest::addRow("%s at %s", name, z.constData()) << kind++ << zoom;
        }
    }

    void fillsOfEveryKind()
    {
        QFETCH(int, kind);
        QFETCH(double, zoom);
        QPainterPath path;
        Stroke shape;
        if (kind == 0) {
            path.addRect(250, 180, 300, 240);
        } else if (kind == 1) {
            path.addEllipse(QPointF(400, 300), 170, 130);
        } else if (kind == 2) {                       // a hole, the odd-even way
            path.addEllipse(QPointF(400, 300), 170, 130);
            path.addEllipse(QPointF(400, 300), 90, 60);
        } else if (kind == 3) {                       // two outlines that overlap, as imported artwork has
            path.setFillRule(Qt::WindingFill);
            path.addRect(250, 180, 200, 200);
            path.addEllipse(QPointF(450, 330), 120, 100);
        } else if (kind == 4) {
            shape = textShape("Rub out", QFont("Arial"), 150, {130, 220}, QColor(40, 60, 160));
            QVERIFY(!shape.path.isEmpty());
        } else if (kind == 5) {
            canvas->setTool(Tool::Brush);
            canvas->settings.brushSize = 30;
            geo::Poly loop;
            for (int i = 0; i <= 80; ++i) {
                const double a = i * 2.6 * M_PI / 80 - 2;
                loop.append(QPointF(400 + 150 * std::cos(a), 300 + 110 * std::sin(a)) + QPointF(i, 0));
            }
            drag(canvas, loop);
            QCOMPARE(doc->strokes().size(), 1);
            shape = doc->strokes().takeFirst();
        } else {
            path.addRoundedRect(250, 180, 300, 240, 40, 40);
        }
        if (shape.path.isEmpty())
            shape = filled(path);
        if (kind == 6) {
            QLinearGradient blend(250, 180, 550, 420);
            blend.setColorAt(0, Qt::red);
            blend.setColorAt(1, Qt::blue);
            shape.brush = blend;
        }
        doc->strokes() = {shape};

        // Somewhere on the outline, so that the eraser crosses an edge.
        const QPointF edge = shape.path.pointAtPercent(0.21);
        if (zoom > 0)
            lookAt(edge, zoom);
        const QPointF at = canvas->toScreen(edge);
        const geo::Poly trail = {px(at.x() - 90, at.y() - 70), px(at.x() - 20, at.y() + 10), px(at.x() + 60, at.y() - 5),
                                 px(at.x() + 130, at.y() + 80), px(at.x() + 30, at.y() + 120)};
        QCOMPARE(rub(trail), QString());
        QVERIFY(doc->strokes().size() == 1 && doc->strokes()[0].fill);
        QVERIFY(doc->strokes()[0].brush == shape.brush);
        QVERIFY(doc->strokes()[0].words.isNull());
        canvas->undo();
        QVERIFY(sameFrame(doc->strokes(), {shape}));
    }

    void aDabInTheMiddleMakesAHole()
    {
        QPainterPath path;
        path.addRect(0, 0, 800, 600);
        doc->strokes().append(filled(path));
        for (double zoom : {0.0, 10000.0}) {
            if (zoom > 0)
                lookAt({401.234, 299.876}, zoom);
            const QPointF at(canvas->width() / 2.0, canvas->height() / 2.0);
            QCOMPARE(rub({px(at.x(), at.y())}), QString());
            const double r = canvas->settings.eraserSize / 2 * canvas->pixel();
            const QPainterPath &left = doc->strokes()[0].path;
            QVERIFY(!left.contains(px(at.x(), at.y())));
            QVERIFY(left.contains(px(at.x(), at.y()) + QPointF(r * 1.05, 0)));
            QVERIFY(!left.contains(px(at.x(), at.y()) + QPointF(r * 0.95, 0)));
            QVERIFY(left.contains(QPointF(5, 5)));
            canvas->undo();
        }
    }

    // A touch of the eraser on one side must not turn the curves of the rest of the shape into corners.
    void theRestOfAShapeKeepsItsCurves()
    {
        QPainterPath path;
        path.addEllipse(QPointF(400, 300), 250, 250);
        doc->strokes().append(filled(path));
        canvas->setTool(Tool::Eraser);
        click(canvas, {650, 300});
        const QPainterPath left = doc->strokes()[0].path;
        QVERIFY(!left.contains(QPointF(648, 300)));
        double worst = 0;
        for (const geo::Chain &chain : geo::toChains(left))
            for (const geo::Cubic &c : chain)
                for (double t : {0.25, 0.5, 0.75}) {
                    const QPointF q = c.at(t);
                    if (q.x() < 600)
                        worst = std::max(worst, std::abs(std::hypot(q.x() - 400, q.y() - 300) - 250));
                }
        QVERIFY2(worst < 0.09,           // four curves only come within 0.07 of a circle this size
                 qPrintable(QString::number(worst)));
    }

    void aLongRubOverLetteringIsQuick()
    {
        doc->strokes().append(textShape("Driftline draws", QFont("Arial"), 110, {40, 200}, Qt::black));
        canvas->setTool(Tool::Eraser);
        geo::Poly trail;
        for (int i = 0; i <= 300; ++i)
            trail.append(QPointF(40 + i * 2.4, 260 + 40 * std::sin(i / 9.0)));
        QElapsedTimer timer;
        timer.start();
        drag(canvas, trail);
        qInfo() << "a rub of" << trail.size() << "points took" << timer.elapsed() << "ms";
        QVERIFY(timer.elapsed() < 60000);     // loose: only a rub that all but hangs, on a busy computer too
        QVERIFY(doc->strokes().size() == 1);
    }
};

DRIFT_TEST(EraserTests)
#include "test_eraser.moc"
