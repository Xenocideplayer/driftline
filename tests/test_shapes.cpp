// The Line, Rectangle and Oval tools and the Eyedropper.
#include "harness.h"
#include "palette.h"

#include <QSignalSpy>

// The drag geometry in src/tools/shapes.cpp.
namespace shapes {
QPointF snapAngle(QPointF from, QPointF to);
QRectF dragBox(QPointF from, QPointF to, bool square, bool centred);
QPainterPath roundedRect(const QRectF &box, double radius);
}

static bool samePoint(QPointF a, QPointF b) { return std::hypot(a.x() - b.x(), a.y() - b.y()) < 1e-6; }

class ShapeGeometryTests : public QObject {
    Q_OBJECT

private slots:
    void anglesSnapToEighths()
    {
        const QPointF from(100, 100);
        QVERIFY(samePoint(shapes::snapAngle(from, {200, 108}), {200, 100}));     // nearly flat becomes flat
        QVERIFY(samePoint(shapes::snapAngle(from, {95, 20}), {100, 20}));        // nearly upright becomes upright
        QVERIFY(samePoint(shapes::snapAngle(from, {160, 180}), {170, 170}));     // the closest spot on the diagonal
        QVERIFY(samePoint(shapes::snapAngle(from, {40, 150}), {45, 155}));
        QVERIFY(samePoint(shapes::snapAngle(from, from), from));
        for (int i = 0; i < 64; ++i) {
            const double a = i * M_PI / 32 + 0.01;
            const QPointF d = shapes::snapAngle(from, from + QPointF(std::cos(a), std::sin(a)) * 90) - from;
            const double eighths = std::atan2(d.y(), d.x()) / (M_PI / 4);
            QVERIFY(std::abs(eighths - std::round(eighths)) < 1e-6);
            QVERIFY(std::hypot(d.x(), d.y()) > 80);                          // stays about as long as the drag
        }
    }

    void boxesFollowTheDrag()
    {
        QCOMPARE(shapes::dragBox({10, 20}, {110, 80}, false, false), QRectF(10, 20, 100, 60));
        QCOMPARE(shapes::dragBox({110, 80}, {10, 20}, false, false), QRectF(10, 20, 100, 60));   // any direction
        // Square: the longer pull wins and the box still grows towards the pointer.
        QCOMPARE(shapes::dragBox({10, 20}, {110, 80}, true, false), QRectF(10, 20, 100, 100));
        QCOMPARE(shapes::dragBox({100, 100}, {40, 130}, true, false), QRectF(40, 100, 60, 60));
        QCOMPARE(shapes::dragBox({100, 100}, {130, 20}, true, false), QRectF(100, 20, 80, 80));
        // From the centre: the press point stays in the middle.
        QCOMPARE(shapes::dragBox({100, 100}, {130, 110}, false, true), QRectF(70, 90, 60, 20));
        QCOMPARE(shapes::dragBox({100, 100}, {130, 110}, true, true), QRectF(70, 70, 60, 60));
    }

    void roundCornersFitTheBox()
    {
        const QRectF box(10, 20, 100, 60);
        QCOMPARE(shapes::roundedRect(box, 0).elementCount(), 5);            // four plain corners
        const QPainterPath round = shapes::roundedRect(box, 12);
        QCOMPARE(round.boundingRect(), box);
        QVERIFY(!round.contains(QPointF(11, 21)));                          // the corner is cut away
        QVERIFY(round.contains(QPointF(16, 26)));
        QVERIFY(round.contains(QPointF(60, 21)));                           // the sides are untouched
        // A huge amount gives a pill, not a mess.
        const QPainterPath pill = shapes::roundedRect(box, 500);
        QCOMPARE(pill.boundingRect(), box);
        QVERIFY(pill.contains(QPointF(12, 50)) && !pill.contains(QPointF(14, 24)));
        QVERIFY(pill.contains(QPointF(60, 21)));
    }
};
DRIFT_TEST(ShapeGeometryTests)

