// Gliding from one frame to the next: the in-between drawings, the switch in the timeline, playback, onion skin
// and exports.
#include "aviwriter.h"
#include "framestrip.h"
#include "gifwriter.h"
#include "harness.h"
#include "render.h"
#include "tween.h"

#include <QCheckBox>
#include <QComboBox>
#include <QImageReader>
#include <QPushButton>
#include <QTemporaryDir>

class TweenTests : public GuiTest {
    Q_OBJECT

    static Stroke box(double x, double y, const QColor &color = Qt::red, double size = 100)
    {
        Stroke s;
        s.path.addRect(x, y, size, size);
        s.color = color;
        s.fill = true;
        return s;
    }

    // A line through these points, cut into `pieces` straight bits.
    static Stroke drawn(const QPolygonF &corners, int pieces)
    {
        QPainterPath whole;
        whole.addPolygon(corners);
        Stroke s;
        s.path.moveTo(corners.first());
        for (int i = 1; i <= pieces; ++i)
            s.path.lineTo(whole.pointAtPercent(double(i) / pieces));
        return s;
    }

    static QPolygonF loop(double from, double sweep)
    {
        QPolygonF p;
        for (int i = 0; i <= 90; ++i) {
            const double a = from + sweep * i / 90;
            p << QPointF(200 + 100 * std::cos(a), 200 + 100 * std::sin(a));
        }
        return p;
    }

    void put(const Stroke &s)
    {
        doc->checkpoint();
        doc->strokes().append(s);
        doc->commit();
    }

    // A red square on the left in frame 1 and on the right in frame 2; frame 1 is showing.
    void twoKeys()
    {
        put(box(100, 250));
        canvas->addFrame(true);
        doc->checkpoint();
        doc->strokes()[0] = transformed(doc->strokes()[0], QTransform::fromTranslate(400, 0));
        doc->commit();
        canvas->goToFrame(0);
    }

    QCheckBox *glide() const { return window->findChild<QCheckBox *>("glide"); }
    QComboBox *ease() const { return window->findChild<QComboBox *>("ease"); }
    static QPointF middle(const Stroke &s) { return s.path.boundingRect().center(); }

private slots:
    void easingBendsTimeButKeepsTheEnds()
    {
        for (int e : {-100, 0, 100}) {
            QCOMPARE(eased(0, e), 0.0);
            QCOMPARE(eased(1, e), 1.0);
        }
        QCOMPARE(eased(0.5, 0), 0.5);
        QCOMPARE(eased(0.5, -100), 0.25);
        QCOMPARE(eased(0.5, 100), 0.75);
    }

    void movingSizingAndColour()
    {
        const Frame from{box(0, 0, Qt::red)}, to{box(400, 0, Qt::blue, 300)};
        const Frame mid = between(from, to, 0.5);
        QCOMPARE(mid.size(), 1);
        const QRectF r = mid[0].path.boundingRect();
        QVERIFY(QLineF(r.center(), QPointF(300, 100)).length() < 0.01);
        QVERIFY(std::abs(r.width() - 200) < 0.01);
        QVERIFY(std::abs(mid[0].color.redF() - 0.5) < 0.01);
        QVERIFY(std::abs(mid[0].color.blueF() - 0.5) < 0.01);
    }

    void turningKeepsTheSize()
    {
        Frame from{box(-50, -50)}, to{transformed(box(-50, -50), QTransform().rotate(90))};
        const Frame mid = between(from, to, 0.5);
        // Half way through a quarter turn the square stands on its corner, no smaller than before.
        QVERIFY(std::abs(mid[0].path.boundingRect().width() - 100 * std::sqrt(2.0)) < 0.01);
    }

    void aShapeDrawnAgainAtASlantTurns()
    {
        const QPolygonF arrow{{-100, 0}, {100, 0}, {50, -50}, {100, 0}, {50, 50}};
        const Frame mid = between({drawn(arrow, 40)}, {drawn(QTransform().rotate(120).map(arrow), 47)}, 0.5);
        // Half way round it is the same arrow at 60 degrees, not a crumpled one.
        const QPolygonF back = QTransform().rotate(-60).map(mid[0].path.toSubpathPolygons().value(0));
        QVERIFY(std::abs(back.boundingRect().width() - 200) < 8);
        QVERIFY(std::abs(back.boundingRect().height() - 100) < 8);
    }

