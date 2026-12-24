// The drawing pad itself: pencil, eraser, zoom, frames, layers, playback, files and the tutorial.
#include "harness.h"

#include <QAbstractButton>
#include <QDialog>
#include <QDockWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTimer>
#include "palette.h"
#include <QToolButton>
#include <QSlider>
#include <QComboBox>
#include <QCheckBox>

class CoreTests : public GuiTest {
    Q_OBJECT
private:
    // A control the person can see in the window, found by the words on it.
    template <class T> T *seen(const QString &text = QString())
    {
        for (T *w : window->findChildren<T *>())
            if (w->isVisible() && (text.isEmpty() || w->property("text").toString() == text))
                return w;
        return nullptr;
    }

private slots:
    void pencilSmoothsWobbles()
    {
        drag(canvas, wobble(300));
        QCOMPARE(doc->strokes().size(), 1);
        const QPainterPath smooth = doc->strokes()[0].path;
        QVERIFY(totalLength(smooth) < geo::polyLength(wobble(300)) * 0.92);
        QVERIFY(smooth.elementCount() < 80);          // a few curves, not 100 points
        QVERIFY(std::abs(smooth.pointAtPercent(0).x() - 100) < 2);
        QVERIFY(std::abs(smooth.pointAtPercent(1).x() - 600) < 2);
        shot("1-smooth");
    }

    void tidyRecognisesShapes()
    {
        canvas->settings.pencilMode = PencilMode::Tidy;
        drag(canvas, circle({200, 200}, 80));
        const QRectF b = doc->strokes()[0].path.boundingRect();
        QVERIFY(std::abs(b.width() - 160) < 8 && std::abs(b.height() - 160) < 8);
        QCOMPARE(doc->strokes()[0].path.elementCount(), 13);       // a true ellipse

        geo::Poly box;
        const QPointF corners[] = {{350, 120}, {520, 123}, {517, 260}, {352, 257}, {350, 120}};
        for (int s = 0; s < 4; ++s)
            for (int i = 0; i < 20; ++i)
                box.append(corners[s] + (corners[s + 1] - corners[s]) * (i / 20.0));
        box.append(corners[0]);
        drag(canvas, box);
        QCOMPARE(doc->strokes()[1].path.elementCount(), 5);        // a rectangle

        drag(canvas, {{100, 400}, {200, 403}, {300, 398}, {400, 401}});
        QCOMPARE(doc->strokes()[2].path.elementCount(), 2);        // a straight line
        shot("2-tidy");
    }

    void eraserCutsAndRemoves()
    {
        drag(canvas, {{100, 300}, {300, 300}, {500, 300}});
        canvas->setTool(Tool::Eraser);
        drag(canvas, {{300, 250}, {300, 350}});
        QCOMPARE(doc->strokes().size(), 1);
        QCOMPARE(geo::toChains(doc->strokes()[0].path).size(), 2);  // cut in two
        const double left = totalLength(doc->strokes()[0].path);
        QVERIFY(left > 340 && left < 390);
        canvas->undo();
        QCOMPARE(geo::toChains(doc->strokes()[0].path).size(), 1);

        canvas->settings.eraseWhole = true;
        drag(canvas, {{300, 250}, {300, 350}});
        QVERIFY(doc->strokes().isEmpty());
        canvas->undo();
        QCOMPARE(doc->strokes().size(), 1);

        // Erasing empty space must not add an undo step.
        drag(canvas, {{50, 50}, {60, 60}});
        canvas->undo();
        QVERIFY(doc->strokes().isEmpty());
    }

    void eraserMissLeavesLinesAlone()
    {
        QPainterPath curve(QPointF(100, 100));     // a curve that happens to be straight
        curve.cubicTo(200, 100, 300, 100, 400, 100);
        doc->strokes().append({curve, Qt::black, 3});
        canvas->setTool(Tool::Eraser);
        canvas->settings.eraseWhole = true;
        drag(canvas, {{250, 130}, {260, 130}});
        QCOMPARE(doc->strokes().size(), 1);
        QVERIFY(!doc->canUndo());
    }

    void resizeKeepsYourZoom()
    {
        canvas->setZoom(4);
        window->resize(1000, 700);
        QTest::qWait(100);
        QCOMPARE(canvas->zoom(), 4.0);
    }

