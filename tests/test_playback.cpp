// Playback and onion skin with held frames, layers that stay still, looping, and things done while it plays.
#include "framestrip.h"
#include "harness.h"
#include "tween.h"

#include <QAction>
#include <QElapsedTimer>
#include <QPushButton>
#include <QSpinBox>
#include <QTemporaryDir>

class PlaybackTests : public GuiTest {
    Q_OBJECT

    static Stroke box(double x, double y, const QColor &color = Qt::red, double size = 60)
    {
        Stroke s;
        s.path.addRect(x, y, size, size);
        s.color = color;
        s.fill = true;
        return s;
    }

    void put(const Stroke &s)
    {
        doc->checkpoint();
        doc->strokes().append(s);
        doc->commit();
    }

    // `count` frames; frame i has a red square whose middle is spot(i). Frame 1 is showing.
    static QPointF spot(int i) { return QPointF(130 + i * 100, 330); }
    void movie(int count)
    {
        for (int i = 0; i < count; ++i) {
            if (i)
                canvas->addFrame(false);
            put(box(100 + i * 100, 300));
        }
        canvas->goToFrame(0);
    }

    QAction *menuAction(const QString &text) const
    {
        for (QAction *a : window->findChildren<QAction *>())
            if (a->text() == text)
                return a;
        return nullptr;
    }

    static bool reddish(const QColor &c) { return c.red() > c.blue() + 30 && c != QColor(Qt::red); }
    static bool bluish(const QColor &c) { return c.blue() > c.red() + 30; }

private slots:
    void heldFramesStayUpLonger()
    {
        movie(3);
        doc->setHold(1, 6);
        doc->setFps(25);                                    // 40 ms a tick
        QVector<QPair<int, qint64>> seen;
        QElapsedTimer clock;
        connect(canvas, &Canvas::frameShown, this, [&](int f) { seen.append({f, clock.elapsed()}); });
        clock.start();
        canvas->play();
        QTRY_VERIFY_WITH_TIMEOUT(seen.size() >= 5, 5000);   // 0 1 2 0 1
        canvas->stopPlayback();
        QCOMPARE(seen[1].first, 1);
        QCOMPARE(seen[2].first, 2);
        QCOMPARE(seen[3].first, 0);
        const qint64 held = seen[2].second - seen[1].second, plain = seen[3].second - seen[2].second;
        QVERIFY2(held >= 200 && held > 3 * plain, qPrintable(QString("held %1 ms, plain %2 ms").arg(held).arg(plain)));
        disconnect(canvas, &Canvas::frameShown, this, nullptr);
    }

    void aLayerThatStaysStillShowsOnEveryFrame()
    {
        put(box(600, 100, Qt::blue));                       // the backdrop, on layer 1
        doc->setLayerStill(0, true);
        doc->addLayer("moving");
        movie(3);
        QCOMPARE(doc->layers()[0].frames.size(), 1);
        doc->setFps(30);
        doc->setHold(1, 30);
        canvas->play();
        QTRY_COMPARE_WITH_TIMEOUT(canvas->shownFrame(), 1, 3000);
        QCOMPARE(pixelAt({630, 130}), QColor(Qt::blue));
        QCOMPARE(pixelAt(spot(1)), QColor(Qt::red));
        QCOMPARE(pixelAt(spot(0)), QColor(Qt::white));
        canvas->stopPlayback();
        QCOMPARE(doc->current(), 1);
        QCOMPARE(pixelAt({630, 130}), QColor(Qt::blue));
    }

