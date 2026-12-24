// A small window (1000x700, as a 1080p screen at 150% or more gives) must not have to grow for a side panel.
#include "harness.h"
#include "framestrip.h"

#include <QAction>
#include <QDockWidget>
#include <QLayout>

class DpiTests : public GuiTest {
    Q_OBJECT
    void fits(const QString &what)
    {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
        QTest::qWait(30);
        const QSize need = window->minimumSizeHint();
        QVERIFY2(need.width() <= 1000 && need.height() <= 700 && window->width() <= 1000 && window->height() <= 700,
                 qPrintable(QString("%1: window %2x%3, needs %4x%5").arg(what).arg(window->width())
                                .arg(window->height()).arg(need.width()).arg(need.height())));
    }
private slots:
    void sidePanelsFitASmallWindow()
    {
        window->resize(1000, 700);
        auto *timeline = window->findChild<QDockWidget *>("timelineDock");
        QVERIFY(timeline && timeline->isVisible());
        QVERIFY(!timeline->toggleViewAction()->isVisible());        // the frames cannot be switched off
        QList<QDockWidget *> panels = window->findChildren<QDockWidget *>();
        panels.removeOne(timeline);
        QCOMPARE(panels.size(), 3);
        for (QDockWidget *panel : panels) {
            panel->show();
            fits(panel->windowTitle());
            panel->hide();
        }
        // The tutorial's longest steps need height as well as width.
        auto *tutorial = window->findChild<Tutorial *>();
        for (int step = 0; step < 60; ++step) {
            window->findChild<QDockWidget *>()->show();
            tutorial->start(step);
            fits(QString("tutorial step %1").arg(step + 1));
        }
        tutorial->stop();
        for (QDockWidget *panel : panels)
            panel->show();
        fits("all three panels");
        shot("dpi-all-panels");
    }
};
DRIFT_TEST(DpiTests)
#include "test_dpi.moc"