    void aLoopDrawnAgainFromElsewhereStaysRound()
    {
        // Hand-drawn loops never quite close, and can start anywhere and go either way round.
        for (int pieces : {60, 67}) {
            const Frame mid = between({drawn(loop(0, 6.2), 60)}, {drawn(loop(2.5, -6.22), pieces)}, 0.5);
            const QRectF r = mid[0].path.boundingRect();
            QVERIFY(r.width() > 185);
            QVERIFY(r.height() > 185);
        }
    }

    void differentShapesMorphAndNewOnesFade()
    {
        Stroke round = box(0, 0);
        round.path = QPainterPath();
        round.path.addEllipse(200, 0, 100, 100);
        const Frame mid = between({box(0, 0)}, {round, box(0, 300, Qt::green)}, 0.5);
        QCOMPARE(mid.size(), 2);
        QVERIFY(QLineF(middle(mid[0]), QPointF(150, 50)).length() < 3);
        QVERIFY(std::abs(mid[1].color.alphaF() - 0.5) < 0.01);
        const Frame gone = between({box(0, 0)}, {}, 0.75);
        QVERIFY(std::abs(gone[0].color.alphaF() - 0.25) < 0.01);
    }

    void placedSymbolsGlide()
    {
        const int id = doc->addSymbol("Ball", {box(-50, -50)});
        QVERIFY(id);
        const Stroke a = doc->instance(id, QTransform::fromTranslate(100, 100));
        const Stroke b = doc->instance(id, QTransform().translate(500, 100).rotate(90).scale(2, 2));
        const Frame mid = between({a}, {b}, 0.5);
        QVERIFY(mid[0].isInstance());
        QVERIFY(QLineF(mid[0].use->place.map(QPointF()), QPointF(300, 100)).length() < 0.01);
        QVERIFY(std::abs(std::sqrt(mid[0].use->place.determinant()) - 1.5) < 0.01);
    }

    void gradientsStayWithAReshapedShape()
    {
        Stroke a = box(0, 0);
        QLinearGradient shade(0, 0, 100, 0);
        shade.setColorAt(0, Qt::red);
        shade.setColorAt(1, Qt::blue);
        a.brush = QBrush(shade);
        Stroke bent = transformed(a, QTransform::fromTranslate(400, 0));
        bent.path.setElementPositionAt(2, 560, 160);                    // one corner pulled out
        Stroke round = transformed(a, QTransform::fromTranslate(400, 0));
        round.path = QPainterPath();
        round.path.addEllipse(400, 0, 100, 100);
        for (const Stroke &b : {bent, round}) {
            const Frame mid = between({a}, {b}, 0.5);
            QVERIFY(std::abs(mid[0].brush.transform().dx() - 200) < 1);
            const Frame nearly = between({a}, {b}, 0.999);
            QVERIFY(std::abs(nearly[0].brush.transform().dx() - 400) < 1);
        }
    }

    void untouchedShapesStayPut()
    {
        // One of two look-alike squares is deleted: the other must not slide over to take its place.
        Frame mid = between({box(0, 0), box(300, 0)}, {box(300, 0)}, 0.5);
        QCOMPARE(mid.size(), 2);
        QCOMPARE(middle(mid[1]), QPointF(350, 50));
        QCOMPARE(mid[1].color.alphaF(), 1.0f);
        QVERIFY(mid[0].color.alphaF() < 0.6f);
        // One deleted and one new one drawn, so the count is the same.
        mid = between({box(0, 0), box(300, 0)}, {box(300, 0), box(0, 300, Qt::green)}, 0.5);
        QCOMPARE(mid.size(), 2);                        // the deleted one turns into the new one
        int still = 0;
        for (const Stroke &s : mid)
            still += middle(s) == QPointF(350, 50) && s.color == QColor(Qt::red);
        QCOMPARE(still, 1);
    }

    void absurdlyManyPartsDoNotFreeze()
    {
        Stroke a = box(0, 0);
        for (int i = 0; i < 3000; ++i)
            a.path.addRect(i, 200, 1, 1);
        const Frame mid = between({a}, {box(400, 0)}, 0.25);
        QCOMPARE(mid[0].path.elementCount(), a.path.elementCount());
    }

