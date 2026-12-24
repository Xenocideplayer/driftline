// The symbol library: making, placing, editing, renaming, breaking apart and deleting, through the real
// panel, page and editing window.
#include "harness.h"
#include "selection.h"
#include "symbolpanel.h"

#include <QDockWidget>
#include <QElapsedTimer>
#include <QListWidget>
#include <QMimeData>
#include <QPushButton>
#include <QSignalSpy>

namespace {

Stroke square(const QRectF &box, const QColor &color)
{
    Stroke s;
    s.path.addRect(box);
    s.fill = true;
    s.color = color;
    return s;
}

const QColor Red(220, 40, 40), Blue(30, 60, 220);

} // namespace

class SymbolTests : public GuiTest {
    Q_OBJECT
private:
    SymbolPanel *panel() const { return window->findChild<SymbolPanel *>(); }
    QListWidget *list() const { return panel()->findChild<QListWidget *>("symbolList"); }
    void press(const QString &name)
    {
        auto *b = panel()->findChild<QPushButton *>(name);
        QVERIFY(b);
        QVERIFY(b->isEnabled());
        b->click();
    }
    // A red square, picked with the Select tool.
    void drawAndPick(const QRectF &box = QRectF(100, 100, 100, 100))
    {
        doc->checkpoint();
        doc->strokes().append(square(box, Red));
        doc->commit();
        window->selectTool(Tool::Select);
        click(canvas, box.center());
        QCOMPARE(sel::selection(canvas).size(), 1);
    }
    // Types into the name box that is open in the list; finishing is queued by Qt, so give it a moment.
    void rename(const QString &name)
    {
        auto *edit = list()->findChild<QLineEdit *>();
        QVERIFY(edit);
        edit->setText(name);
        QTest::keyClick(edit, Qt::Key_Return);
        QTest::qWait(20);
    }
    int makeSymbol()
    {
        drawAndPick();
        press("symbolMake");
        // the name is ready to be typed
        rename("Box");
        return doc->symbols().isEmpty() ? 0 : doc->symbols().first().id;
    }
    QPointF middleOf(int shape) const { return std::as_const(*doc).strokes()[shape].path.boundingRect().center(); }

private slots:
    void menuShowsTheLibrary()
    {
        QVERIFY(panel());
        QVERIFY(!panel()->isVisible());
        panel()->toggleViewAction()->trigger();
        QVERIFY(panel()->isVisible());
        shot("symbols-empty");
    }

    void makingNeedsSomethingPicked()
    {
        QSignalSpy notices(canvas, &Canvas::notice);
        panel()->makeFromPicked();
        QCOMPARE(notices.size(), 1);
        QVERIFY(doc->symbols().isEmpty());
    }

    void makeNamesAndKeepsTheCopyPicked()
    {
        QVERIFY(makeSymbol());
        QCOMPARE(doc->symbols().size(), 1);
        QCOMPARE(doc->symbols().first().name, QString("Box"));
        QCOMPARE(list()->count(), 1);
        QCOMPARE(list()->item(0)->text(), QString("Box"));
        QCOMPARE(std::as_const(*doc).strokes().size(), 1);
        QVERIFY(std::as_const(*doc).strokes()[0].isInstance());
        QCOMPARE(sel::selection(canvas), QVector<int>{0});
        QCOMPARE(pixelAt({150, 150}), Red);
        QVERIFY(panel()->isVisible());
        canvas->undo();                  // the name
        canvas->undo();                  // the symbol
        QVERIFY(doc->symbols().isEmpty());
        QCOMPARE(list()->count(), 0);
        QVERIFY(!std::as_const(*doc).strokes()[0].isInstance());
    }

    void emptyNameIsRefused()
    {
        QVERIFY(makeSymbol());
        list()->item(0)->setText("   ");
        QCOMPARE(list()->item(0)->text(), QString("Box"));
        press("symbolRename");
        rename("Crate");
        QCOMPARE(sel::selection(canvas), QVector<int>{0});     // renaming leaves it picked
        QCOMPARE(doc->symbols().first().name, QString("Crate"));
    }

    void placingWhileNamingKeepsTheNameAndTheCopyPicked()
    {
        drawAndPick();
        press("symbolMake");
        auto *edit = list()->findChild<QLineEdit *>();
        QVERIFY(edit);
        edit->setText("Half typed");
        press("symbolPlace");
        QTest::qWait(20);
        QCOMPARE(doc->symbols().first().name, QString("Half typed"));
        QCOMPARE(sel::selection(canvas), QVector<int>{1});
    }

