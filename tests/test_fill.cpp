// Blend and picture fills made with the Fill style panel, "No colour" for rectangles and ovals, and brush
// marks whose overlapping parts are merged.
#include "harness.h"

#include "brushstroke.h"
#include "fillpanel.h"
#include "palette.h"
#include "selection.h"

#include <QDockWidget>
#include <QPainter>
#include <QPushButton>
#include <QSlider>
#include <QTemporaryDir>

namespace {

const QColor Red("#e8483f"), Sky("#2f9be8");

// How many pairs of outline segments cross each other properly.
int crossings(const QPainterPath &path)
{
    QVector<QLineF> lines;
    for (const geo::Poly &poly : geo::flatten(path, 0.05))
        for (int i = 0; i + 1 < poly.size(); ++i)
            lines.append(QLineF(poly[i], poly[i + 1]));
    int count = 0;
    for (int i = 0; i < lines.size(); ++i)
        for (int j = i + 2; j < lines.size(); ++j) {
            const QPointF r = lines[i].p2() - lines[i].p1(), s = lines[j].p2() - lines[j].p1();
            const QPointF d = lines[j].p1() - lines[i].p1();
            const double den = r.x() * s.y() - r.y() * s.x();
            if (den == 0)
                continue;
            const double t = (d.x() * s.y() - d.y() * s.x()) / den, u = (d.x() * r.y() - d.y() * r.x()) / den;
            count += t > 0.02 && t < 0.98 && u > 0.02 && u < 0.98;
        }
    return count;
}

int outlines(const QPainterPath &path)
{
    int count = 0;
    for (int i = 0; i < path.elementCount(); ++i)
        count += path.elementAt(i).isMoveTo();
    return count;
}

} // namespace

class FillStyleTests : public GuiTest {
    Q_OBJECT

    FillPanel *panel() { return window->findChild<FillPanel *>(); }
    void openPanel()
    {
        if (canvas->tool() == Tool::Pencil)
            canvas->setTool(Tool::Rect);       // the button shows for tools that fill
        QTest::mouseClick(window->findChild<QToolButton *>("fillStyle"), Qt::LeftButton);
        QVERIFY(panel()->isVisible());
        canvas->fitPage();
    }
    void kind(const QString &name)
    {
        for (QPushButton *b : panel()->findChildren<QPushButton *>())
            if (b->text() == name) {
                QTest::mouseClick(b, Qt::LeftButton);
                return;
            }
        QFAIL("no such button");
    }
    void makeRect()
    {
        canvas->setTool(Tool::Rect);
        canvas->settings.shapeLine = false;
        drag(canvas, {{100, 100}, {400, 300}});
    }

private slots:
    void newShapesTakeAStraightBlend()
    {
        openPanel();
        canvas->setFillColor(Red);
        kind("Straight blend");
        makeRect();
        QCOMPARE(doc->strokes().size(), 1);
        const Stroke s = doc->strokes()[0];
        QVERIFY(s.brush.gradient() && s.brush.gradient()->type() == QGradient::LinearGradient);
        const QColor left = pixelAt({106, 200}), right = pixelAt({394, 200});
        QVERIFY(left.green() < 100 && right.green() > 220);          // red fading to white
        shot("fill-straight");
    }