    void spaceDragMovesThePage()
    {
        canvas->setFocus();
        const QPointF before = canvas->toScreen({0, 0});
        QTest::keyPress(canvas, Qt::Key_Space);
        drag(canvas, {{100, 100}, {180, 140}});
        QTest::keyRelease(canvas, Qt::Key_Space);
        QVERIFY(QLineF(before, canvas->toScreen({0, 0})).length() > 40);
        QVERIFY(doc->strokes().isEmpty());          // moving must not draw
    }

    void framesAndOnionSkin()
    {
        canvas->settings.pencilMode = PencilMode::Tidy;
        drag(canvas, circle({400, 120}, 40));
        canvas->addFrame(false);
        QCOMPARE(doc->frameCount(), 2);
        QCOMPARE(doc->current(), 1);
        QVERIFY(doc->strokes().isEmpty());

        const auto pixelAt = [&](QPointF p) {
            const QImage image = canvas->grab().toImage();
            return image.pixelColor((canvas->toScreen(p) * image.devicePixelRatio()).toPoint());
        };
        const QPointF onEarlier(440, 120);                 // right edge of the first ball
        QCOMPARE(pixelAt(onEarlier), QColor(Qt::white));
        QTest::keyClick(window.get(), Qt::Key_K);
        QVERIFY(canvas->onion().on);
        const QColor ghost = pixelAt(onEarlier);
        QVERIFY2(ghost.red() > ghost.blue() + 20, qPrintable(ghost.name()));

        drag(canvas, circle({400, 240}, 40));
        canvas->addFrame(false);
        drag(canvas, circle({400, 360}, 40));
        shot("3-onion");

        QTest::keyClick(window.get(), Qt::Key_Left);
        QCOMPARE(doc->current(), 1);
        QTest::keyClick(window.get(), Qt::Key_D);
        QCOMPARE(doc->frameCount(), 4);
        QCOMPARE(doc->strokes().size(), 1);
        canvas->removeFrame();
        QCOMPARE(doc->frameCount(), 3);
        canvas->undo();
        QCOMPARE(doc->frameCount(), 4);
    }

    void playbackRunsThroughFrames()
    {
        QTest::keyClick(window.get(), Qt::Key_Return);
        QVERIFY(!canvas->isPlaying());                      // one frame: nothing to play
        for (int i = 0; i < 3; ++i) {
            if (i)
                canvas->addFrame(false);
            drag(canvas, {{100.0 + i * 200, 300}, {200.0 + i * 200, 300}});
        }
        canvas->goToFrame(0);
        QString error;
        QTemporaryDir dir;
        doc->setFps(30);
        QVERIFY(doc->save(dir.filePath("p.drift"), &error));

        QSignalSpy shown(canvas, &Canvas::frameShown);
        QTest::keyClick(window.get(), Qt::Key_Return);
        QVERIFY(canvas->isPlaying());
        QTRY_VERIFY(shown.size() >= 5);                     // goes round again
        QList<int> order;
        for (int i = 0; i < 5; ++i)
            order << shown[i][0].toInt();
        QCOMPARE(order, QList<int>({0, 1, 2, 0, 1}));
        QVERIFY(!doc->isModified());
        shot("5-playing");

        drag(canvas, {{50, 50}, {90, 90}});                 // first click only stops
        QVERIFY(!canvas->isPlaying());
        QCOMPARE(doc->current(), shown.last()[0].toInt());
        QCOMPARE(doc->strokes().size(), 1);

        canvas->setLooping(false);
        canvas->goToFrame(2);
        canvas->play();                                     // at the end, so starts over
        QCOMPARE(canvas->shownFrame(), 0);
        QTRY_VERIFY(!canvas->isPlaying());
        QCOMPARE(doc->current(), 2);

        doc->clear();
        QVERIFY2(doc->load(dir.filePath("p.drift"), &error), qPrintable(error));
        QCOMPARE(doc->fps(), 30);
    }