namespace {

const QColor Red("#e8483f"), Sky("#2f9be8"), Ink("#1e222a");

bool said(const QSignalSpy &acted, const QString &word)
{
    for (const QList<QVariant> &call : acted)
        if (call[0].toString() == word)
            return true;
    return false;
}

Stroke filled(const QRectF &box, const QColor &color)
{
    QPainterPath path;
    path.addRect(box);
    Stroke s{path, color};
    s.fill = true;
    return s;
}

Stroke lined(QPointF from, QPointF to, const QColor &color, double width)
{
    QPainterPath path(from);
    path.lineTo(to);
    return {path, color, width};
}

} // namespace

class ShapeToolTests : public GuiTest {
    Q_OBJECT
    ToolSettings &set() { return canvas->settings; }
    QPointF screenStep(QPointF docPoint, double pixels) const
    {
        return canvas->toDoc(canvas->toScreen(docPoint) + QPointF(pixels, 0));
    }

private slots:
    void lineIsStraightAndOneUndoStep()
    {
        canvas->setTool(Tool::Line);
        set().color = Red;
        set().width = 6;
        QSignalSpy acted(canvas, &Canvas::acted);
        drag(canvas, {{100, 100}, {180, 260}, {300, 200}});
        QCOMPARE(doc->strokes().size(), 1);
        const Stroke s = doc->strokes()[0];
        QCOMPARE(s.path.elementCount(), 2);
        QVERIFY(samePoint(s.path.elementAt(0), {100, 100}) && samePoint(s.path.elementAt(1), {300, 200}));
        QVERIFY(!s.fill);
        QCOMPARE(s.color, Red);
        QCOMPARE(s.width, 6.0);
        QVERIFY(said(acted, "line"));
        QCOMPARE(pixelAt({200, 150}), Red);
        canvas->undo();
        QVERIFY(doc->strokes().isEmpty() && !doc->canUndo());
    }

    void shiftKeepsLinesLevelUprightOrDiagonal()
    {
        canvas->setTool(Tool::Line);
        drag(canvas, {{100, 100}, {300, 112}}, Qt::ShiftModifier);
        QVERIFY(samePoint(doc->strokes()[0].path.elementAt(1), {300, 100}));
        drag(canvas, {{100, 300}, {200, 420}}, Qt::ShiftModifier);
        QVERIFY(samePoint(doc->strokes()[1].path.elementAt(1), {210, 410}));
        drag(canvas, {{500, 300}, {492, 120}}, Qt::ShiftModifier);
        QVERIFY(samePoint(doc->strokes()[2].path.elementAt(1), {500, 120}));
    }

    void rectangleIsFillThenOutlineInOneStep()
    {
        canvas->setTool(Tool::Rect);
        set().color = Red;
        set().fillColor = Sky;
        set().width = 8;
        QSignalSpy acted(canvas, &Canvas::acted);
        drag(canvas, {{100, 100}, {220, 300}, {300, 250}});
        QCOMPARE(doc->strokes().size(), 2);
        const Stroke inside = doc->strokes()[0], outline = doc->strokes()[1];
        QVERIFY(inside.fill && !outline.fill);
        QCOMPARE(inside.color, Sky);
        QCOMPARE(outline.color, Red);
        QCOMPARE(outline.width, 8.0);
        QCOMPARE(inside.path, outline.path);
        QCOMPARE(outline.path.elementCount(), 5);                  // sharp corners
        QCOMPARE(outline.path.boundingRect(), QRectF(100, 100, 200, 150));
        QVERIFY(said(acted, "rect"));
        QCOMPARE(pixelAt({200, 175}), Sky);
        QCOMPARE(pixelAt({100, 175}), Red);
        shot("shapes-rect");

        canvas->undo();                                            // both parts go together
        QVERIFY(doc->strokes().isEmpty() && !doc->canUndo());
        canvas->redo();
        QCOMPARE(doc->strokes().size(), 2);
    }

