#include "harness.h"

#include <QStandardPaths>

QVector<Suite> &suites()
{
    static QVector<Suite> all;
    return all;
}

void GuiTest::mouse(Canvas *c, QEvent::Type type, QPointF docPoint, Qt::MouseButton button,
                    Qt::KeyboardModifiers modifiers)
{
    const QPointF at = c->toScreen(docPoint);
    QMouseEvent e(type, at, c->mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : button,
                  type == QEvent::MouseButtonRelease ? Qt::NoButton : button, modifiers);
    QApplication::sendEvent(c, &e);
}

void GuiTest::drag(Canvas *c, const geo::Poly &points, Qt::KeyboardModifiers modifiers)
{
    mouse(c, QEvent::MouseButtonPress, points.first(), Qt::LeftButton, modifiers);
    for (int i = 1; i < points.size(); ++i)
        mouse(c, QEvent::MouseMove, points[i], Qt::LeftButton, modifiers);
    mouse(c, QEvent::MouseButtonRelease, points.last(), Qt::LeftButton, modifiers);
}

void GuiTest::click(Canvas *c, QPointF docPoint, Qt::KeyboardModifiers modifiers)
{
    mouse(c, QEvent::MouseButtonPress, docPoint, Qt::LeftButton, modifiers);
    mouse(c, QEvent::MouseButtonRelease, docPoint, Qt::LeftButton, modifiers);
}

geo::Poly GuiTest::wobble(double y)
{
    geo::Poly p;
    for (int i = 0; i <= 100; ++i)
        p.append(QPointF(100 + i * 5, y + 60 * std::sin(i / 16.0) + (i % 2 ? 2.0 : -2.0)));
    return p;
}

geo::Poly GuiTest::circle(QPointF c, double r)
{
    geo::Poly p;
    for (int i = 0; i <= 60; ++i) {
        const double a = i * 2 * M_PI / 60, jitter = 1 + 0.02 * std::sin(i * 2.3);
        p.append(c + QPointF(std::cos(a), std::sin(a)) * r * jitter);
    }
    return p;
}

double GuiTest::totalLength(const QPainterPath &path)
{
    double total = 0;
    for (const geo::Poly &poly : geo::flatten(path, 0.05))
        total += geo::polyLength(poly);
    return total;
}

QColor GuiTest::pixelAt(QPointF docPoint) const
{
    const QImage image = canvas->grab().toImage();
    return image.pixelColor((canvas->toScreen(docPoint) * image.devicePixelRatio()).toPoint());
}

void GuiTest::shot(const QString &name)
{
    QTest::qWait(300);
    if (!shots.isEmpty())
        window->grab().save(shots + "/" + name + ".png");
}

void GuiTest::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setOrganizationName("DriftlineTests");
    QCoreApplication::setApplicationName("DriftlineTests");
    shots = qEnvironmentVariable("DRIFTLINE_SHOTS");
    applyTheme();
}

void GuiTest::init()
{
    window = std::make_unique<MainWindow>();
    window->resize(1180, 800);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window.get()));
    // Keyboard shortcuts only reach the active window; on a busy real desktop that can take a moment.
    window->activateWindow();
    (void)QTest::qWaitForWindowActive(window.get(), 1500);
    canvas = window->canvas();
    doc = window->document();
    canvas->fitPage();
}

void GuiTest::cleanup()
{
    doc->clear();   // nothing to ask about when the window closes
    window.reset();
}
