// Words on the page.
#include "harness.h"
#include "textshape.h"

#include "selection.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QDialog>
#include <QFontComboBox>
#include <QPushButton>
#include <QSpinBox>
#include <QPlainTextEdit>
#include <QTemporaryDir>
#include <QTimer>

class TextTests : public GuiTest {
    Q_OBJECT
    // Clicks the page and, once the box for typing is up, lets `fill` work in it. Says whether it came up.
    template <typename Fill> bool typeAt(QPointF at, Fill fill)
    {
        bool seen = false;
        QTimer::singleShot(300, this, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                seen = true;
                fill(dialog);
            }
        });
        click(canvas, at);
        return seen;
    }
    static QString typed(QDialog *d) { return d->findChild<QPlainTextEdit *>()->toPlainText(); }
    static void type(QDialog *d, const QString &text) { d->findChild<QPlainTextEdit *>()->setPlainText(text); }
    static QSpinBox *sizeBox(QDialog *d) { return d->findChild<QSpinBox *>(); }
    void addWords(QPointF at, const QString &text)
    {
        canvas->setTool(Tool::Text);
        QVERIFY(typeAt(at, [&](QDialog *d) {
            type(d, text);
            sizeBox(d)->setValue(80);
            d->accept();
        }));
    }
    void saveAndReload()
    {
        QTemporaryDir dir;
        QString error;
        QVERIFY(doc->save(dir.filePath("w.drift"), &error));
        QVERIFY2(doc->load(dir.filePath("w.drift"), &error), qPrintable(error));
    }

