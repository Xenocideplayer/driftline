// Where the keys go: after using the panels and dialogs, shortcuts still do what they say.
#include "harness.h"
#include "selection.h"
#include "symbolpanel.h"

#include <QDockWidget>
#include <QSignalSpy>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>

class KeyboardTests : public GuiTest {
    Q_OBJECT
private:
    SymbolPanel *panel() const { return window->findChild<SymbolPanel *>(); }
    QListWidget *list() const { return panel()->findChild<QListWidget *>("symbolList"); }
    void drawAndPick()
    {
        Stroke s;
        s.path.addRect(100, 100, 100, 100);
        s.fill = true;
        s.color = Qt::red;
        doc->checkpoint();
        doc->strokes().append(s);
        doc->commit();
        window->selectTool(Tool::Select);
        click(canvas, {150, 150});
        QCOMPARE(sel::selection(canvas).size(), 1);
    }
    double left() const { return std::as_const(*doc).strokes()[0].path.boundingRect().left(); }
    // Keys go where a person's would: to whatever has the focus.
    static void type(Qt::Key key)
    {
        QVERIFY(QApplication::focusWidget());
        QTest::keyClick(QApplication::focusWidget()->window()->windowHandle(), key);
        QTest::qWait(20);
    }
    void makeSymbol()
    {
        drawAndPick();
        type(Qt::Key_F8);
        auto *edit = list()->findChild<QLineEdit *>();
        QVERIFY(edit);
        QTRY_COMPARE(QApplication::focusWidget(), static_cast<QWidget *>(edit));
        type(Qt::Key_Return);
    }

private slots:
    void arrowsNudgeTheCopyOnceItsNameIsTyped()
    {
        doc->addFrame(false);
        doc->setCurrent(0);
        makeSymbol();
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget *>(canvas));
        const double before = left();
        type(Qt::Key_Right);
        QCOMPARE(doc->current(), 0);
        QVERIFY(left() > before);
    }

    void deleteInTheLibraryDeletesTheSymbolNotThePickedShapes()
    {
        makeSymbol();
        list()->setFocus();
        list()->setCurrentRow(0);
        type(Qt::Key_Delete);
        QVERIFY(doc->symbols().isEmpty());
        QCOMPARE(std::as_const(*doc).strokes().size(), 1);
    }

    void theFillPanelLeavesTheKeysWithThePage()
    {
        auto *dock = window->findChild<QDockWidget *>("fillDock");
        QVERIFY(dock);
        QVERIFY(!(dock->widget()->focusPolicy() & Qt::ClickFocus));
    }

    void theShortcutListNamesEveryMenuKey()
    {
        QString shown;
        QTimer::singleShot(0, this, [&shown] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            QVERIFY(box);
            shown = box->text();
            box->accept();
        });
        for (QAction *top : window->menuBar()->actions())
            for (QAction *a : top->menu()->actions())
                if (a->text() == "&Shortcuts")
                    a->trigger();
        QVERIFY(!shown.isEmpty());
        for (const char *key : {"F8", "Ctrl+B", "Ctrl+L", "Ctrl+X", "Ctrl+A", "Ctrl+0", "Ctrl+1", "Ctrl+="})
            QVERIFY2(shown.contains(key), key);
    }

    void zoomKeysWorkWhileEditingASymbol()
    {
        makeSymbol();
        bool tried = false;
        QTimer::singleShot(0, this, [this, &tried] {
            auto *editor = window->findChild<SymbolEditor *>();
            QVERIFY(editor);
            editor->activateWindow();
            QVERIFY(QTest::qWaitForWindowActive(editor));
            editor->canvas()->setFocus();
            QSignalSpy zooms(editor->canvas(), &Canvas::zoomChanged);
            QTest::keyClick(editor->windowHandle(), Qt::Key_1, Qt::ControlModifier);
            tried = zooms.size() > 0;
            editor->done(0);
        });
        panel()->findChild<QPushButton *>("symbolEdit")->click();
        QVERIFY(tried);
    }
};

DRIFT_TEST(KeyboardTests)
#include "test_keyboard.moc"