    void zoomStaysSharp()
    {
        drag(canvas, {{100, 100}, {200, 180}, {300, 100}});
        QTest::qWait(300);
        const QPointF target = doc->strokes()[0].path.pointAtPercent(0.5);
        const QPointF centre(canvas->width() / 2.0, canvas->height() / 2.0);
        canvas->zoomAt(canvas->toScreen(target), 1);
        canvas->setZoom(1);
        for (double z : {64.0, 10000.0}) {
            canvas->fitPage();
            canvas->zoomAt(canvas->toScreen(target), z / canvas->zoom());
            const QPointF at = canvas->toScreen(target);
            const QImage image = canvas->grab().toImage();
            const double dpr = image.devicePixelRatio();
            const auto colour = [&](QPointF p) { return image.pixelColor((p * dpr).toPoint()); };
            // On the line it is solid ink; well outside its width it is clean paper.
            QVERIFY2(colour(at).lightness() < 80, qPrintable(QString::number(z)));
            const QPointF outside = at + QPointF(0, 3.0 * canvas->zoom());
            if (canvas->rect().contains(outside.toPoint()))
                QVERIFY(colour(outside).lightness() > 200);
        }
        canvas->setZoom(1e9);
        QCOMPARE(canvas->zoom(), Canvas::MaxZoom);
        // Drawing while zoomed far in keeps its detail.
        const QPointF o = canvas->toDoc(centre);
        const double px = 1 / canvas->zoom();
        drag(canvas, {o, o + QPointF(60, 40) * px, o + QPointF(120, 0) * px});
        QCOMPARE(doc->strokes().size(), 2);
        QVERIFY(doc->strokes()[1].path.boundingRect().width() > 100 * px);
    }

    void saveAndLoad()
    {
        QTemporaryDir dir;
        drag(canvas, wobble(200));
        canvas->addFrame(false);
        canvas->settings.color = QColor(200, 30, 30);
        drag(canvas, wobble(400));
        const QVector<Frame> before = doc->layers()[0].frames;
        QString error;
        QVERIFY2(doc->save(dir.filePath("a.drift"), &error), qPrintable(error));
        QVERIFY(!doc->isModified());
        doc->clear();
        QVERIFY2(doc->load(dir.filePath("a.drift"), &error), qPrintable(error));
        QCOMPARE(doc->frameCount(), 2);
        for (int f = 0; f < 2; ++f) {
            QCOMPARE(doc->layers()[0].frames[f][0].color, before[f][0].color);
            QCOMPARE(doc->layers()[0].frames[f][0].path.elementCount(), before[f][0].path.elementCount());
            for (int i = 0; i < before[f][0].path.elementCount(); ++i) {
                const QPointF a = doc->layers()[0].frames[f][0].path.elementAt(i), b = before[f][0].path.elementAt(i);
                QVERIFY(QLineF(a, b).length() < 1e-9);
            }
        }
        QFile bad(dir.filePath("bad.drift"));
        QVERIFY(bad.open(QIODevice::WriteOnly));
        bad.write("{\"format\":\"driftline\",\"version\":1,\"frames\":[[{\"path\":[[2,0,0]]}]]}");
        bad.close();
        QVERIFY(!doc->load(bad.fileName(), &error));
        QCOMPARE(doc->frameCount(), 2);                       // the open drawing is untouched
    }