    void shiftMakesSquaresAndAltDrawsFromTheMiddle()
    {
        set().shapeFill = false;
        canvas->setTool(Tool::Rect);
        drag(canvas, {{100, 100}, {300, 250}}, Qt::ShiftModifier);
        QCOMPARE(doc->strokes()[0].path.boundingRect(), QRectF(100, 100, 200, 200));
        drag(canvas, {{400, 300}, {450, 320}}, Qt::AltModifier);
        QCOMPARE(doc->strokes()[1].path.boundingRect(), QRectF(350, 280, 100, 40));
        drag(canvas, {{400, 300}, {450, 320}}, Qt::ShiftModifier | Qt::AltModifier);
        QCOMPARE(doc->strokes()[2].path.boundingRect(), QRectF(350, 250, 100, 100));

        canvas->setTool(Tool::Oval);
        drag(canvas, {{600, 100}, {700, 130}}, Qt::ShiftModifier);
        QCOMPARE(doc->strokes()[3].path.boundingRect(), QRectF(600, 100, 100, 100));
        drag(canvas, {{600, 400}, {650, 420}}, Qt::AltModifier);
        QCOMPARE(doc->strokes()[4].path.boundingRect(), QRectF(550, 380, 100, 40));
    }

    void fillOptionAndNoColourLeaveOutThatPart()
    {
        for (Tool tool : {Tool::Rect, Tool::Oval}) {
            doc->clear();
            canvas->setTool(tool);
            set().color = QColor();                                // no line colour and no filling: nothing to add
            set().shapeFill = false;
            drag(canvas, {{100, 100}, {300, 250}});
            QVERIFY(doc->strokes().isEmpty() && !doc->canUndo());

            set().color = Red;                                     // outline only
            drag(canvas, {{100, 100}, {300, 250}});
            QCOMPARE(doc->strokes().size(), 1);
            QVERIFY(!doc->strokes()[0].fill);

            set().color = QColor();                                // filling only
            set().shapeFill = true;
            set().fillColor = Sky;
            drag(canvas, {{400, 100}, {600, 250}});
            QCOMPARE(doc->strokes().size(), 2);
            QVERIFY(doc->strokes()[1].fill);
            QCOMPARE(doc->strokes()[1].color, Sky);

            set().color = Red;                                     // no fill colour: outline only
            set().fillColor = QColor();
            drag(canvas, {{400, 300}, {600, 450}});
            QCOMPARE(doc->strokes().size(), 3);
            QVERIFY(!doc->strokes()[2].fill);
        }
    }

    void roundCornersAndTheOtherOptions()
    {
        auto labels = [this](Tool tool) {
            QStringList all;
            for (const ToolOption &o : canvas->toolObject(tool)->options())
                all.append(o.label);
            return all;
        };
        QCOMPARE(labels(Tool::Line), QStringList{"Thickness"});
        QCOMPARE(labels(Tool::Rect), (QStringList{"Thickness", "Fill", "Round corners"}));
        QCOMPARE(labels(Tool::Oval), (QStringList{"Thickness", "Fill"}));

        // The controls read and write the shared settings.
        const QVector<ToolOption> options = canvas->toolObject(Tool::Rect)->options();
        options[1].set(0);
        QVERIFY(!set().shapeFill);
        options[1].set(1);
        QVERIFY(set().shapeFill && options[1].get() == 1);
        options[2].set(40);
        QCOMPARE(set().cornerRadius, 40.0);
        QCOMPARE(options[2].get(), 40);

        canvas->setTool(Tool::Rect);
        set().color = Red;
        set().fillColor = Sky;
        drag(canvas, {{100, 100}, {300, 250}});
        const QPainterPath path = doc->strokes()[1].path;
        QCOMPARE(doc->strokes()[0].path, path);                    // the filling is rounded too
        QCOMPARE(path.boundingRect(), QRectF(100, 100, 200, 150));
        QVERIFY(!path.contains(QPointF(108, 108)) && path.contains(QPointF(130, 130)));
        QCOMPARE(pixelAt({104, 104}), QColor(Qt::white));          // the corner is cut away
        QCOMPARE(pixelAt({200, 100}), Red);
        shot("shapes-round");
    }

