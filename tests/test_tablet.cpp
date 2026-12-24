// A tablet pen: pressure and its firmness setting, tilt, and the eraser end.
//
// Events are made the way Qt delivers them: the tablet event first, and, as the canvas does not accept it,
// the mouse event Qt then makes from it.
#include "harness.h"

#include <QCheckBox>
#include <QLabel>
#include <QPointingDevice>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QSettings>
#include <QSlider>
#include <QTabletEvent>

namespace {

const QPointingDevice *penEnd(bool eraser)
{
    static const auto make = [](const char *name, qint64 id, QPointingDevice::PointerType type) {
        return new QPointingDevice(name, id, QInputDevice::DeviceType::Stylus, type,
                                   QInputDevice::Capability::Position | QInputDevice::Capability::Pressure
                                       | QInputDevice::Capability::XTilt | QInputDevice::Capability::YTilt,
                                   1, 2);
    };
    static const QPointingDevice *tip = make("test pen", 901, QPointingDevice::PointerType::Pen);
    static const QPointingDevice *back = make("test pen, turned round", 902, QPointingDevice::PointerType::Eraser);
    return eraser ? back : tip;
}

} // namespace

class TabletTests : public GuiTest {
    Q_OBJECT

    bool m_eraser = false;
    double m_pressure = 0.5;
    QPointF m_tilt;

    void pen(QEvent::Type type, QPointF docPoint)
    {
        const QPointF at = canvas->toScreen(docPoint);
        const bool touching = type == QEvent::TabletPress || type == QEvent::TabletMove;
        QTabletEvent e(type, penEnd(m_eraser), at, canvas->mapToGlobal(at), touching ? m_pressure : 0,
                       float(m_tilt.x()), float(m_tilt.y()), 0, 0, 0, Qt::NoModifier, Qt::LeftButton,
                       type == QEvent::TabletRelease ? Qt::NoButton : Qt::LeftButton);
        QApplication::sendEvent(canvas, &e);
    }
    void down(QPointF p)
    {
        pen(QEvent::TabletPress, p);
        mouse(canvas, QEvent::MouseButtonPress, p);
    }
    void move(QPointF p)
    {
        pen(QEvent::TabletMove, p);
        mouse(canvas, QEvent::MouseMove, p);
    }
    void up(QPointF p)
    {
        pen(QEvent::TabletRelease, p);
        mouse(canvas, QEvent::MouseButtonRelease, p);
    }
    void stroke(QPointF from, QPointF to)
    {
        down(from);
        for (int i = 1; i <= 40; ++i)
            move(from + (to - from) * i / 40.0);
        up(to);
    }

    // How tall a level mark painted with the pen comes out, in screen pixels.
    double markHeight()
    {
        stroke({100, 300}, {500, 300});
        const double height = doc->strokes().last().path.boundingRect().height() * canvas->zoom();
        canvas->undo();
        return height;
    }

    // The control that goes with a label in the bar above the page.
    QSlider *slider(const QString &name) const
    {
        for (QLabel *label : window->findChildren<QLabel *>())
            if (label->text() == name)
                return label->parentWidget()->findChild<QSlider *>();
        return nullptr;
    }
    QCheckBox *box(const QString &name) const
    {
        for (QCheckBox *check : window->findChildren<QCheckBox *>())
            if (check->text() == name)
                return check;
        return nullptr;
    }

    void drawLine()
    {
        canvas->setTool(Tool::Line);
        drag(canvas, {{100, 200}, {500, 200}});
    }

private slots:
    // Each test starts with a new window; the pen starts afresh too.
    void firmnessChangesHowHardYouPress()
    {
        // The setting is kept between runs, so take it away however this test ends.
        const auto forget = qScopeGuard([] { QSettings().remove("pen/firmness"); });
        canvas->setTool(Tool::Brush);
        canvas->settings.brushSize = 40;
        QSlider *firmness = slider("Pen firmness");
        QVERIFY(firmness);
        QTRY_VERIFY(firmness->isVisible());
        QCOMPARE(ToolSettings().penFirmness, 50);              // as it comes from the pen
        firmness->setValue(50);
        QVERIFY(std::abs(markHeight() - 40 * (0.2 + 0.8 * 0.5)) < 1.5);
        firmness->setValue(0);
        QVERIFY(std::abs(markHeight() - 40 * (0.2 + 0.8 * std::pow(0.5, 0.25))) < 1.5);
        firmness->setValue(100);
        QVERIFY(std::abs(markHeight() - 40 * (0.2 + 0.8 * std::pow(0.5, 4.0))) < 1.5);
        m_pressure = 1;                                        // full force is full width at any firmness
        QVERIFY(std::abs(markHeight() - 40) < 1.5);

        // Remembered for next time.
        MainWindow another;
        QCOMPARE(another.canvas()->settings.penFirmness, 100);

        // A mouse is not touched by it.
        drag(canvas, {{100, 300}, {300, 300}, {500, 300}});
        QVERIFY(std::abs(doc->strokes().last().path.boundingRect().height() * canvas->zoom() - 40) < 1.5);
        shot("tablet-1-options");
    }