    void onionSkinKeepsToItsReachAndToMovingLayers()
    {
        put(box(600, 100, Qt::blue));
        doc->setLayerStill(0, true);
        doc->addLayer("moving");
        movie(5);
        doc->setHold(1, 9);                                 // holding a frame longer does not change its neighbours
        canvas->goToFrame(2);
        canvas->setOnion({true, 1, 1});
        QVERIFY(reddish(pixelAt(spot(1))));
        QVERIFY(bluish(pixelAt(spot(3))));
        QCOMPARE(pixelAt(spot(0)), QColor(Qt::white));      // out of reach
        QCOMPARE(pixelAt(spot(4)), QColor(Qt::white));
        QCOMPARE(pixelAt(spot(2)), QColor(Qt::red));
        QCOMPARE(pixelAt({630, 130}), QColor(Qt::blue));    // the backdrop is not tinted
        canvas->setOnion({true, 2, 0});
        QVERIFY(reddish(pixelAt(spot(0))));
        QVERIFY(reddish(pixelAt(spot(1))));
        QCOMPARE(pixelAt(spot(3)), QColor(Qt::white));

        canvas->goToFrame(0);                               // no skins from beyond either end
        canvas->setOnion({true, 2, 2});
        QCOMPARE(pixelAt(spot(4)), QColor(Qt::white));
        QCOMPARE(pixelAt(spot(3)), QColor(Qt::white));
        QVERIFY(bluish(pixelAt(spot(1))));
        canvas->goToFrame(4);
        QCOMPARE(pixelAt(spot(0)), QColor(Qt::white));
        QVERIFY(reddish(pixelAt(spot(3))));

        doc->setCurrentLayer(0);                            // the still layer has no neighbours to show
        canvas->goToFrame(2);
        QCOMPARE(pixelAt(spot(1)), QColor(Qt::white));
        QCOMPARE(pixelAt(spot(3)), QColor(Qt::white));
        QCOMPARE(pixelAt({630, 130}), QColor(Qt::blue));

        doc->setCurrentLayer(1);                            // and nothing is skinned while it plays
        doc->setFps(30);
        doc->setHold(2, 60);
        canvas->play();
        QVERIFY(canvas->isPlaying());
        QCOMPARE(canvas->shownFrame(), 2);
        QCOMPARE(pixelAt(spot(1)), QColor(Qt::white));
        QCOMPARE(pixelAt(spot(3)), QColor(Qt::white));
        canvas->stopPlayback();
        QVERIFY(reddish(pixelAt(spot(1))));
    }

    void loopingOffEndsOnTheLastFrame()
    {
        movie(4);
        doc->setFps(60);
        doc->setHold(3, 4);
        canvas->setLooping(false);
        canvas->goToFrame(2);
        QSignalSpy shown(canvas, &Canvas::frameShown);
        canvas->play();                                     // from where you are
        QCOMPARE(canvas->shownFrame(), 2);
        QTRY_VERIFY_WITH_TIMEOUT(!canvas->isPlaying(), 3000);
        QCOMPARE(doc->current(), 3);
        QList<int> order;
        for (const auto &s : shown)
            order << s[0].toInt();
        QCOMPARE(order, QList<int>({2, 3, 3}));             // the last one is the stop
        QCOMPARE(pixelAt(spot(3)), QColor(Qt::red));

        canvas->setLooping(true);
        shown.clear();
        canvas->play();                                     // on the last frame: from the start
        QTRY_VERIFY_WITH_TIMEOUT(shown.size() >= 6, 3000);
        canvas->stopPlayback();
        QCOMPARE(shown[0][0].toInt(), 0);
        QCOMPARE(shown[3][0].toInt(), 3);
        QCOMPARE(shown[4][0].toInt(), 0);
    }

    void arrowKeysStepFromTheFrameThatIsPlaying()
    {
        movie(5);
        doc->setFps(30);
        doc->setHold(2, 90);
        QAction *next = menuAction("Ne&xt frame"), *previous = menuAction("&Previous frame");
        QVERIFY(next && previous);
        canvas->play();
        QTRY_COMPARE_WITH_TIMEOUT(canvas->shownFrame(), 2, 3000);
        next->trigger();
        QVERIFY(!canvas->isPlaying());
        QCOMPARE(doc->current(), 3);                        // one on from what was on the page, not from frame 1

        canvas->goToFrame(0);
        canvas->play();
        QTRY_COMPARE_WITH_TIMEOUT(canvas->shownFrame(), 2, 3000);
        previous->trigger();
        QVERIFY(!canvas->isPlaying());
        QCOMPARE(doc->current(), 1);
    }

    void aNewDrawingStopsThePlaying()
    {
        movie(3);
        doc->setFps(30);
        auto *play = window->findChild<FrameStrip *>()->findChild<QPushButton *>();
        for (QPushButton *b : window->findChild<FrameStrip *>()->findChildren<QPushButton *>())
            if (b->text().contains("Play"))
                play = b;
        QVERIFY(play->text().contains("Play"));
        canvas->play();
        QTRY_COMPARE_WITH_TIMEOUT(canvas->shownFrame(), 2, 3000);
        doc->clear();                                       // File > New
        QVERIFY(!canvas->isPlaying());                      // one frame cannot play
        QVERIFY(play->text().contains("Play"));
        QCOMPARE(canvas->shownFrame(), 0);
        QCOMPARE(doc->current(), 0);
    }

    void openingADrawingStopsThePlaying()
    {
        movie(4);
        doc->setFps(30);
        QTemporaryDir dir;
        QString error;
        QVERIFY(doc->save(dir.filePath("four.drift"), &error));
        canvas->play();
        QTRY_COMPARE_WITH_TIMEOUT(canvas->shownFrame(), 2, 3000);
        QVERIFY(window->openFile(dir.filePath("four.drift")));
        QVERIFY(!canvas->isPlaying());                      // it does not carry on part of the way through
        QCOMPARE(doc->frameCount(), 4);
        QCOMPARE(canvas->shownFrame(), doc->current());
    }

