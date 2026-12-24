// Faults found by reading the code, each pinned here so that it stays mended.
#include "fillregion.h"
#include "harness.h"
#include "render.h"
#include "tween.h"

#include <QTemporaryDir>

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

    void copiedFramesAreSavedOnceAndComeBack()
    {
        Stroke line;
        line.path.moveTo(10, 10);
        for (int i = 0; i < 200; ++i)
            line.path.lineTo(10 + i, 10 + (i % 7));
        doc->strokes().append(line);
        QTemporaryDir dir;
        QString error;
        const QString one = dir.filePath("one.drift"), many = dir.filePath("many.drift");
        QVERIFY(doc->save(one, &error));
        for (int i = 0; i < 30; ++i)
            doc->addFrame(true);
        QVERIFY(doc->save(many, &error));
        QVERIFY(QFileInfo(many).size() < 2 * QFileInfo(one).size());
        Document back;
        QVERIFY2(back.load(many, &error), qPrintable(error));
        QCOMPARE(back.frameCount(), 31);
        for (int f = 0; f < 31; ++f)
            QVERIFY(sameFrame(back.drawing(0, f), doc->drawing(0, f)));
        QCOMPARE(back.drawing(0, 30).constData(), back.drawing(0, 0).constData());
    }

    // What the eraser leaves after a long drag is the same as the whole trail rubbed out at once.
    void aLongEraserDragRubsOutItsWholeTrail()
    {
        Stroke line;
        line.path.moveTo(100, 200);
        line.path.lineTo(500, 200);
        doc->strokes().append(line);
        canvas->setTool(Tool::Eraser);
        geo::Poly trail;
        for (int x = 200; x <= 400; x += 10)
            trail.append(QPointF(x, 200));
        drag(canvas, trail);
        const QVector<geo::Poly> left = geo::flatten(doc->strokes()[0].path, 0.1);
        QCOMPARE(left.size(), 2);                                   // the two ends
        QVERIFY(left[0].last().x() < 200 && left[1].first().x() > 400);
        QVERIFY(doc->undo());                                       // the whole drag is one step
        QCOMPARE(geo::flatten(doc->strokes()[0].path, 0.1).size(), 1);
    }
};

DRIFT_TEST(ReviewFixTests)
#include "test_reviewfixes.moc"
