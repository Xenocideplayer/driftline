// The timeline under the page: the layer list, the row of frames, holds, reordering and speed with big movies.
#include "framestrip.h"
#include "harness.h"
#include "layerlist.h"

#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QToolButton>

class TimelineTests : public GuiTest {
    Q_OBJECT

    FrameRow *row() const { return window->findChild<FrameRow *>(); }
    LayerList *list() const { return window->findChild<LayerList *>(); }
    QToolButton *tool(const char *name) const { return list()->findChild<QToolButton *>(name); }

    // The row of the layer list that belongs to a layer (rows run top layer first).
    QWidget *layerRow(int layer) const
    {
        const QList<QWidget *> rows = list()->findChildren<QWidget *>("layerRow");
        return rows.size() == doc->layerCount() ? rows[rows.size() - 1 - layer] : nullptr;
    }
    QToolButton *toggle(int layer, const char *name) const { return layerRow(layer)->findChild<QToolButton *>(name); }

    QPushButton *button(const QString &text) const
    {
        for (QPushButton *b : window->findChild<FrameStrip *>()->findChildren<QPushButton *>())
            if (b->text() == text)
                return b;
        return nullptr;
    }

    // A thick level line across the page, straight into the current drawing as one undo step.
    void line(double y, const QColor &color = Qt::black)
    {
        Stroke s;
        s.path.moveTo(100, y);
        s.path.lineTo(700, y);
        s.color = color;
        s.width = 60;
        doc->checkpoint();
        doc->strokes().append(s);
        doc->commit();
    }

    // What a frame's picture in the row shows at a point on the page.
    QColor thumbPixel(int frame, QPointF pagePoint) const
    {
        const QImage image = row()->viewport()->grab().toImage();
        const double scale = 80 / doc->page.width();
        const QPointF at = QPointF(row()->cellRect(frame).topLeft()) + QPointF(3, 3) + pagePoint * scale;
        return image.pixelColor((at * image.devicePixelRatio()).toPoint());
    }

    void rowMouse(QEvent::Type type, QPoint at)
    {
        QWidget *view = row()->viewport();
        QMouseEvent e(type, at, view->mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                      type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view, &e);
    }

    // Presses a button in the question that is about to come up, and notes that it did.
    void answer(const QString &buttonText)
    {
        asked = false;
        QTimer::singleShot(100, this, [this, buttonText] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                return;
            asked = true;
            for (QAbstractButton *b : box->buttons()) {
                if (b->text() == buttonText) {
                    b->click();
                    return;
                }
            }
            box->reject();
        });
    }

    static bool said(const QSignalSpy &spy, const QString &what)
    {
        for (const QList<QVariant> &call : spy)
            if (call.first().toString() == what)
                return true;
        return false;
    }

    // Frame k of the test movies holds k + 1 shapes, so frames can be told apart after reordering.
    void makeFrames(int count)
    {
        for (int k = 0; k < count; ++k) {
            if (k > 0)
                canvas->addFrame(false);
            for (int i = 0; i <= k; ++i)
                line(60 + 90 * (i % 6));
        }
    }
    QVector<int> order() const
    {
        QVector<int> sizes;
        for (int k = 0; k < doc->frameCount(); ++k)
            sizes.append(doc->drawing(0, k).size() - 1);
        return sizes;
    }

    bool asked = false;