    void changesWhileItPlaysAreSafe()
    {
        put(box(600, 100, Qt::blue));
        doc->setLayerStill(0, true);
        doc->addLayer("moving");
        movie(4);
        doc->setFps(60);
        canvas->play();
        QTest::qWait(60);
        QVERIFY(canvas->isPlaying());
        const Frame before = doc->drawing(1, doc->current());
        QTest::keyClick(canvas, Qt::Key_Delete);            // keys for the tools do nothing while it plays
        QTest::keyClick(canvas, Qt::Key_A, Qt::ControlModifier);
        QVERIFY(sameFrame(doc->drawing(1, doc->current()), before));
        QVERIFY(canvas->isPlaying());

        doc->setFps(30);                                    // a new speed carries on
        QVERIFY(canvas->isPlaying());
        doc->setLayerVisible(0, false);                     // hiding a layer shows at once
        QCOMPARE(pixelAt({630, 130}), QColor(Qt::white));
        doc->setLayerVisible(0, true);
        QCOMPARE(pixelAt({630, 130}), QColor(Qt::blue));
        doc->setCurrentLayer(0);
        QVERIFY(canvas->isPlaying());
        doc->removeLayer(1);                                // the moving layer goes: still four frames
        QCOMPARE(doc->frameCount(), 4);
        QTest::qWait(120);
        QVERIFY(canvas->isPlaying());
        QCOMPARE(pixelAt({630, 130}), QColor(Qt::blue));

        canvas->undo();                                     // undo stops it and brings the layer back
        QVERIFY(!canvas->isPlaying());
        QCOMPARE(doc->layerCount(), 2);
        canvas->play();
        QTest::qWait(50);
        canvas->addFrame(true);                             // a copy of the frame that was showing, after it
        QVERIFY(!canvas->isPlaying());
        QCOMPARE(doc->frameCount(), 5);
        canvas->play();
        QTest::qWait(50);
        const int showing = canvas->shownFrame();
        canvas->removeFrame();
        QVERIFY(!canvas->isPlaying());
        QCOMPARE(doc->frameCount(), 4);
        QCOMPARE(doc->current(), std::min(showing, 3));
    }

    void aPickedShapeIsLeftAloneWhileItPlays()
    {
        movie(3);
        doc->setFps(30);
        doc->setHold(1, 90);
        canvas->setTool(Tool::Select);
        click(canvas, spot(0));
        canvas->setFillColor(Qt::green);                    // picked shapes take the colour: that is the design
        QCOMPARE(doc->drawing(0, 0)[0].color, QColor(Qt::green));
        canvas->play();
        QTRY_COMPARE_WITH_TIMEOUT(canvas->shownFrame(), 1, 3000);
        canvas->setFillColor(Qt::blue);                     // frame 1 is not on the page now
        QCOMPARE(doc->drawing(0, 0)[0].color, QColor(Qt::green));
        canvas->stopPlayback();
        QCOMPARE(doc->drawing(0, 0)[0].color, QColor(Qt::green));
        QCOMPARE(doc->drawing(0, 1)[0].color, QColor(Qt::red));
    }

    void aGlideOnAHeldFrameReachesTheNextFrameOnTime()
    {
        movie(3);
        doc->setTween(0, 0, true, 0, 4);
        QCOMPARE(doc->hold(0), 4);
        // The pictures of the movie: four on the way, then the two that stand.
        const QVector<Moment> all = moments(*doc);
        QCOMPARE(all.size(), 6);
        QVERIFY(sameFrame(drawingAt(*doc, 0, 0, 0), doc->drawing(0, 0)));
        QVERIFY(!sameFrame(drawingAt(*doc, 0, 0, 3), doc->drawing(0, 1)));   // the last step is not yet the next frame
        // A layer that stays still takes no part in it.
        doc->addLayer("back");
        put(box(600, 100, Qt::blue));
        doc->setLayerStill(1, true);
        QVERIFY(!glides(*doc, 1, 0));
        QVERIFY(sameFrame(drawingAt(*doc, 1, 0, 2), doc->drawing(1, 2)));
        doc->setFps(30);
        doc->setHold(1, 60);
        canvas->setLooping(false);
        canvas->play();
        QTRY_COMPARE_WITH_TIMEOUT(canvas->shownFrame(), 1, 3000);
        QCOMPARE(pixelAt(spot(1)), QColor(Qt::red));
        QCOMPARE(pixelAt({630, 130}), QColor(Qt::blue));
        canvas->stopPlayback();
    }
};
DRIFT_TEST(PlaybackTests)
#include "test_playback.moc"