    void leaningThePenWidensAcrossTheLean()
    {
        canvas->setTool(Tool::Brush);
        canvas->settings.brushSize = 20;
        m_eraser = false;
        m_pressure = 1;
        const double upright = markHeight();
        QVERIFY(std::abs(upright - 20) < 1.5);

        m_tilt = {0, 10};                                      // as one holds a pen to write
        QVERIFY(std::abs(markHeight() - upright) < 0.5);
        m_tilt = {0, 60};                                      // leaning across the mark
        QVERIFY(std::abs(markHeight() - 50) < 2);
        m_tilt = {60, 0};                                      // leaning along it
        QVERIFY(std::abs(markHeight() - upright) < 1.5);

        m_tilt = {0, 60};
        QCheckBox *tilt = box("Tilt");
        QVERIFY(tilt && tilt->isChecked());
        QTRY_VERIFY(tilt->isVisible());
        tilt->setChecked(false);
        QVERIFY(std::abs(markHeight() - upright) < 0.5);
        tilt->setChecked(true);

        // The mouse used after the pen knows nothing of its lean.
        stroke({100, 100}, {500, 100});
        drag(canvas, {{100, 300}, {300, 300}, {500, 300}});
        QVERIFY(std::abs(doc->strokes().last().path.boundingRect().height() * canvas->zoom() - 20) < 1.5);

        m_tilt = {0, 45};
        stroke({100, 400}, {500, 500});
        shot("tablet-2-tilt");
    }

    void theEraserEndErasesWithAnyTool()
    {
        m_tilt = {};
        drawLine();
        canvas->setTool(Tool::Brush);
        const double whole = totalLength(doc->strokes()[0].path);

        m_eraser = true;
        move({300, 150});                                      // hovering: the ring shows the eraser's size
        QCOMPARE(canvas->cursor().shape(), Qt::BlankCursor);
        stroke({300, 150}, {300, 250});
        QCOMPARE(canvas->tool(), Tool::Brush);                 // the toolbar stays where it was
        QCOMPARE(doc->strokes().size(), 1);
        QVERIFY(totalLength(doc->strokes()[0].path) < whole - 10);
        shot("tablet-3-erased");

        canvas->undo();                                        // one step
        QCOMPARE(totalLength(doc->strokes()[0].path), whole);

        m_eraser = false;                                      // the point of the pen paints again
        stroke({100, 400}, {500, 400});
        QCOMPARE(doc->strokes().size(), 2);
        QVERIFY(doc->strokes()[1].fill);
    }

    void theMouseIsNeverTheEraser()
    {
        canvas->setTool(Tool::Brush);
        m_eraser = true;
        move({300, 300});                                      // the eraser end only hovers, then the mouse
        drag(canvas, {{100, 300}, {300, 300}, {500, 300}});
        QCOMPARE(doc->strokes().size(), 1);
    }

    void eraserEndWithShapesPicked()
    {
        drawLine();
        canvas->setTool(Tool::Rect);
        drag(canvas, {{100, 300}, {200, 400}});
        canvas->setTool(Tool::Select);
        canvas->command("selectall");
        canvas->settings.eraseWhole = true;
        const qsizetype shapes = doc->strokes().size();
        m_eraser = true;
        stroke({300, 150}, {300, 250});
        QCOMPARE(doc->strokes().size(), shapes - 1);
        QCOMPARE(canvas->tool(), Tool::Select);
        canvas->grab();                                        // paints with nothing left pointing at old shapes
        QVERIFY(!canvas->command("delete"));
        QCOMPARE(doc->strokes().size(), shapes - 1);
    }

    void escapeAndLockedLayers()
    {
        drawLine();
        canvas->setTool(Tool::Pencil);
        const double whole = totalLength(doc->strokes()[0].path);
        m_eraser = true;
        down({300, 150});
        move({300, 250});
        QVERIFY(totalLength(doc->strokes()[0].path) < whole - 10);
        QTest::keyClick(canvas, Qt::Key_Escape);
        QCOMPARE(totalLength(doc->strokes()[0].path), whole);
        up({300, 250});

        doc->setLayerLocked(0, true);
        QSignalSpy notice(canvas, &Canvas::notice);
        stroke({300, 150}, {300, 250});
        QCOMPARE(notice.count(), 1);
        QCOMPARE(totalLength(doc->strokes()[0].path), whole);

        // The refused press leaves nothing behind: the mouse draws as a mouse.
        doc->setLayerLocked(0, false);
        drag(canvas, {{100, 300}, {300, 300}, {500, 300}});
        QCOMPARE(doc->strokes().size(), 2);
    }

    // A real pen only reports while hovering if the canvas asks for it. Events sent straight to the canvas,
    // as here, arrive either way, so the asking itself is checked.
    void aHoveringPenIsHeardBeforeItTouches()
    {
        QVERIFY(canvas->hasTabletTracking());
        canvas->setTool(Tool::Select);
        m_eraser = true;
        move({300, 300});
        QCOMPARE(canvas->cursor().shape(), Qt::BlankCursor);   // the eraser's ring, not the arrow
    }

    void aSpoiltStoredFirmnessIsIgnored()
    {
        const auto forget = qScopeGuard([] { QSettings().remove("pen/firmness"); });
        QSettings().setValue("pen/firmness", "very firm");
        QCOMPARE(MainWindow().canvas()->settings.penFirmness, 50);
        QSettings().setValue("pen/firmness", 5000);
        QCOMPARE(MainWindow().canvas()->settings.penFirmness, 100);
    }
};

DRIFT_TEST(TabletTests)
#include "test_tablet.moc"