    void ovalIsATrueEllipse()
    {
        canvas->setTool(Tool::Oval);
        set().color = Red;
        set().fillColor = Sky;
        QSignalSpy acted(canvas, &Canvas::acted);
        drag(canvas, {{300, 250}, {100, 100}});                    // dragging up and left works as well
        QCOMPARE(doc->strokes().size(), 2);
        QVERIFY(doc->strokes()[0].fill && !doc->strokes()[1].fill);
        const QPainterPath path = doc->strokes()[1].path;
        QCOMPARE(path.elementCount(), 13);                         // four smooth quarters
        QCOMPARE(path.boundingRect(), QRectF(100, 100, 200, 150));
        QVERIFY(said(acted, "oval"));
        QCOMPARE(pixelAt({200, 175}), Sky);
        QCOMPARE(pixelAt({100, 175}), Red);
        QCOMPARE(pixelAt({106, 106}), QColor(Qt::white));
        canvas->undo();
        QVERIFY(doc->strokes().isEmpty() && !doc->canUndo());
    }

    void tinyDragsMakeNothing()
    {
        for (Tool tool : {Tool::Line, Tool::Rect, Tool::Oval}) {
            doc->clear();
            canvas->setTool(tool);
            click(canvas, {200, 200});
            drag(canvas, {{200, 200}, screenStep({200, 200}, 2.5)});
            QVERIFY(doc->strokes().isEmpty() && !doc->canUndo());
            // A rectangle or oval also needs some height.
            drag(canvas, {{200, 200}, screenStep({200, 200}, 40)});
            QCOMPARE(doc->strokes().isEmpty(), tool != Tool::Line);
            const QPointF corner = screenStep({200, 200}, 3.5) + QPointF(0, 5);
            drag(canvas, {{200, 200}, corner});
            QVERIFY(!doc->strokes().isEmpty());
        }
    }

    void escCancelsTheDrag()
    {
        for (Tool tool : {Tool::Line, Tool::Rect, Tool::Oval}) {
            canvas->setTool(tool);
            set().color = Red;
            mouse(canvas, QEvent::MouseButtonPress, {100, 100});
            mouse(canvas, QEvent::MouseMove, {300, 250});
            QVERIFY(canvas->isDragging());
            QTest::keyClick(canvas, Qt::Key_Escape);
            QVERIFY(!canvas->isDragging());
            mouse(canvas, QEvent::MouseButtonRelease, {300, 250});
            QVERIFY(doc->strokes().isEmpty() && !doc->canUndo());
            // The preview has gone as well.
            for (QPointF spot : {QPointF(100, 175), QPointF(200, 175), QPointF(200, 100)})
                QCOMPARE(pixelAt(spot), QColor(Qt::white));
        }
        drag(canvas, {{100, 100}, {300, 250}});                    // and the tool still works afterwards
        QCOMPARE(doc->strokes().size(), 2);
    }

    void previewMatchesTheResult()
    {
        set().color = Red;
        set().fillColor = Sky;
        set().width = 7;
        set().cornerRadius = 25;
        const QPointF from(120, 90), to(430, 310);
        int before = 0;
        for (Tool tool : {Tool::Rect, Tool::Oval, Tool::Line}) {
            canvas->setTool(tool);
            mouse(canvas, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::ShiftModifier);
            mouse(canvas, QEvent::MouseMove, to, Qt::LeftButton, Qt::ShiftModifier);
            const QImage preview = canvas->grab().toImage();
            if (tool == Tool::Oval)
                shot("shapes-preview");
            QCOMPARE(doc->strokes().size(), before);               // nothing is added until the button is let go
            mouse(canvas, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::ShiftModifier);
            QVERIFY(doc->strokes().size() > before);
            before = doc->strokes().size();
            QCOMPARE(canvas->grab().toImage(), preview);
        }
        QCOMPARE(pixelAt({200, 200}), Sky);                        // and it was not a picture of nothing
    }