private slots:
    void clickingWordsOpensThemAsTheyWere()
    {
        canvas->settings.fillColor = QColor(200, 30, 30);
        addWords({100, 100}, "Hello");
        QVERIFY(doc->strokes()[0].words);
        const Stroke before = doc->strokes()[0];
        canvas->settings.fillColor = Qt::blue;                  // must not leak into words already there
        const QPointF on = before.path.boundingRect().center();

        QVERIFY(typeAt(on, [&](QDialog *d) {
            QCOMPARE(d->windowTitle(), QString("Change words"));
            QCOMPARE(typed(d), QString("Hello"));
            QCOMPARE(sizeBox(d)->value(), 80);
            QCOMPARE(d->findChild<QFontComboBox *>()->currentFont().family(), before.words->family);
            if (qEnvironmentVariableIsSet("DRIFTLINE_SHOTS"))
                d->grab().save(qEnvironmentVariable("DRIFTLINE_SHOTS") + "/words-dialog.png");
            d->accept();
        }));
        QVERIFY(sameStroke(doc->strokes()[0], before));
        canvas->undo();
        QVERIFY2(doc->strokes().isEmpty(), "saving unchanged words is not an undo step");
        canvas->redo();

        QVERIFY(typeAt(on, [&](QDialog *d) {
            type(d, "Goodbye now");
            sizeBox(d)->setValue(120);
            d->findChild<QCheckBox *>()->setChecked(true);      // bold
            QTimer::singleShot(100, d, [] {
                if (auto *colors = qobject_cast<QColorDialog *>(QApplication::activeModalWidget())) {
                    colors->setCurrentColor(QColor(10, 120, 40));
                    colors->accept();
                }
            });
            d->findChild<QPushButton *>("wordsColor")->click();
            d->accept();
        }));
        QCOMPARE(doc->strokes().size(), 1);
        const Stroke after = doc->strokes()[0];
        QCOMPARE(after.words->text, QString("Goodbye now"));
        QCOMPARE(after.words->size, 120.0);
        QVERIFY(after.words->bold);
        QCOMPARE(after.color, QColor(10, 120, 40));
        QCOMPARE(after.words->place, before.words->place);
        QVERIFY(after.path.boundingRect().width() > before.path.boundingRect().width() * 2);
        canvas->undo();
        QVERIFY(sameStroke(doc->strokes()[0], before));
    }

    void movedAndStretchedWordsCanStillBeRetyped()
    {
        addWords({100, 100}, "Hi");
        canvas->setTool(Tool::Select);
        // Dragging by the edge of a letter carries the word; it does not bend the letter.
        const QPointF edge = doc->strokes()[0].path.pointAtPercent(0);
        drag(canvas, {edge, edge + QPointF(30, 20), edge + QPointF(60, 40)});
        QVERIFY(doc->strokes()[0].words);
        QVERIFY(qAbs(doc->strokes()[0].words->place.dx() - 160) < 1);
        const QRectF moved = doc->strokes()[0].path.boundingRect();
        doc->checkpoint();
        doc->strokes() = sel::scaled(doc->strokes(), {0}, moved.topLeft(), 2, 2);
        doc->commit();
        const QRectF big = doc->strokes()[0].path.boundingRect();
        saveAndReload();

        canvas->setTool(Tool::Text);
        QVERIFY(typeAt(big.center(), [&](QDialog *d) {
            QCOMPARE(typed(d), QString("Hi"));
            QCOMPARE(sizeBox(d)->value(), 160);                 // as tall as it now is on the page
            type(d, "Ho");
            d->accept();
        }));
        QCOMPARE(doc->strokes().size(), 1);
        QCOMPARE(doc->strokes()[0].words->text, QString("Ho"));
        const QRectF now = doc->strokes()[0].path.boundingRect();
        QVERIFY(qAbs(now.left() - big.left()) < 3);
        QVERIFY(qAbs(now.height() - big.height()) < 6);
        mouse(canvas, QEvent::MouseMove, now.center(), Qt::NoButton);
        shot("words-hover");

        saveAndReload();
        QCOMPARE(doc->strokes()[0].words->text, QString("Ho"));
        QVERIFY(typeAt(now.center(), [&](QDialog *d) {
            QCOMPARE(typed(d), QString("Ho"));
            d->reject();
        }));
    }

    void emptyPageStillAddsNewWords()
    {
        addWords({100, 100}, "One");
        QVERIFY(typeAt({100, 400}, [&](QDialog *d) {
            QCOMPARE(d->windowTitle(), QString("Add words"));
            QCOMPARE(typed(d), QString());
            QCOMPARE(sizeBox(d)->value(), 80);                  // remembered
            type(d, "Two");
            d->accept();
        }));
        QCOMPARE(doc->strokes().size(), 2);
    }

    void aChangeWhilePressedOpensNothing()
    {
        addWords({100, 100}, "One");
        doc->addFrame(false);
        addWords({100, 100}, "Two");
        const QPointF on = doc->strokes()[0].path.boundingRect().center();
        mouse(canvas, QEvent::MouseButtonPress, on, Qt::LeftButton);
        doc->setCurrent(0);                      // the same number now means other words
        bool seen = false;
        QTimer::singleShot(100, this, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                seen = true;
                dialog->reject();
            }
        });
        mouse(canvas, QEvent::MouseButtonRelease, on, Qt::LeftButton);
        QTest::qWait(200);
        QVERIFY(!seen);
    }

    void lettersWithNoShapeAreExplained()
    {
        QStringList notices;
        connect(canvas, &Canvas::notice, this, [&](const QString &n) { notices << n; });
        canvas->setTool(Tool::Text);
        QVERIFY(typeAt({100, 100}, [&](QDialog *d) {
            type(d, QString(QChar(0x200B)));     // a space with no width: nothing to see
            d->accept();
        }));
        QVERIFY(doc->strokes().isEmpty());
        QCOMPARE(notices.size(), 1);
    }

    // A file may claim words stretched millions of times over.
    void wildStretchFromAFileIsHandled()
    {
        addWords({100, 100}, "Hi");
        doc->checkpoint();
        EditableText w = *doc->strokes()[0].words;
        w.size = 10000;
        w.place = QTransform(1e7, 0, 0, 1e7, 100, 100);
        doc->strokes()[0].words = QSharedPointer<const EditableText>::create(w);
        doc->commit();
        saveAndReload();
        const Stroke before = doc->strokes()[0];
        canvas->setTool(Tool::Text);
        QVERIFY(typeAt(before.path.boundingRect().center(), [&](QDialog *d) {
            QCOMPARE(sizeBox(d)->value(), 20000);
            d->accept();
        }));
        QVERIFY(sameStroke(doc->strokes()[0], before));
    }

    void nothingIsOfferedThatSavingWouldCut()
    {
        canvas->setTool(Tool::Text);
        QVERIFY(typeAt({100, 100}, [&](QDialog *d) {
            QPushButton *done = nullptr;
            for (QPushButton *b : d->findChildren<QPushButton *>())
                if (b->text() == "Add to page")
                    done = b;
            QVERIFY(done);
            type(d, QString(4001, 'a'));
            QVERIFY(!done->isEnabled());
            if (qEnvironmentVariableIsSet("DRIFTLINE_SHOTS"))
                d->grab().save(qEnvironmentVariable("DRIFTLINE_SHOTS") + "/words-too-long.png");
            type(d, QString(4000, 'a'));
            QVERIFY(done->isEnabled());
            QCOMPARE(sizeBox(d)->maximum(), 10000);
            d->reject();
        }));

        // Words shrunk to half can only grow to half of the tallest size kept.
        addWords({100, 100}, "Hi");
        const QPointF corner = doc->strokes()[0].path.boundingRect().topLeft();
        doc->checkpoint();
        doc->strokes() = sel::scaled(doc->strokes(), {0}, corner, 0.5, 0.5);
        doc->commit();
        canvas->setTool(Tool::Text);
        QVERIFY(typeAt(doc->strokes()[0].path.boundingRect().center(), [&](QDialog *d) {
            QCOMPARE(sizeBox(d)->maximum(), 5000);
            d->reject();
        }));
    }

    void wordsBecomeShapes()
    {
        const Stroke one = textShape("Hi", QFont(), 100, {50, 60}, Qt::red);
        QVERIFY(one.fill);
        QVERIFY(!one.path.isEmpty());
        const QRectF box = one.path.boundingRect();
        QVERIFY2(box.top() >= 60 && box.bottom() <= 60 + 130, "the lettering starts at the point given");
        QVERIFY(box.left() >= 50 - 15 && box.left() < 50 + 40);
        QVERIFY(box.height() > 40 && box.height() < 130);

        const Stroke twice = textShape("Hi", QFont(), 200, {50, 60}, Qt::red);
        QVERIFY(qAbs(twice.path.boundingRect().height() / box.height() - 2) < 0.05);   // size scales exactly
        const Stroke lines = textShape("Hi\nHi", QFont(), 100, {50, 60}, Qt::red);
        QVERIFY(lines.path.boundingRect().height() > box.height() * 1.8);
        QVERIFY(textShape("  \n ", QFont(), 100, {0, 0}, Qt::red).path.isEmpty());
    }

    void typingAddsOneUndoableShape()
    {
        canvas->setTool(Tool::Text);
        canvas->settings.fillColor = QColor(200, 30, 30);
        // The box for typing is a dialog: fill it in and press its button once it is up.
        QTimer::singleShot(300, this, [] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            dialog->findChild<QPlainTextEdit *>()->setPlainText("Hello");
            dialog->accept();
        });
        click(canvas, {100, 100});
        QCOMPARE(doc->strokes().size(), 1);
        const Stroke &shape = doc->strokes()[0];
        QVERIFY(shape.fill);
        QCOMPARE(shape.color, QColor(200, 30, 30));
        QVERIFY(shape.path.boundingRect().left() >= 90 && shape.path.boundingRect().top() >= 100);
        shot("words");

        QTemporaryDir dir;
        QString error;
        QVERIFY(doc->save(dir.filePath("w.drift"), &error));
        Document again;
        QVERIFY2(again.load(dir.filePath("w.drift"), &error), qPrintable(error));
        QCOMPARE(again.strokes()[0].path.fillRule(), Qt::WindingFill);      // letters keep their holes right
        QCOMPARE(again.strokes()[0].path.elementCount(), shape.path.elementCount());

        canvas->undo();
        QVERIFY(doc->strokes().isEmpty());

        QTimer::singleShot(300, this, [] {                                  // cancelling adds nothing
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
                dialog->reject();
        });
        click(canvas, {100, 100});
        QVERIFY(doc->strokes().isEmpty());
        QVERIFY(!doc->canUndo());                                           // and no empty undo step
    }
};

DRIFT_TEST(TextTests)
#include "test_text.moc"
