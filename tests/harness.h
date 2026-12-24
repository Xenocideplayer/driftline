// Shared by every test file: a fresh window for each test, simulated mouse input, and the list of suites.
//
// A test file is tests/test_<area>.cpp:
//     #include "harness.h"
//     class AreaTests : public GuiTest { Q_OBJECT private slots: void somethingWorks() { ... } };
//     DRIFT_TEST(AreaTests)
//     #include "test_<area>.moc"
// Tests that need no window can derive from QObject instead of GuiTest.
#pragma once
#include "mainwindow.h"

#include <QMouseEvent>
#include <QtMath>
#include <QtTest>
#include <memory>

struct Suite {
    const char *name;
    QObject *(*make)();
};
QVector<Suite> &suites();
#define DRIFT_TEST(Class) \
    static const bool registered##Class = (suites().append({#Class, []() -> QObject * { return new Class; }}), true);

class GuiTest : public QObject {
    Q_OBJECT
protected:
    // Mouse input at a point on the page (drawing coordinates), sent to the real canvas widget.
    static void mouse(Canvas *c, QEvent::Type type, QPointF docPoint, Qt::MouseButton button = Qt::LeftButton,
                      Qt::KeyboardModifiers modifiers = Qt::NoModifier);
    static void drag(Canvas *c, const geo::Poly &points, Qt::KeyboardModifiers modifiers = Qt::NoModifier);
    static void click(Canvas *c, QPointF docPoint, Qt::KeyboardModifiers modifiers = Qt::NoModifier);
    static geo::Poly wobble(double y);                    // a hand-like wobbly line from x=100 to x=600
    static geo::Poly circle(QPointF centre, double r);    // a hand-like circle
    static double totalLength(const QPainterPath &path);
    QColor pixelAt(QPointF docPoint) const;               // what the canvas shows at a point on the page
    void shot(const QString &name);                       // saves a screenshot when DRIFTLINE_SHOTS is set

    std::unique_ptr<MainWindow> window;
    Canvas *canvas = nullptr;
    Document *doc = nullptr;
    QString shots;

private slots:
    void initTestCase();
    void init();
    void cleanup();
};