    void shiftPressedMidDragReshapesAtOnce()
    {
        canvas->setTool(Tool::Rect);
        mouse(canvas, QEvent::MouseButtonPress, {100, 100});
        mouse(canvas, QEvent::MouseMove, {300, 250});
        const QImage loose = canvas->grab().toImage();
        QTest::keyPress(canvas, Qt::Key_Shift);
        const QImage square = canvas->grab().toImage();
        QVERIFY(square != loose);
        mouse(canvas, QEvent::MouseButtonRelease, {300, 250}, Qt::LeftButton, Qt::ShiftModifier);
        QTest::keyRelease(canvas, Qt::Key_Shift);
        QCOMPARE(doc->strokes()[0].path.boundingRect(), QRectF(100, 100, 200, 200));
        QCOMPARE(canvas->grab().toImage(), square);
    }

    // Shift + wheel slides the page sideways, and Shift is also what makes a square: the shape being dragged
    // has to follow at once, or letting go would give something other than what was showing.
    void scrollingSidewaysMidDragKeepsThePreviewHonest()
    {
        canvas->setTool(Tool::Rect);
        set().color = Red;
        set().fillColor = Sky;
        mouse(canvas, QEvent::MouseButtonPress, {100, 100}, Qt::LeftButton, Qt::ShiftModifier);
        mouse(canvas, QEvent::MouseMove, {300, 250}, Qt::LeftButton, Qt::ShiftModifier);
        const QPointF at = canvas->toScreen({300, 250});
        QWheelEvent wheel(at, canvas->mapToGlobal(at), {}, {0, 240}, Qt::LeftButton, Qt::ShiftModifier,
                          Qt::NoScrollPhase, false);
        QApplication::sendEvent(canvas, &wheel);
        const QPointF now = canvas->toDoc(at);                     // the pointer has not moved; the page has
        QVERIFY(std::abs(now.x() - 300) > 50);
        const QImage preview = canvas->grab().toImage();
        mouse(canvas, QEvent::MouseButtonRelease, now, Qt::LeftButton, Qt::ShiftModifier);
        QCOMPARE(doc->strokes().size(), 2);
        const QRectF box = doc->strokes()[1].path.boundingRect();
        QVERIFY(samePoint(box.topLeft(), {100, 100}));
        QVERIFY(std::abs(box.width() - 150) < 1e-6 && std::abs(box.height() - 150) < 1e-6);   // 150 is now the longer pull
        QCOMPARE(canvas->grab().toImage(), preview);
    }

    // Alt is a modifier here (draw from the middle), so tapping it while a shape is being dragged must not
    // hand the keyboard to the menu bar the way a lone Alt normally does.
    void altTappedMidDragLeavesTheKeyboardWithThePage()
    {
        canvas->setTool(Tool::Rect);
        canvas->setFocus();
        QVERIFY(canvas->hasFocus());
        mouse(canvas, QEvent::MouseButtonPress, {300, 300});
        mouse(canvas, QEvent::MouseMove, {400, 350});
        const QImage loose = canvas->grab().toImage();
        QTest::keyPress(canvas, Qt::Key_Alt);
        QVERIFY(canvas->grab().toImage() != loose);                // drawn from the middle at once
        QTest::keyRelease(canvas, Qt::Key_Alt);
        QCOMPARE(canvas->grab().toImage(), loose);
        QVERIFY(canvas->hasFocus());
        QVERIFY(!window->menuBar()->activeAction());
        QTest::keyPress(canvas, Qt::Key_Shift);                    // so the next modifier still arrives
        QVERIFY(canvas->grab().toImage() != loose);
        mouse(canvas, QEvent::MouseButtonRelease, {400, 350}, Qt::LeftButton, Qt::ShiftModifier);
        QTest::keyRelease(canvas, Qt::Key_Shift);
        QCOMPARE(doc->strokes()[0].path.boundingRect(), QRectF(300, 300, 100, 100));
    }