private slots:
    void layerButtonsAddDeleteAndReorder()
    {
        QSignalSpy spy(canvas, &Canvas::acted);
        tool("addLayer")->click();
        QCOMPARE(doc->layerCount(), 2);
        QCOMPARE(doc->currentLayer(), 1);
        QVERIFY(said(spy, "addlayer"));
        QVERIFY(layerRow(1));
        QCOMPARE(layerRow(1)->findChild<QLabel *>("layerName")->text(), QString("Layer 2"));
        QVERIFY(layerRow(1)->property("current").toBool());       // the current layer is highlighted
        QVERIFY(!layerRow(0)->property("current").toBool());
        canvas->undo();                                            // one step
        QCOMPARE(doc->layerCount(), 1);
        QVERIFY(!tool("layerUp")->isEnabled());
        QVERIFY(!tool("layerDown")->isEnabled());

        tool("addLayer")->click();
        tool("addLayer")->click();
        QCOMPARE(doc->layerCount(), 3);
        QTest::qWait(50);                                           // the new rows take their places
        // Clicking a row picks that layer.
        QTest::mouseClick(layerRow(0)->findChild<QLabel *>("layerName"), Qt::LeftButton);
        QCOMPARE(doc->currentLayer(), 0);
        QVERIFY(layerRow(0)->property("current").toBool());
        tool("layerUp")->click();
        QCOMPARE(doc->currentLayer(), 1);
        QCOMPARE(doc->layers()[1].name, QString("Layer 1"));
        tool("layerDown")->click();
        QCOMPARE(doc->layers()[0].name, QString("Layer 1"));
        canvas->undo();
        QCOMPARE(doc->layers()[1].name, QString("Layer 1"));

        tool("deleteLayer")->click();
        QCOMPARE(doc->layerCount(), 2);
        QVERIFY(layerRow(0));                                       // the rows follow
        canvas->undo();
        QCOMPARE(doc->layerCount(), 3);
        QCOMPARE(doc->layers()[1].name, QString("Layer 1"));
    }

    void eyeAndPadlock()
    {
        line(150, Qt::red);
        tool("addLayer")->click();
        line(450, Qt::blue);
        QCOMPARE(thumbPixel(0, {400, 150}), QColor(Qt::red));      // the picture shows every layer
        QCOMPARE(thumbPixel(0, {400, 450}), QColor(Qt::blue));
        QCOMPARE(thumbPixel(0, {400, 300}), QColor(Qt::white));

        QVERIFY(toggle(0, "eye")->isChecked());
        toggle(0, "eye")->click();
        QVERIFY(!doc->layers()[0].visible);
        QCOMPARE(thumbPixel(0, {400, 150}), QColor(Qt::white));    // hidden layers leave the picture
        QCOMPARE(thumbPixel(0, {400, 450}), QColor(Qt::blue));
        toggle(0, "eye")->click();
        QVERIFY(doc->layers()[0].visible);
        QCOMPARE(thumbPixel(0, {400, 150}), QColor(Qt::red));

        toggle(1, "lock")->click();
        QVERIFY(doc->layers()[1].locked);
        drag(canvas, {{100, 300}, {300, 300}});                     // locked: nothing is drawn
        QCOMPARE(doc->strokes().size(), 1);
        toggle(1, "lock")->click();
        QVERIFY(!doc->layers()[1].locked);

        doc->setPage(doc->page, Qt::yellow);                        // a new page colour reaches the pictures
        QCOMPARE(thumbPixel(0, {400, 300}), QColor(Qt::yellow));
    }

    void stillAsksOnlyWhenDrawingsWouldBeLost()
    {
        QSignalSpy spy(canvas, &Canvas::acted);
        QCOMPARE(toggle(0, "still")->toolTip(), QString("Stays the same on every frame: good for backgrounds"));
        line(150);
        canvas->addFrame(true);                                     // an exact copy: nothing to lose
        answer("Cancel");
        toggle(0, "still")->click();
        QTest::qWait(200);
        QVERIFY(!asked);
        QVERIFY(doc->layers()[0].still);
        QVERIFY(toggle(0, "still")->isChecked());
        QVERIFY(said(spy, "still"));
        canvas->undo();                                             // one step
        QVERIFY(!doc->layers()[0].still);
        QVERIFY(!toggle(0, "still")->isChecked());
        QCOMPARE(doc->layers()[0].frames.size(), 2);

        line(450);                                                  // now frame 2 differs from frame 1
        answer("Cancel");
        toggle(0, "still")->click();
        QVERIFY(asked);
        QVERIFY(!doc->layers()[0].still);
        QVERIFY(!toggle(0, "still")->isChecked());                  // the switch went back
        QCOMPARE(doc->drawing(0, 0).size(), 1);
        QCOMPARE(doc->drawing(0, 1).size(), 2);

        answer("Keep only this drawing");
        toggle(0, "still")->click();
        QVERIFY(asked);
        QVERIFY(doc->layers()[0].still);
        QCOMPARE(doc->drawing(0, 0).size(), 2);                     // the drawing that was showing
        canvas->undo();
        QVERIFY(!doc->layers()[0].still);
        QCOMPARE(doc->drawing(0, 0).size(), 1);
        QCOMPARE(doc->drawing(0, 1).size(), 2);

        canvas->goToFrame(0);
        doc->setLayerStill(0, true);
        QVERIFY(toggle(0, "still")->isChecked());
        answer("Cancel");
        toggle(0, "still")->click();                                // turning it off never loses anything
        QTest::qWait(200);
        QVERIFY(!asked);
        QVERIFY(!doc->layers()[0].still);
    }

    void doubleClickRenames()
    {
        auto *name = layerRow(0)->findChild<QLabel *>("layerName");
        auto *edit = layerRow(0)->findChild<QLineEdit *>();
        QVERIFY(edit->isHidden());
        QTest::mouseDClick(name, Qt::LeftButton);
        QVERIFY(!edit->isHidden());
        QVERIFY(name->isHidden());
        edit->setText("Sky");
        QTest::keyClick(edit, Qt::Key_Return);
        QCOMPARE(doc->layers()[0].name, QString("Sky"));
        QCOMPARE(name->text(), QString("Sky"));
        QVERIFY(edit->isHidden());
        QVERIFY(!name->isHidden());
        canvas->undo();                                             // one step
        QCOMPARE(doc->layers()[0].name, QString("Layer 1"));
        QVERIFY(!doc->canUndo());

        QTest::mouseDClick(name, Qt::LeftButton);                   // Esc leaves the name alone
        edit->setText("Oops");
        QTest::keyClick(edit, Qt::Key_Escape);
        QVERIFY(edit->isHidden());
        QCOMPARE(doc->layers()[0].name, QString("Layer 1"));
        QVERIFY(!doc->canUndo());

        tool("addLayer")->click();                                  // clicking another row keeps the new name
        QTest::qWait(50);                                           // the new row takes its place
        name = layerRow(0)->findChild<QLabel *>("layerName");
        edit = layerRow(0)->findChild<QLineEdit *>();
        QTest::mouseClick(name, Qt::LeftButton);                    // a real double-click starts with a click
        QTest::mouseDClick(name, Qt::LeftButton);
        QCOMPARE(doc->currentLayer(), 0);
        edit->setText("Sea");
        QTest::mouseClick(layerRow(1)->findChild<QLabel *>("layerName"), Qt::LeftButton);
        QCOMPARE(doc->layers()[0].name, QString("Sea"));
        QCOMPARE(doc->currentLayer(), 1);
        QVERIFY(edit->isHidden());

        // The layers changing under a name being typed puts the box away instead of renaming the wrong layer.
        QTest::mouseClick(layerRow(1)->findChild<QLabel *>("layerName"), Qt::LeftButton);
        QTest::mouseDClick(layerRow(1)->findChild<QLabel *>("layerName"), Qt::LeftButton);
        edit = layerRow(1)->findChild<QLineEdit *>();
        QVERIFY(!edit->isHidden());
        edit->setText("Lost");
        tool("deleteLayer")->click();
        QCOMPARE(doc->layerCount(), 1);
        QVERIFY(layerRow(0)->findChild<QLineEdit *>()->isHidden());
        QCOMPARE(doc->layers()[0].name, QString("Sea"));
    }

    void moveButtonsReorderFrames()
    {
        makeFrames(3);
        canvas->goToFrame(0);
        QVERIFY(!button("\u2190 Move")->isEnabled());
        QSignalSpy spy(canvas, &Canvas::acted);
        button("Move \u2192")->click();
        QCOMPARE(order(), (QVector<int>{1, 0, 2}));
        QCOMPARE(doc->current(), 1);                                // the frame being moved stays the current one
        QVERIFY(said(spy, "moveframe"));
        button("Move \u2192")->click();
        QCOMPARE(order(), (QVector<int>{1, 2, 0}));
        QVERIFY(!button("Move \u2192")->isEnabled());
        button("\u2190 Move")->click();
        QCOMPARE(order(), (QVector<int>{1, 0, 2}));
        canvas->undo();                                             // each move is one step
        QCOMPARE(order(), (QVector<int>{1, 2, 0}));
    }

    void draggingReordersFrames()
    {
        makeFrames(5);
        QSignalSpy spy(canvas, &Canvas::acted);
        const QPoint start = row()->cellRect(0).center();
        rowMouse(QEvent::MouseButtonPress, start);
        QCOMPARE(doc->current(), 0);                                // pressing a frame goes to it
        rowMouse(QEvent::MouseMove, start + QPoint(2, 0));
        rowMouse(QEvent::MouseButtonRelease, start + QPoint(2, 0));
        QCOMPARE(order(), (QVector<int>{0, 1, 2, 3, 4}));           // a plain click moves nothing
        QVERIFY(!said(spy, "moveframe"));

        const QPoint drop = row()->cellRect(2).center() + QPoint(20, 0);    // just past the middle of frame 3
        rowMouse(QEvent::MouseButtonPress, start);
        rowMouse(QEvent::MouseMove, start + QPoint(40, 0));
        rowMouse(QEvent::MouseMove, drop);
        shot("timeline-dragging");
        rowMouse(QEvent::MouseButtonRelease, drop);
        QCOMPARE(order(), (QVector<int>{1, 2, 0, 3, 4}));
        QCOMPARE(doc->current(), 2);
        QVERIFY(said(spy, "moveframe"));
        canvas->undo();                                             // one step
        QCOMPARE(order(), (QVector<int>{0, 1, 2, 3, 4}));

        const QPoint last = row()->cellRect(4).center();            // and backwards, to the very front
        rowMouse(QEvent::MouseButtonPress, last);
        rowMouse(QEvent::MouseMove, QPoint(row()->cellRect(0).left() + 5, last.y()));
        rowMouse(QEvent::MouseButtonRelease, QPoint(row()->cellRect(0).left() + 5, last.y()));
        QCOMPARE(order(), (QVector<int>{4, 0, 1, 2, 3}));
        QCOMPARE(doc->current(), 0);
    }

    void showForHoldsAFrame()
    {
        makeFrames(2);
        auto *hold = window->findChild<QSpinBox *>("hold");
        auto *length = window->findChild<QLabel *>("length");
        QCOMPARE(hold->maximum(), int(Document::MaxHold));
        QCOMPARE(hold->value(), 1);
        QCOMPARE(length->text(), QString("Lasts 0.2 seconds"));           // 2 ticks at 12 a second
        const QPoint corner = row()->cellRect(1).topLeft() + QPoint(3 + 76, 3 + 8);
        const auto badge = [&] { return row()->viewport()->grab().toImage().pixelColor(corner); };
        QVERIFY(badge() != QColor(38, 50, 66));

        QSignalSpy spy(canvas, &Canvas::acted);
        hold->setValue(11);
        QCOMPARE(doc->hold(1), 11);
        QCOMPARE(doc->hold(0), 1);
        QVERIFY(said(spy, "hold"));
        QCOMPARE(length->text(), QString("Lasts 1.0 seconds"));           // 12 ticks at 12 a second
        QCOMPARE(badge(), QColor(38, 50, 66));                      // the badge on the picture
        shot("timeline-hold");

        canvas->goToFrame(0);                                       // the control follows the current frame
        QCOMPARE(hold->value(), 1);
        canvas->goToFrame(1);
        QCOMPARE(hold->value(), 11);
        canvas->undo();                                             // one step
        QCOMPARE(doc->hold(1), 1);
        QCOMPARE(hold->value(), 1);
        QVERIFY(badge() != QColor(38, 50, 66));
        doc->setFps(24);
        QCOMPARE(length->text(), QString("Lasts 0.1 seconds"));
    }

    void showForBackToTheStartKeepsEarlierWork()
    {
        line(100);
        auto *hold = window->findChild<QSpinBox *>("hold");
        hold->setValue(2);
        hold->setValue(1);
        hold->setValue(2);
        hold->setValue(1);
        QCOMPARE(doc->strokes().size(), 1);
        canvas->undo();                                             // takes back the line itself
        QCOMPARE(doc->strokes().size(), 0);
    }

    void aDragNeverSurvivesANewDrawing()
    {
        line(300);
        canvas->setTool(Tool::Select);
        mouse(canvas, QEvent::MouseButtonPress, {400, 300});
        mouse(canvas, QEvent::MouseMove, {400, 380});
        QVERIFY(canvas->isDragging());
        QKeyEvent shortcut(QEvent::ShortcutOverride, Qt::Key_N, Qt::ControlModifier);
        shortcut.ignore();
        QApplication::sendEvent(canvas, &shortcut);
        QVERIFY(shortcut.isAccepted());                             // Ctrl+N does not fire mid-drag
        answer("Discard");                                          // however New is reached
        for (QAction *a : window->findChildren<QAction *>())
            if (a->shortcut() == QKeySequence(QKeySequence::New))
                a->trigger();
        QVERIFY(!canvas->isDragging());
        mouse(canvas, QEvent::MouseMove, {400, 420});
        mouse(canvas, QEvent::MouseButtonRelease, {400, 420});
        QCOMPARE(doc->strokes().size(), 0);
    }

    void bigMoviesStayQuick()
    {
        // The most frames there can be, of 1000 shapes each, like a long imported movie.
        Frame base;
        for (int i = 0; i < 1000; ++i) {
            Stroke s;
            s.path.moveTo(20 + (i % 40) * 19, 20 + (i / 40) * 22);
            s.path.cubicTo(s.path.currentPosition() + QPointF(6, -8), s.path.currentPosition() + QPointF(12, 8),
                           s.path.currentPosition() + QPointF(18, 0));
            s.color = QColor::fromHsv(i % 360, 200, 200);
            base.append(s);
        }
        QVector<Frame> frames(Document::MaxFrames - 1, base);
        for (int k = 0; k < frames.size(); ++k)
            frames[k][k % base.size()].width = 9 + k / base.size(); // every frame is a little different
        doc->adopt(frames, QSizeF(800, 600), Qt::white, 12);
        QTest::qWait(300);
        // On a slow or busy machine the pictures in view arrive a few at a time: let them all get there first.
        for (int seen = -1; seen != row()->picturesDrawn(); QTest::qWait(300))
            seen = row()->picturesDrawn();
        const int visible = row()->viewport()->width() / 90 + 2;
        const int atStart = row()->picturesDrawn();
        QVERIFY2(atStart <= visible, qPrintable(QString::number(atStart)));   // only the ones in view

        qint64 best = 1000;
        for (int round = 0; round < 5; ++round) {
            const int before = row()->picturesDrawn();
            QElapsedTimer clock;
            clock.start();
            line(100 + round * 80);                                 // one edit to the current frame...
            row()->viewport()->repaint();
            best = std::min(best, clock.elapsed());
            QCOMPARE(row()->picturesDrawn(), before + 1);           // ...redraws that one picture and no other
        }
        qInfo("one edit refreshed the timeline in %lld ms", best);
        QVERIFY2(best <= 30, qPrintable(QString("%1 ms").arg(best)));
        QCOMPARE(thumbPixel(0, {400, 100}), QColor(Qt::black));

        // A frame added near the start shifts the others along without redrawing them.
        canvas->goToFrame(2);
        QTest::qWait(100);
        const int beforeAdd = row()->picturesDrawn();
        canvas->addFrame(false);
        QCOMPARE(doc->frameCount(), int(Document::MaxFrames));
        line(300);
        QTest::qWait(100);
        const int added = row()->picturesDrawn() - beforeAdd;
        QVERIFY2(added <= 3, qPrintable(QString::number(added)));   // the new frame, blank and then drawn on
        QCOMPARE(thumbPixel(3, {400, 300}), QColor(Qt::black));
        QVERIFY(thumbPixel(4, {400, 300}) != QColor(Qt::black));    // its neighbour kept its own picture

        // Going far along the movie draws just the pictures that come into view.
        const int beforeFar = row()->picturesDrawn();
        canvas->goToFrame(300);
        QTest::qWait(300);
        QVERIFY(row()->cellRect(300).right() <= row()->viewport()->width());   // scrolled into view
        QVERIFY(row()->cellRect(300).left() >= 0);
        const int far = row()->picturesDrawn() - beforeFar;
        QVERIFY2(far <= visible, qPrintable(QString::number(far)));
        shot("timeline-longest");
    }

    void namesAreShownAsTyped()
    {
        const QString odd = "<b>S&k</b>";
        doc->renameLayer(0, odd);
        auto *name = layerRow(0)->findChild<QLabel *>("layerName");
        QCOMPARE(name->text(), odd);
        // Every character is drawn: read as formatting, the label would want less room than the letters need.
        QVERIFY(name->sizeHint().width() >= name->fontMetrics().horizontalAdvance(odd));
        QVERIFY(name->toolTip().startsWith("&lt;b&gt;S&amp;k&lt;/b&gt;<br>"));
        QVERIFY(name->toolTip().endsWith("Double-click to rename"));
    }

    void typedNameSurvivesAClickElsewhere()
    {
        auto *name = layerRow(0)->findChild<QLabel *>("layerName");
        auto *edit = layerRow(0)->findChild<QLineEdit *>();
        // Buttons that take no keyboard focus still finish the name before doing their own job.
        QTest::mouseDClick(name, Qt::LeftButton);
        edit->setText("Hills");
        QTest::mouseClick(edit, Qt::LeftButton);                    // a click inside the box is still typing
        QVERIFY(!edit->isHidden());
        QTest::mouseClick(button("New frame"), Qt::LeftButton);
        QCOMPARE(doc->layers()[0].name, QString("Hills"));
        QCOMPARE(doc->frameCount(), 2);
        QVERIFY(edit->isHidden());
        QCOMPARE(QApplication::focusWidget(), canvas);

        QTest::mouseDClick(name, Qt::LeftButton);
        edit->setText("Clouds");
        QTest::mouseClick(toggle(0, "eye"), Qt::LeftButton);
        QCOMPARE(doc->layers()[0].name, QString("Clouds"));
        QVERIFY(!doc->layers()[0].visible);
        QVERIFY(edit->isHidden());

        // When the drawing changes some other way the box is put away, and the keyboard goes back to the page
        // instead of to a button that Space would then press.
        QTest::mouseDClick(name, Qt::LeftButton);
        edit->setText("Dropped");
        QCOMPARE(QApplication::focusWidget(), edit);
        canvas->addFrame(false);
        QVERIFY(edit->isHidden());
        QCOMPARE(doc->layers()[0].name, QString("Clouds"));
        QCOMPARE(QApplication::focusWidget(), canvas);
    }

    void draggingPastTheEdgeScrollsAlong()
    {
        makeFrames(40);
        canvas->goToFrame(0);
        QTest::qWait(50);
        QScrollBar *bar = row()->horizontalScrollBar();
        QCOMPARE(bar->value(), 0);
        const int showing = row()->viewport()->width() / 90;
        const QPoint start = row()->cellRect(0).center();
        const QPoint edge(row()->viewport()->width() - 5, start.y());
        rowMouse(QEvent::MouseButtonPress, start);
        rowMouse(QEvent::MouseMove, start + QPoint(30, 0));
        rowMouse(QEvent::MouseMove, edge);
        QTRY_VERIFY(bar->value() > 400);                            // waiting at the end moves the row along
        rowMouse(QEvent::MouseButtonRelease, edge);
        QVERIFY2(doc->current() > showing, qPrintable(QString::number(doc->current())));
        QCOMPARE(order()[doc->current()], 0);                       // the first frame landed beyond what was showing
        const int there = bar->value();
        QTest::qWait(150);
        QCOMPARE(bar->value(), there);                              // and the row stops once the frame is dropped
    }

    void panelStaysCompact()
    {
        auto *strip = window->findChild<FrameStrip *>();
        window->resize(1180, 760);
        QTest::qWait(50);
        QVERIFY2(strip->height() <= 190, qPrintable(QString::number(strip->height())));
        line(150, Qt::red);
        shot("timeline-1-layer-1-frame");

        for (int i = 0; i < 2; ++i)
            tool("addLayer")->click();
        line(300, QColor(0, 150, 150));
        for (int i = 0; i < 4; ++i) {
            canvas->addFrame(true);
            line(380 + i * 40, Qt::blue);
        }
        doc->setHold(2, 3);
        doc->setLayerLocked(0, true);
        doc->setLayerVisible(1, false);
        QVERIFY2(strip->height() <= 190, qPrintable(QString::number(strip->height())));
        shot("timeline-3-layers-5-frames");

        for (int i = 0; i < 9; ++i)
            tool("addLayer")->click();
        doc->renameLayer(11, "A very long name for a layer that will not fit in the row");
        for (int i = 0; i < 55; ++i)
            canvas->addFrame(i % 2 == 0);
        doc->setHold(59, 24);
        QCOMPARE(doc->layerCount(), 12);
        QCOMPARE(doc->frameCount(), 60);
        QTest::qWait(100);
        QVERIFY2(strip->height() <= 190, qPrintable(QString::number(strip->height())));
        QCOMPARE(list()->width(), 214);                             // long names do not stretch the list
        // The current layer and frame are scrolled into view.
        QVERIFY(!layerRow(11)->visibleRegion().isEmpty());
        QVERIFY(row()->cellRect(59).right() <= row()->viewport()->width());
        shot("timeline-12-layers-60-frames");

        QWheelEvent wheel(QPointF(50, 30), row()->viewport()->mapToGlobal(QPointF(50, 30)), QPoint(), QPoint(0, 240),
                          Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(row()->viewport(), &wheel);        // the mouse wheel moves along the row
        QVERIFY(row()->cellRect(59).left() > row()->viewport()->width());
        canvas->goToFrame(58);
        canvas->goToFrame(59);

        qInfo() << "DBG" << window->minimumSizeHint() << window->width(); for (QWidget *w : window->findChildren<QWidget *>()) if (w->minimumSizeHint().width() > 300 || w->minimumWidth() > 300) qInfo() << "DBG" << w->metaObject()->className() << w->objectName() << w->minimumSizeHint().width() << w->minimumWidth() << w->isVisible() << w->parentWidget()->metaObject()->className();
        window->resize(1000, 760);
        QTest::qWait(100);
        QCOMPARE(window->width(), 1000);                            // nothing forces the window wider
        QVERIFY(row()->cellRect(59).right() <= row()->viewport()->width());   // still on the current frame
        QVERIFY2(strip->height() <= 190, qPrintable(QString::number(strip->height())));
        QVERIFY(button("Move \u2192")->visibleRegion().boundingRect().width() == button("Move \u2192")->width());
        shot("timeline-1000-wide");
    }
};

DRIFT_TEST(TimelineTests)
#include "test_timeline.moc"