    void placedManyTimesAndDropped()
    {
        const int id = makeSymbol();
        press("symbolPlace");
        press("symbolPlace");
        QCOMPARE(std::as_const(*doc).strokes().size(), 3);
        QVERIFY(middleOf(1) != middleOf(2));        // never hidden under each other
        QCOMPARE(sel::selection(canvas), QVector<int>{2});

        QMimeData data;
        data.setData("application/x-driftline-symbol", QByteArray::number(id));
        const QPointF at = canvas->toScreen({600, 450});
        QDragEnterEvent enter(at.toPoint(), Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(canvas, &enter);
        QVERIFY(enter.isAccepted());
        QDropEvent drop(at, Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(canvas, &drop);
        QCOMPARE(std::as_const(*doc).strokes().size(), 4);
        QVERIFY((middleOf(3) - QPointF(600, 450)).manhattanLength() < 1);
        QCOMPARE(pixelAt({600, 450}), Red);
    }

    void copiesMoveButDoNotBend()
    {
        QVERIFY(makeSymbol());
        window->selectTool(Tool::Pencil);
        window->selectTool(Tool::Select);
        drag(canvas, {{100, 150}, {130, 150}, {160, 150}});     // taken by its edge
        const Stroke &s = std::as_const(*doc).strokes()[0];
        QVERIFY(s.isInstance());
        QCOMPARE(s.path.boundingRect().size(), QSizeF(100, 100));
        QVERIFY(qAbs(s.path.boundingRect().left() - 160) < 1);
    }

    void editingChangesEveryCopy()
    {
        const int id = makeSymbol();
        panel()->place(id, {500, 300});
        QCOMPARE(pixelAt({500, 300}), Red);
        bool edited = false;
        QTimer::singleShot(0, this, [this, &edited] {
            auto *editor = window->findChild<SymbolEditor *>();
            QVERIFY(editor);
            Canvas *page = editor->canvas();
            QTest::qWait(100);
            const QPointF middle(editor->document()->page.width() / 2, editor->document()->page.height() / 2);
            QCOMPARE(editor->document()->strokes().size(), 1);
            // Paint it blue, then carry on: pick the square and give it the colour.
            page->setTool(Tool::Select);
            click(page, middle);
            page->setFillColor(Blue);
            QCOMPARE(editor->document()->strokes()[0].color, Blue);
            if (!shots.isEmpty())
                editor->grab().save(shots + "/symbols-editor.png");
            edited = true;
            editor->findChild<QPushButton *>("editorDone")->click();
            if (editor->isVisible())
                editor->done(0);
        });
        press("symbolEdit");
        QVERIFY(edited);
        QCOMPARE(doc->symbol(id)->shapes[0].color, Blue);
        QCOMPARE(pixelAt({150, 150}), Blue);
        QCOMPARE(pixelAt({500, 300}), Blue);
        // Nothing moved by being edited.
        QVERIFY((middleOf(0) - QPointF(150, 150)).manhattanLength() < 1e-6);
        shot("symbols-library");
        canvas->undo();
        QCOMPARE(pixelAt({500, 300}), Red);
    }

    void doubleClickOpensTheSymbolAndCancelKeepsIt()
    {
        const int id = makeSymbol();
        bool opened = false;
        QTimer::singleShot(50, this, [this, &opened] {
            auto *editor = window->findChild<SymbolEditor *>();
            QVERIFY(editor);
            opened = true;
            // Esc must not close it.
            QTest::keyClick(editor, Qt::Key_Escape);
            QVERIFY(editor->isVisible());
            editor->findChild<QPushButton *>("editorCancel")->click();
        });
        click(canvas, {150, 150});
        mouse(canvas, QEvent::MouseButtonDblClick, {150, 150});
        mouse(canvas, QEvent::MouseButtonRelease, {150, 150});
        QTRY_VERIFY(opened);
        QCOMPARE(doc->symbol(id)->shapes[0].color, Red);
    }

    void breakApartAndDelete()
    {
        const int id = makeSymbol();
        panel()->place(id, {500, 300});
        press("symbolBreak");                       // the new copy is the picked one
        QVERIFY(std::as_const(*doc).strokes()[0].isInstance());
        QVERIFY(!std::as_const(*doc).strokes()[1].isInstance());
        QCOMPARE(sel::selection(canvas), QVector<int>{1});
        QCOMPARE(pixelAt({500, 300}), Red);
        canvas->undo();
        QVERIFY(std::as_const(*doc).strokes()[1].isInstance());

        list()->setCurrentRow(0);
        press("symbolDelete");
        QVERIFY(doc->symbols().isEmpty());
        QCOMPARE(list()->count(), 0);
        QVERIFY(!std::as_const(*doc).strokes()[0].isInstance());
        QVERIFY(!std::as_const(*doc).strokes()[1].isInstance());
        QCOMPARE(pixelAt({500, 300}), Red);
        QVERIFY(!panel()->findChild<QPushButton *>("symbolPlace")->isEnabled());
    }

    void newNamesNeverRepeatOneInUse()
    {
        const Frame shapes{square({0, 0, 10, 10}, Red)};
        const int first = doc->addSymbol(QString(), shapes);
        QVERIFY(doc->addSymbol(QString(), shapes));
        QVERIFY(doc->removeSymbol(first));
        QVERIFY(doc->addSymbol(QString(), shapes));
        QCOMPARE(doc->symbols()[0].name, QString("Symbol 2"));
        QCOMPARE(doc->symbols()[1].name, QString("Symbol 3"));
    }

    // A file can hold a great many copies; checking them must not take longer for each one than the last.
    void aFileFullOfCopiesOpensQuickly()
    {
        auto copyOf = [](int id) {
            Stroke s = square({0, 0, 10, 10}, Red);
            s.use = QSharedPointer<const SymbolUse>::create(SymbolUse{id, QTransform()});
            return s;
        };
        Symbol big{1, "Big", Frame(30000, square({0, 0, 10, 10}, Red))};
        Symbol many{2, "Many", Frame(30000, copyOf(1))};
        many.shapes.append(copyOf(2));      // itself
        many.shapes.append(copyOf(99));     // nothing
        QElapsedTimer clock;
        clock.start();
        Document other;
        other.adopt({Layer()}, {1}, {800, 600}, Qt::white, 12, {big, many});
        QVERIFY2(clock.elapsed() < 3000, qPrintable(QString::number(clock.elapsed())));
        QCOMPARE(other.symbols().size(), 2);
        QCOMPARE(other.symbols()[1].shapes.size(), 30000);
    }

    void circlesAndTooDeepChainsAreCut()
    {
        auto copyOf = [](int id) {
            Stroke s = square({0, 0, 10, 10}, Red);
            s.use = QSharedPointer<const SymbolUse>::create(SymbolUse{id, QTransform()});
            return s;
        };
        QVector<Symbol> chain;
        for (int i = 1; i <= 40; ++i)
            chain.append(Symbol{i, "s", {copyOf(i % 40 + 1)}});      // 40 symbols in one big circle
        Document other;
        other.adopt({Layer()}, {1}, {800, 600}, Qt::white, 12, chain);
        QCOMPARE(other.symbols().size(), 40);
        // What is left can all be used: no symbol is too deep to be put inside the library's limits.
        for (const Symbol &s : other.symbols())
            QVERIFY(s.shapes.isEmpty() || other.setSymbolShapes(s.id, s.shapes));
    }

    void rubbingPartOfACopySaysWhyNothingHappens()
    {
        QVERIFY(makeSymbol());
        window->selectTool(Tool::Eraser);
        canvas->settings.eraseWhole = false;
        QSignalSpy notices(canvas, &Canvas::notice);
        drag(canvas, {{80, 150}, {130, 150}, {170, 150}});
        QCOMPARE(notices.size(), 1);
        QVERIFY(std::as_const(*doc).strokes()[0].isInstance());
    }

    void oldClipboardCopyIsNotPastedAsNothing()
    {
        QVERIFY(makeSymbol());
        QVERIFY(canvas->command("copy"));
        list()->setCurrentRow(0);
        press("symbolDelete");
        // The copy carries its symbol with it, so what comes back shows something.
        QVERIFY(canvas->command("paste"));
        QCOMPARE(std::as_const(*doc).strokes().size(), 2);
        const Stroke &pasted = std::as_const(*doc).strokes()[1];
        QVERIFY(pasted.isInstance());
        QVERIFY(doc->symbol(pasted.use->symbol));
    }
};

DRIFT_TEST(SymbolTests)
#include "test_symbols.moc"