    void pickedShapeCanBeBlendedMovedAndScaled()
    {
        canvas->setFillColor(Sky);
        makeRect();
        openPanel();
        canvas->setTool(Tool::Select);
        click(canvas, {250, 200});
        QCOMPARE(sel::selection(canvas).size(), 1);
        kind("Round blend");
        QVERIFY(doc->strokes()[0].brush.gradient());
        QCOMPARE(doc->strokes()[0].brush.gradient()->type(), QGradient::RadialGradient);
        QCOMPARE(sel::selection(canvas).size(), 1);
        auto radius = [this] {
            return static_cast<const QRadialGradient *>(doc->strokes()[0].brush.gradient())->radius();
        };
        auto middle = [this] {
            return static_cast<const QRadialGradient *>(doc->strokes()[0].brush.gradient())->center();
        };
        QCOMPARE(radius(), 150.0);
        panel()->findChild<QSlider *>("fillSize")->setValue(50);
        QCOMPARE(radius(), 75.0);

        // Dragging in the square moves it, and the whole drag is one undo step.
        QWidget *pad = panel()->findChild<QWidget *>("fillPreview");
        auto send = [pad](QEvent::Type type, QPointF at) {
            QMouseEvent e(type, at, pad->mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                          Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(pad, &e);
        };
        const QPointF before = middle();
        send(QEvent::MouseButtonPress, {90, 90});
        send(QEvent::MouseMove, {100, 90});
        send(QEvent::MouseMove, {125, 90});
        send(QEvent::MouseButtonRelease, {125, 90});
        QCOMPARE(middle(), before + QPointF(35.0 / 140 * 300, 0));
        shot("fill-round");
        canvas->undo();
        QCOMPARE(middle(), before);
        QCOMPARE(radius(), 75.0);

        // Picking the shape again shows its own settings.
        canvas->setTool(Tool::Select);
        click(canvas, {700, 500});
        click(canvas, {250, 200});
        QCOMPARE(panel()->findChild<QSlider *>("fillSize")->value(), 50);
        QCOMPARE(panel()->style().kind, FillStyle::Round);
        // One colour takes the blend away again.
        kind("One colour");
        QCOMPARE(doc->strokes()[0].brush.style(), Qt::NoBrush);
    }

    void pictureFillIsSavedAndBucketUsesIt()
    {
        QTemporaryDir dir;
        QImage picture(40, 40, QImage::Format_ARGB32_Premultiplied);
        picture.fill(Red);
        QVERIFY(picture.save(dir.filePath("p.png")));
        makeRect();
        openPanel();
        QVERIFY(!panel()->loadPicture(dir.filePath("missing.png")));
        QVERIFY(panel()->loadPicture(dir.filePath("p.png")));
        canvas->setTool(Tool::Bucket);
        click(canvas, {250, 200});
        QCOMPARE(doc->strokes()[0].brush.style(), Qt::TexturePattern);
        QCOMPARE(pixelAt({250, 200}), Red);
        QCOMPARE(pixelAt({110, 110}), Red);      // it covers the whole shape
        shot("fill-picture");
        QString error;
        QVERIFY(doc->save(dir.filePath("d.drift"), &error));
        QVERIFY(doc->load(dir.filePath("d.drift"), &error));
        QCOMPARE(doc->strokes()[0].brush.style(), Qt::TexturePattern);
    }

    void choosingTheCurrentFillColourFlattensAPickedBlend()
    {
        openPanel();
        canvas->setFillColor(Red);
        kind("Straight blend");
        makeRect();
        canvas->setTool(Tool::Select);
        click(canvas, {250, 200});
        canvas->setFillColor(Red);                   // the colour the Fill button already shows
        QCOMPARE(doc->strokes()[0].brush.style(), Qt::NoBrush);
        QCOMPARE(doc->strokes()[0].color, Red);
        canvas->undo();
        QVERIFY(doc->strokes()[0].brush.gradient());
    }

    void aPictureThatWillNotLoadLeavesTheFillAlone()
    {
        openPanel();
        kind("Straight blend");
        makeRect();
        canvas->setTool(Tool::Select);
        click(canvas, {250, 200});
        const QBrush before = doc->strokes()[0].brush;
        QTemporaryDir dir;
        // What the Picture button leaves behind when the chosen file cannot be read.
        QTimer::singleShot(0, this, [] {
            if (QWidget *box = QApplication::activeModalWidget())
                box->close();
        });
        kind("Picture");
        QVERIFY(!panel()->loadPicture(dir.filePath("missing.png")));
        panel()->findChild<QSlider *>("fillSize")->setValue(60);
        QVERIFY(doc->strokes()[0].brush == before || doc->strokes()[0].brush.gradient());
    }

    void turningAFillKeepsASizeTheSliderCannotShow()
    {
        makeRect();
        FillStyle big;
        big.kind = FillStyle::Straight;
        big.size = 5;                                // as an imported drawing may have
        const QRectF box = doc->strokes()[0].path.boundingRect();
        doc->checkpoint();
        doc->strokes()[0].brush = big.brush(box);
        doc->commit();
        openPanel();
        canvas->setTool(Tool::Select);
        click(canvas, {250, 200});
        panel()->findChild<QSlider *>("fillTurn")->setValue(90);
        const FillStyle now = FillStyle::of(doc->strokes()[0].brush, box);
        QVERIFY(std::abs(now.size - 5) < 1e-6);
        QVERIFY(std::abs(now.angle - 90) < 1e-6);
    }

    void bucketOnAShapeAlreadyFilledThatWayIsNoUndoStep()
    {
        openPanel();
        makeRect();
        kind("Round blend");
        canvas->setTool(Tool::Bucket);
        click(canvas, {250, 200});
        QVERIFY(doc->strokes()[0].brush.gradient());
        click(canvas, {250, 200});
        canvas->undo();                              // the first pour, not an empty second one
        QCOMPARE(doc->strokes()[0].brush.style(), Qt::NoBrush);
    }

    // While a mark is being painted its outline is not merged (slow for a long scribble); it must look the same.
    void theUnmergedOutlineFillsTheSameAndIsQuick()
    {
        brush::Trail trail;
        for (int i = 0; i < 3000; ++i) {             // colouring in one spot, round and round, for a long time
            const double a = i * 25.0 / 90, wob = i * 25.0 / 1700;
            trail.append({QPointF(200 + 100 * std::sin(a), 200 + 100 * std::sin(a * 1.37 + wob)), 18});
        }
        QElapsedTimer clock;
        clock.start();
        const QPainterPath rough = brush::outline(trail, 50, 1, false);
        QVERIFY2(clock.elapsed() < 1000, qPrintable(QString::number(clock.elapsed())));
        trail.resize(200);
        const QPainterPath before = brush::outline(trail, 50, 1, false), after = brush::outline(trail, 50, 1);
        int differ = 0, inside = 0;
        for (int y = 90; y <= 310; y += 3)
            for (int x = 90; x <= 310; x += 3) {
                inside += after.contains(QPointF(x, y));
                differ += before.contains(QPointF(x, y)) != after.contains(QPointF(x, y));
            }
        QVERIFY(inside > 500);
        QVERIFY2(differ < inside / 100, qPrintable(QString("%1 of %2").arg(differ).arg(inside)));
    }

    void stylesReadBackAsTheyWereMade()
    {
        const QRectF box(30, 40, 200, 100);
        FillStyle made;
        made.kind = FillStyle::Straight;
        made.shift = {0.25, -0.5};
        made.size = 1.5;
        made.angle = 30;
        for (FillStyle::Kind k : {FillStyle::Straight, FillStyle::Round, FillStyle::Picture}) {
            made.kind = k;
            made.picture = QImage(20, 10, QImage::Format_RGB32);
            made.picture.fill(Sky);
            const FillStyle back = FillStyle::of(made.brush(box), box);
            QCOMPARE(back.kind, k);
            QVERIFY(std::abs(back.size - 1.5) < 1e-6);
            QVERIFY(std::abs(back.shift.x() - 0.25) < 1e-6 && std::abs(back.shift.y() + 0.5) < 1e-6);
            if (k != FillStyle::Round)
                QVERIFY(std::abs(back.angle - 30) < 1e-6);
        }
    }

    void noColourForTheLineOrFillOfARectangle()
    {
        canvas->setTool(Tool::Rect);
        ColorButton *line = nullptr, *fill = nullptr;
        for (ColorButton *b : window->findChildren<ColorButton *>()) {
            if (b->text() == "Line")
                line = b;
            else if (b->text() == "Fill")
                fill = b;
        }
        QVERIFY(line && fill);
        auto pickNone = [this](ColorButton *button) {
            QTest::mouseClick(button, Qt::LeftButton);
            auto *popup = button->findChild<ColorPopup *>();
            QVERIFY(popup);
            for (const ColorPopup::Cell &cell : popup->cells())
                if (cell.kind == ColorPopup::NoColor) {
                    QTest::mouseClick(popup, Qt::LeftButton, {}, cell.rect.center());
                    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
                    return;
                }
            QFAIL("no 'No colour' choice");
        };
        pickNone(line);
        QVERIFY(!line->color().isValid());
        drag(canvas, {{100, 100}, {300, 250}});
        QCOMPARE(doc->strokes().size(), 1);
        QVERIFY(doc->strokes()[0].fill);
        // Other tools keep the line colour they had.
        canvas->setTool(Tool::Pencil);
        QVERIFY(line->color().isValid() && canvas->settings.color.isValid());
        canvas->setTool(Tool::Oval);
        QVERIFY(!line->color().isValid());
        canvas->setLineColor(Red);                   // choosing a colour brings the line back
        pickNone(fill);
        drag(canvas, {{400, 100}, {600, 250}});
        QCOMPARE(doc->strokes().size(), 2);
        QVERIFY(!doc->strokes()[1].fill);
        pickNone(line);
        drag(canvas, {{100, 300}, {300, 450}});
        QCOMPARE(doc->strokes().size(), 2);          // nothing to draw, and no empty undo step
        shot("no-colour");
    }

    void aBrushLoopBecomesCleanOutlines()
    {
        canvas->setTool(Tool::Brush);
        canvas->settings.brushSize = 30;
        geo::Poly loop{{80, 420}};
        for (int a = 0; a <= 360; a += 4)
            loop.append(QPointF(320 + 130 * std::sin(qDegreesToRadians(double(a))),
                                270 - 130 * std::cos(qDegreesToRadians(double(a)))));
        loop.append({560, 420});
        drag(canvas, loop);
        QCOMPARE(doc->strokes().size(), 1);
        const QPainterPath path = doc->strokes()[0].path;
        QCOMPARE(crossings(path), 0);
        QVERIFY(outlines(path) >= 2);                // the outside, and the open middle of the loop
        QVERIFY(!path.contains(QPointF(320, 270)));
        QVERIFY(path.contains(QPointF(450, 270)));
        QPainterPath oddEven = path;                 // clean outlines look the same under either rule
        oddEven.setFillRule(Qt::OddEvenFill);
        for (const QPointF &p : loop)
            QVERIFY(oddEven.contains(p));
        shot("brush-loop");
    }

    void aScribbleHasNoHolesAndNoOverlaps()
    {
        brush::Trail trail;
        for (int k = 0; k < 9; ++k)                  // back and forth, each pass overlapping the last
            for (int i = 0; i <= 40; ++i)
                trail.append({QPointF(k % 2 ? 300 - i * 5 : 100 + i * 5, 100 + k * 8 + i * 0.1), 24});
        const QPainterPath path = brush::outline(trail, 30, 1);
        QCOMPARE(outlines(path), 1);
        QCOMPARE(crossings(path), 0);
        QPainterPath oddEven = path;
        oddEven.setFillRule(Qt::OddEvenFill);
        for (int y = 104; y <= 160; y += 4)
            for (int x = 110; x <= 290; x += 10)
                QVERIFY2(oddEven.contains(QPointF(x, y)), qPrintable(QString("%1,%2").arg(x).arg(y)));
    }
};
DRIFT_TEST(FillStyleTests)
#include "test_fill.moc"