    void copyingAGlidingFrameKeepsItsTime()
    {
        twoKeys();
        glide()->click();
        canvas->addFrame(true);
        QCOMPARE(doc->hold(1), 12);
        QVERIFY(doc->tween(0, 1).on);
        canvas->undo();
        canvas->goToFrame(1);
        canvas->addFrame(true);                         // a frame that does not glide copies as before
        QCOMPARE(doc->hold(2), 1);
    }

    void theSwitchInTheTimeline()
    {
        QVERIFY(!glide()->isEnabled());                 // only one frame: nothing to glide into
        twoKeys();
        QVERIFY(glide()->isEnabled());
        QVERIFY(!ease()->isEnabled());
        glide()->click();
        QVERIFY(doc->tween(0, 0).on);
        QCOMPARE(doc->hold(0), 12);                     // a second to happen in
        QVERIFY(ease()->isEnabled());
        shot("tween-switch");
        ease()->setCurrentIndex(2);
        emit ease()->activated(2);
        QCOMPARE(doc->tween(0, 0).ease, 100);
        canvas->undo();
        QCOMPARE(doc->tween(0, 0).ease, 0);
        canvas->undo();                                 // the switch and its length are one step
        QVERIFY(!doc->tween(0, 0).on);
        QCOMPARE(doc->hold(0), 1);
        QVERIFY(!glide()->isChecked());
        canvas->redo();
        QVERIFY(glide()->isChecked());
        canvas->goToFrame(1);
        QVERIFY(!glide()->isEnabled());                 // the last frame
    }

    void playbackShowsTheInBetweens()
    {
        twoKeys();
        glide()->click();
        QCOMPARE(pixelAt({150, 300}), QColor(Qt::red));
        canvas->play();
        QTRY_VERIFY_WITH_TIMEOUT(pixelAt({350, 300}) == QColor(Qt::red), 3000);
        QCOMPARE(canvas->shownFrame(), 0);              // still on the way, not yet at the second frame
        shot("tween-playing");
        canvas->stopPlayback();
        QCOMPARE(pixelAt({150, 300}), QColor(Qt::red));
    }

    void onionSkinShowsTheWay()
    {
        twoKeys();
        const QColor before = pixelAt({350, 300});
        canvas->setOnion({true, 1, 1});
        QCOMPARE(pixelAt({350, 300}), before);          // the two keys leave the middle empty
        glide()->click();
        QVERIFY(pixelAt({350, 300}) != before);
        shot("tween-onion");
    }

    void exportsHaveEveryInBetween()
    {
        twoKeys();
        QCOMPARE(moments(*doc).size(), 2);
        glide()->click();
        QCOMPARE(moments(*doc).size(), 13);
        QCOMPARE(gifDelays(*doc).size(), 13);
        QCOMPARE(sheetGrid(*doc), QSize(4, 4));
        const QImage mid = renderFrame(*doc, 0, QSize(800, 600), false, 6);
        QCOMPARE(mid.pixelColor(350, 300), QColor(Qt::red));
        QVERIFY(mid.pixelColor(150, 300) != QColor(Qt::red));

        QTemporaryDir dir;
        QString error;
        QVERIFY(exportPictures(*doc, dir.filePath("p.png"), {}, &error));
        QCOMPARE(QImage(sequenceName(dir.filePath("p.png"), 6)).pixelColor(350, 300), QColor(Qt::red));
        QVERIFY(QFile::exists(sequenceName(dir.filePath("p.png"), 12)));
        QVERIFY(exportGif(*doc, dir.filePath("a.gif"), {}, &error));
        QImageReader gif(dir.filePath("a.gif"));
        if (gif.canRead())                              // only where the picture reader for GIFs is installed
            QCOMPARE(gif.imageCount(), 13);
        QVERIFY(exportVideo(*doc, dir.filePath("v.avi"), {}, &error));
        QVERIFY(QFileInfo(dir.filePath("v.avi")).size() > 0);
    }
};

DRIFT_TEST(TweenTests)
#include "test_tween.moc"