    // The colour button, wired the way the window wires it, all the way through to what gets drawn.
    void noColourFromTheButtonLeavesTheInsideEmpty()
    {
        ColorButton fill("Fill", true);
        connect(&fill, &ColorButton::colorChosen, canvas, &Canvas::setFillColor);
        fill.show();
        fill.click();
        auto *popup = fill.findChild<ColorPopup *>();
        QVERIFY(popup && popup->isVisible());
        for (const ColorPopup::Cell &cell : popup->cells())
            if (cell.kind == ColorPopup::NoColor)
                QTest::mouseClick(popup, Qt::LeftButton, {}, cell.rect.center());
        QVERIFY(!set().fillColor.isValid());

        canvas->setTool(Tool::Oval);
        set().color = Red;
        drag(canvas, {{100, 100}, {300, 250}});
        QCOMPARE(doc->strokes().size(), 1);
        QVERIFY(!doc->strokes()[0].fill);
        QCOMPARE(pixelAt({200, 175}), QColor(Qt::white));
        QCOMPARE(pixelAt({100, 175}), Red);
    }
};
DRIFT_TEST(ShapeToolTests)

class EyedropperTests : public GuiTest {
    Q_OBJECT
    void put(const Frame &shapes)
    {
        doc->checkpoint();
        doc->strokes() += shapes;
        doc->commit();
    }

    // Picks with the eyedropper, coming from the rectangle tool.
    void pick(QPointF at)
    {
        canvas->setTool(Tool::Rect);
        canvas->setTool(Tool::Eyedropper);
        click(canvas, at);
    }

    static bool about(const QColor &a, const QColor &b, int slack)
    {
        return std::abs(a.red() - b.red()) <= slack && std::abs(a.green() - b.green()) <= slack
            && std::abs(a.blue() - b.blue()) <= slack && std::abs(a.alpha() - b.alpha()) <= slack;
    }

private slots:
    void linesGiveTheLineColourAndFillsTheFillColour()
    {
        put({filled(QRectF(100, 100, 200, 150), Sky), lined({400, 100}, {600, 300}, Red, 8)});
        canvas->settings.color = Ink;
        canvas->settings.fillColor = QColor(Qt::yellow);
        QSignalSpy acted(canvas, &Canvas::acted), changed(canvas, &Canvas::settingsChanged);

        pick({500, 200});
        QCOMPARE(canvas->settings.color, Red);
        QCOMPARE(canvas->settings.fillColor, QColor(Qt::yellow));
        QVERIFY(canvas->tool() == Tool::Rect);                     // straight back to the tool in use before
        QVERIFY(said(acted, "pick"));
        QCOMPARE(changed.count(), 1);                              // the window hears about it
        QCOMPARE(swatches::recent().first(), Red);                 // and it joins the colours used lately

        pick({200, 175});
        QCOMPARE(canvas->settings.fillColor, Sky);
        QCOMPARE(canvas->settings.color, Red);
        QVERIFY(canvas->tool() == Tool::Rect);
        QCOMPARE(doc->strokes().size(), 2);                        // looking changes nothing

        // A locked layer can still be looked at.
        canvas->settings.color = Ink;
        doc->setLayerLocked(0, true);
        pick({500, 200});
        QCOMPARE(canvas->settings.color, Red);
    }