    void tutorialCanBeCompletedOrClosed()
    {
        window->startTutorial();
        Tutorial *t = window->tutorial();
        QTemporaryDir dir;
        QStringList pretended;
        for (int step = 0; step < Tutorial::steps().size(); ++step) {
            QCOMPARE(t->currentStep(), step);
            const QStringList want = Tutorial::steps()[step].doneWhen;
            if (!want.isEmpty()) {
                QVERIFY(!t->stepDone());
                const QString action = want.first();
                if (action == "pencil") {
                    window->selectTool(Tool::Pencil);
                    drag(canvas, wobble(150 + step * 10));
                } else if (action == "undo") {
                    canvas->undo();
                } else if (action == "erase") {
                    window->selectTool(Tool::Eraser);
                    const QPointF on = doc->strokes().last().path.pointAtPercent(0.5);
                    drag(canvas, {on - QPointF(0, 30), on + QPointF(0, 30)});
                } else if (action == "zoom") {
                    canvas->zoomBy(2);
                } else if (action == "addframe") {
                    canvas->addFrame(false);
                } else if (action == "onion") {
                    canvas->addFrame(false);
                    QTest::keyClick(window.get(), Qt::Key_K);
                } else if (action == "play") {
                    QTest::keyClick(window.get(), Qt::Key_Return);
                    QTest::keyClick(window.get(), Qt::Key_Return);
                } else if (action == "flip") {
                    QTest::keyClick(window.get(), Qt::Key_Left);
                } else if (action == "line") {
                    window->selectTool(Tool::Line);
                    drag(canvas, {{100, 500}, {300, 520}});
                } else if (action == "rect") {
                    window->selectTool(Tool::Rect);
                    drag(canvas, {{400, 450}, {500, 530}});
                } else if (action == "pick") {
                    window->selectTool(Tool::Eyedropper);
                    click(canvas, {450, 490});               // inside the rectangle drawn two steps back
                } else if (action == "text") {
                    window->selectTool(Tool::Text);
                    QTimer::singleShot(300, this, [] {       // the box for typing is a dialog
                        if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                            dialog->findChild<QPlainTextEdit *>()->setPlainText("Hi");
                            dialog->accept();
                        }
                    });
                    click(canvas, {600, 100});
                    window->activateWindow();                // a real desktop does this when the dialog closes
                    (void)QTest::qWaitForWindowActive(window.get(), 1500);
                    canvas->setFocus();
                } else if (action == "brush") {
                    window->selectTool(Tool::Brush);
                    drag(canvas, {{560, 300}, {620, 330}, {700, 300}});
                } else if (action == "fill") {
                    window->selectTool(Tool::Rect);          // an outline to pour into
                    drag(canvas, {{560, 420}, {700, 540}});
                    window->selectTool(Tool::Bucket);
                    click(canvas, {30, 580});                 // the open page beside everything
                } else if (action == "move") {
                    window->selectTool(Tool::Select);
                    drag(canvas, {{450, 490}, {470, 420}});   // the rectangle: pressing inside picks it up
                } else if (action == "bend") {
                    window->selectTool(Tool::Select);
                    click(canvas, {760, 40});                 // an empty part of the page: nothing is picked
                    drag(canvas, {{200, 510}, {200, 470}});   // the middle of the straight line
                } else if (action == "hold") {
                    window->findChild<QSpinBox *>("hold")->setValue(3);
                } else if (action == "addlayer") {
                    window->findChild<QAbstractButton *>("addLayer")->click();
                } else if (action == "still") {
                    window->findChild<QAbstractButton *>("still")->click();   // the top row: the new layer
                } else if (action == "smoothing") {
                    QSlider *smoothing = nullptr;            // the first slider showing for the pencil
                    window->selectTool(Tool::Pencil);
                    for (QSlider *s : window->findChildren<QSlider *>())
                        if (!smoothing && s->isVisible() && s->maximum() == 100)
                            smoothing = s;
                    QVERIFY(smoothing);
                    smoothing->setValue(80);
                } else if (action == "tidy") {
                    window->selectTool(Tool::Pencil);
                    QComboBox *style = nullptr;               // not the tutorial's own list of lessons
                    for (QComboBox *c : window->findChildren<QComboBox *>())
                        if (c->isVisible() && c->itemText(0) == "Tidy shapes")
                            style = c;
                    QVERIFY(style);
                    style->setCurrentIndex(0);
                } else if (action == "wholeerase") {
                    window->selectTool(Tool::Eraser);
                    QTRY_VERIFY(seen<QCheckBox>("Whole lines"));   // the bar lays itself out a moment later
                    seen<QCheckBox>("Whole lines")->click();
                } else if (action == "pan") {
                    QTest::keyPress(canvas, Qt::Key_Space);
                    drag(canvas, {{300, 300}, {330, 320}});
                    QTest::keyRelease(canvas, Qt::Key_Space);
                    canvas->fitPage();
                } else if (action == "color") {
                    ColorButton *line = nullptr;
                    for (ColorButton *b : window->findChildren<ColorButton *>())
                        if (!line && b->isVisible())
                            line = b;
                    QVERIFY(line);
                    emit line->colorChosen(QColor(20, 60, 200));   // what a click in its palette sends
                } else if (action == "fillstyle") {
                    window->selectTool(Tool::Rect);
                    auto *open = window->findChild<QToolButton *>("fillStyle");
                    QTRY_VERIFY(open->isVisible());
                    open->click();
                    auto *blend = seen<QPushButton>("Straight blend");
                    QVERIFY(blend);
                    blend->click();
                    const int had = doc->strokes().size();
                    drag(canvas, {{620, 180}, {700, 240}});   // adds the fill, then its outline
                    QVERIFY(doc->strokes().size() > had && doc->strokes()[had].brush.gradient());
                    seen<QPushButton>("One colour")->click();
                    open->click();
                } else if (action == "scale") {
                    window->selectTool(Tool::Rect);
                    const int had = doc->strokes().size();
                    drag(canvas, {{620, 60}, {700, 120}});       // the fill, then its outline
                    window->selectTool(Tool::Select);
                    click(canvas, {660, 90});                    // inside: the fill is picked
                    const QRectF before = doc->strokes()[had].path.boundingRect();
                    const double pad = 4 * canvas->pixel();      // the box sits a little clear of the shape
                    const QPointF corner = before.bottomRight() + QPointF(pad, pad);
                    drag(canvas, {corner, corner + QPointF(30, 20)});
                    QVERIFY(doc->strokes()[had].path.boundingRect().width() > before.width() + 20);
                } else if (action == "symbol") {
                    window->selectTool(Tool::Select);
                    click(canvas, {760, 40});
                    click(canvas, {680, 100});
                    QTest::keyClick(window.get(), Qt::Key_F8);
                    QCOMPARE(doc->symbols().size(), 1);
                    canvas->setFocus();                      // keeps the name shown
                } else if (action == "glide") {
                    canvas->addFrame(false);
                    window->selectTool(Tool::Rect);
                    drag(canvas, {{100, 100}, {160, 160}});
                    canvas->addFrame(true);
                    canvas->goToFrame(doc->current() - 1);
                    auto *glide = window->findChild<QCheckBox *>("glide");
                    QVERIFY(glide && glide->isEnabled());
                    glide->click();
                } else {
                    pretended << action;
                    t->notify(action);   // saving and exporting open the system's file windows
                }
                QVERIFY2(t->stepDone(), qPrintable(Tutorial::steps()[step].title));
            }
            if (Tutorial::steps()[step].title == "Turn on onion skin")
                shot("4-tutorial");
            auto buttons = t->findChildren<QPushButton *>();
            for (QPushButton *b : buttons) {
                if (b->text() == "Next" || b->text() == "Finish") {
                    b->click();
                    break;
                }
            }
        }
        QCOMPARE(pretended, QStringList({"save", "export"}));
        QVERIFY(!t->isRunning());
        window->startTutorial(3);
        QVERIFY(t->isRunning());
        window->findChild<QDockWidget *>()->close();
        QVERIFY(!t->isRunning());
    }

    void layersHoldsAndGradientsSurviveSaving()
    {
        drag(canvas, {{100, 100}, {300, 100}});
        doc->addLayer();                                  // "Layer 2" on top, now current
        QCOMPARE(doc->layerCount(), 2);
        QCOMPARE(doc->currentLayer(), 1);
        QVERIFY(doc->strokes().isEmpty());
        drag(canvas, {{100, 200}, {300, 200}});
        QCOMPARE(doc->flattened(0).size(), 2);
        doc->setLayerStill(0, true);                      // the first layer becomes a backdrop
        canvas->addFrame(false);
        QCOMPARE(doc->frameCount(), 2);
        QCOMPARE(doc->flattened(1).size(), 1);            // the backdrop shows; the new drawing is blank
        doc->setHold(1, 3);
        QCOMPARE(doc->totalTicks(), 4);
        doc->setLayerLocked(1, true);
        drag(canvas, {{100, 300}, {300, 300}});           // locked: nothing is drawn
        QVERIFY(doc->strokes().isEmpty());
        doc->setLayerLocked(1, false);

        Stroke blob;                                      // a gradient fill
        blob.path.addEllipse(QPointF(400, 300), 50, 40);
        blob.fill = true;
        QLinearGradient g(350, 300, 450, 300);
        g.setColorAt(0, Qt::red);
        g.setColorAt(1, Qt::blue);
        blob.brush = QBrush(g);
        doc->checkpoint();
        doc->strokes().append(blob);
        doc->commit();
        QVERIFY(pixelAt({360, 300}).red() > pixelAt({440, 300}).red() + 60);
        shot("layers-gradient");

        QTemporaryDir dir;
        QString error;
        QVERIFY(doc->save(dir.filePath("l.drift"), &error));
        Document again;
        QVERIFY2(again.load(dir.filePath("l.drift"), &error), qPrintable(error));
        QCOMPARE(again.layerCount(), 2);
        QVERIFY(again.layers()[0].still);
        QCOMPARE(again.frameCount(), 2);
        QCOMPARE(again.hold(1), 3);
        QCOMPARE(again.drawing(1, 1).size(), 1);
        QVERIFY(again.drawing(1, 1)[0].brush.gradient());
        QCOMPARE(again.drawing(1, 1)[0].brush.gradient()->stops().size(), 2);
        QVERIFY(sameFrame(again.drawing(0, 1), doc->drawing(0, 0)));

        doc->moveFrame(1, 0);
        QCOMPARE(doc->hold(0), 3);
        QCOMPARE(doc->current(), 0);
        canvas->undo();
        QCOMPARE(doc->hold(1), 3);
        doc->removeLayer(1);
        QCOMPARE(doc->layerCount(), 1);
        canvas->undo();
        QCOMPARE(doc->layerCount(), 2);
    }
};

DRIFT_TEST(CoreTests)
#include "test_core.moc"
