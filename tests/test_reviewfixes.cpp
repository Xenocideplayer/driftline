// Faults found by reading the code, each pinned here so that it stays mended.
#include "fillregion.h"
#include "harness.h"
#include "render.h"
#include "tween.h"

class ReviewFixTests : public GuiTest {
    Q_OBJECT

private slots:
    // Close gaps seals a very small circle: filling its swollen line would leave a halo round it.
    void bucketInASealedSpaceLeavesNoHalo()
    {
        Stroke ring;
        ring.path.addEllipse(QPointF(100, 100), 6, 6);
        ring.width = 3;
        const FillPlan plan = planFill(Frame{ring}, QPointF(100, 100), QSizeF(400, 400), 12, 1);
        if (plan.kind == FillPlan::Insert)
            QVERIFY(plan.path.boundingRect().width() < 16);
    }

    void aGradientTravelsWithAShapeDrawnAgain()
    {
        const auto box = [](double x) {
            Stroke s;
            s.path.addRect(x, 0, 100, 100);
            s.fill = true;
            QLinearGradient g(x, 0, x + 100, 0);
            g.setColorAt(0, Qt::red);
            g.setColorAt(1, Qt::blue);
            s.brush = QBrush(g);
            return s;
        };
        doc->strokes().append(box(0));
        doc->addFrame(false);
        doc->strokes().append(box(400));
        doc->setTween(0, 0, true, 0, 2);
        const Frame half = between(doc->drawing(0, 0), doc->drawing(0, 1), 0.5);
        QCOMPARE(half.size(), 1);
        const auto *g = static_cast<const QLinearGradient *>(half[0].brush.gradient());
        QVERIFY(g);
        const QPointF start = half[0].brush.transform().map(g->start());
        QVERIFY(qAbs(start.x() - 200) < 1);
    }

    void holdingForOneTickSwitchesGlideOff()
    {
        doc->addFrame(false);
        doc->setTween(0, 0, true, 0, 12);
        doc->setHold(0, 1);
        QVERIFY(!doc->tween(0, 0).on);
    }
};

DRIFT_TEST(ReviewFixTests)
#include "test_reviewfixes.moc"
