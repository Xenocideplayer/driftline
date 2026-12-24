// The colour buttons and the Picker working on the real page: recolouring what is picked, and what the
// Picker takes from see-through shapes and blended lines.
#include "harness.h"

#include "palette.h"
#include "selection.h"

#include <QSettings>

namespace {

const QColor PRed("#e8483f"), PSky("#2f9be8"), PInk("#1e222a");

Stroke box(const QRectF &rect, const QColor &color)
{
    QPainterPath path;
    path.addRect(rect);
    Stroke s{path, color};
    s.fill = true;
    return s;
}

Stroke segment(QPointF from, QPointF to, const QColor &color, double width)
{
    QPainterPath path(from);
    path.lineTo(to);
    return {path, color, width};
}

} // namespace

class PickerPaletteTests : public GuiTest {
    Q_OBJECT

    void put(const Frame &shapes)
    {
        doc->checkpoint();
        doc->strokes() += shapes;
        doc->commit();
    }

    ColorButton *button(const QString &label)
    {
        QCoreApplication::processEvents();     // the bar lays out a button for a new tool only then
        for (ColorButton *b : window->findChildren<ColorButton *>())
            if (b->text() == label && b->isVisible())
                return b;
        return nullptr;
    }

    // Opens a colour button's pop-up and clicks the swatch of this colour, as a person would.
    void choose(const QString &label, const QColor &color)
    {
        ColorButton *b = button(label);
        QVERIFY(b);
        QTest::mouseClick(b, Qt::LeftButton);
        ColorPopup *popup = nullptr;
        for (ColorPopup *p : b->findChildren<ColorPopup *>())
            if (p->isVisible())
                popup = p;
        QVERIFY(popup);
        for (const ColorPopup::Cell &cell : popup->cells())
            if (cell.kind == ColorPopup::Swatch && cell.color == color) {
                QTest::mouseClick(popup, Qt::LeftButton, {}, cell.rect.center());
                QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
                return;
            }
        QFAIL("no such swatch");
    }

    void pick(QPointF at)
    {
        canvas->setTool(Tool::Rect);
        canvas->setTool(Tool::Eyedropper);
        click(canvas, at);
    }

private slots:
    // The colour the button already shows is a colour like any other: clicking it recolours what is picked.
    void choosingTheColourAlreadyShownRecoloursWhatIsPicked()
    {
        QLinearGradient fade(100, 0, 300, 0);
        fade.setColorAt(0, PRed);
        fade.setColorAt(1, QColor(Qt::white));
        Stroke blended = box(QRectF(100, 100, 200, 150), PRed);
        blended.brush = fade;
        put({blended, segment({400, 100}, {600, 300}, PRed, 8)});
        canvas->settings.color = PInk;
        canvas->settings.fillColor = PSky;
        canvas->setTool(Tool::Select);

        click(canvas, {500, 200});
        QCOMPARE(sel::selection(canvas), QVector<int>{1});
        QCOMPARE(button("Line")->color(), PInk);
        choose("Line", PInk);
        QCOMPARE(doc->strokes()[1].color, PInk);
        QCOMPARE(doc->strokes()[0].color, PRed);                    // the fill was not picked
        QVERIFY(doc->strokes()[0].brush.gradient());
        canvas->undo();                                             // one undo step
        QCOMPARE(doc->strokes()[1].color, PRed);

        click(canvas, {200, 175});
        QCOMPARE(sel::selection(canvas), QVector<int>{0});
        choose("Fill", PSky);                                       // one colour replaces the blend
        QCOMPARE(doc->strokes()[0].color, PSky);
        QCOMPARE(doc->strokes()[0].brush.style(), Qt::NoBrush);
        QCOMPARE(doc->strokes()[1].color, PRed);                    // and the line colour was not chosen again
        canvas->undo();
        QVERIFY(doc->strokes()[0].brush.gradient());

        // Choosing it a second time changes nothing, so it leaves nothing to undo.
        click(canvas, {200, 175});                                  // undo let go of the shape
        QCOMPARE(sel::selection(canvas), QVector<int>{0});
        choose("Fill", PSky);
        choose("Fill", PSky);
        canvas->undo();
        QVERIFY(doc->strokes()[0].brush.gradient());
        QCOMPARE(doc->strokes().size(), 2);
    }

    // A line drawn with a blend gives the blend's average, as a blended fill does.
    void aBlendedLineGivesItsAverage()
    {
        QLinearGradient fade(100, 0, 500, 0);
        fade.setColorAt(0, QColor(255, 0, 0));
        fade.setColorAt(1, QColor(0, 0, 255));
        Stroke line = segment({100, 200}, {500, 200}, QColor(0, 0, 0, 0), 12);
        line.brush = fade;
        put({line});
        canvas->settings.color = PInk;
        pick({300, 200});
        const QColor got = canvas->settings.color;
        QVERIFY2(std::abs(got.red() - 128) <= 2 && got.green() == 0 && std::abs(got.blue() - 128) <= 2
                     && got.alpha() == 255, qPrintable(got.name(QColor::HexArgb)));
    }

    // A shape nobody can see has no colour to give: the Picker takes what shows through it.
    void invisibleShapesAreLookedThrough()
    {
        put({box(QRectF(100, 100, 200, 150), PSky), box(QRectF(50, 50, 600, 400), QColor(255, 0, 0, 0)),
             segment({50, 350}, {650, 350}, QColor(0, 0, 0, 0), 10)});
        QSettings().remove("colors/recent");
        const QColor line = canvas->settings.color;
        canvas->settings.fillColor = PRed;
        pick({200, 175});
        QCOMPARE(canvas->settings.fillColor, PSky);
        QVERIFY(canvas->tool() == Tool::Rect);

        canvas->settings.fillColor = PRed;
        pick({500, 350});                                           // only invisible things here
        QCOMPARE(canvas->settings.fillColor, PRed);
        QCOMPARE(canvas->settings.color, line);
        QVERIFY(canvas->tool() == Tool::Eyedropper);
        QVERIFY(swatches::recent() == QVector<QColor>{PSky});

        // A see-through colour is still a colour, and comes with how see-through it is.
        const QColor glass(40, 120, 200, 128);
        put({box(QRectF(400, 100, 100, 100), glass)});
        pick({450, 150});
        QCOMPARE(canvas->settings.fillColor, glass);
        QCOMPARE(button("Fill")->color(), glass);
        QCOMPARE(swatches::recent().first(), glass);
    }
};
DRIFT_TEST(PickerPaletteTests)
#include "test_picker.moc"