    void emptyPageDoesNothing()
    {
        put({lined({400, 100}, {600, 300}, Red, 1)});
        canvas->settings.color = Ink;
        const QColor fill = canvas->settings.fillColor;
        QSignalSpy acted(canvas, &Canvas::acted);
        pick({200, 400});
        QCOMPARE(canvas->settings.color, Ink);
        QCOMPARE(canvas->settings.fillColor, fill);
        QVERIFY(canvas->tool() == Tool::Eyedropper);               // still ready for another go
        QVERIFY(!said(acted, "pick") && !canvas->isDragging());

        // A thin line has a little slack around it, but only a little.
        click(canvas, canvas->toDoc(canvas->toScreen({500, 200}) + QPointF(8, -8)));
        QCOMPARE(canvas->settings.color, Ink);
        click(canvas, canvas->toDoc(canvas->toScreen({500, 200}) + QPointF(1.5, -1.5)));
        QCOMPARE(canvas->settings.color, Red);
    }

    void theShapeOnTopWins()
    {
        put({lined({50, 150}, {350, 150}, Ink, 8), filled(QRectF(100, 100, 200, 150), Sky),
             lined({200, 50}, {200, 300}, Red, 8)});
        canvas->settings.color = QColor(Qt::green);
        canvas->settings.fillColor = QColor(Qt::yellow);
        pick({200, 200});                                          // the red line lies over the blue box
        QCOMPARE(canvas->settings.color, Red);
        QCOMPARE(canvas->settings.fillColor, QColor(Qt::yellow));
        pick({150, 150});                                          // the dark line is hidden under the box here
        QCOMPARE(canvas->settings.fillColor, Sky);
        QCOMPARE(canvas->settings.color, Red);
        pick({70, 150});                                           // and shows beside it
        QCOMPARE(canvas->settings.color, Ink);
    }

    void gradientsAndPicturesGiveTheirAverage()
    {
        QLinearGradient fade(100, 0, 300, 0);                      // red for the first half, then fading to blue
        fade.setColorAt(0, QColor(255, 0, 0));
        fade.setColorAt(0.5, QColor(255, 0, 0));
        fade.setColorAt(1, QColor(0, 0, 255));
        Stroke gradient = filled(QRectF(100, 100, 200, 100), Ink);
        gradient.brush = fade;
        QImage tiles(8, 8, QImage::Format_RGB32);                  // three quarters green, one quarter white
        tiles.fill(QColor(0, 200, 0));
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x)
                tiles.setPixelColor(x, y, Qt::white);
        Stroke picture = filled(QRectF(100, 300, 200, 100), Ink);
        picture.brush = QBrush(tiles);
        put({gradient, picture});

        pick({200, 150});
        const QColor &picked = canvas->settings.fillColor;
        QVERIFY2(about(picked, QColor(191, 0, 64), 2), qPrintable(picked.name()));
        pick({200, 350});
        QVERIFY2(about(picked, QColor(64, 214, 64), 4), qPrintable(picked.name()));
    }

    void hoveringShowsTheColourBesideThePointer()
    {
        put({filled(QRectF(100, 100, 200, 150), Sky), lined({400, 100}, {600, 300}, Red, 8)});
        canvas->setTool(Tool::Eyedropper);
        // The test's mouse events go straight to the page, so Qt has to be told the pointer is over it.
        canvas->setAttribute(Qt::WA_UnderMouse);
        auto swatchBeside = [this](QPointF pointer) {
            mouse(canvas, QEvent::MouseMove, pointer);
            return pixelAt(canvas->toDoc(canvas->toScreen(pointer) + QPointF(26, 26)));
        };
        QCOMPARE(swatchBeside({296, 246}), Sky);                   // just inside the box's corner
        shot("shapes-eyedropper");
        QCOMPARE(swatchBeside({500, 200}), Red);
        QCOMPARE(swatchBeside({600, 450}), QColor(Qt::white));     // empty page: no swatch
        canvas->setAttribute(Qt::WA_UnderMouse, false);            // the pointer left the page
        mouse(canvas, QEvent::MouseMove, {296, 246});
        QCOMPARE(pixelAt(canvas->toDoc(canvas->toScreen({296, 246}) + QPointF(26, 26))), QColor(Qt::white));
    }
};
DRIFT_TEST(EyedropperTests)
#include "test_shapes.moc"
