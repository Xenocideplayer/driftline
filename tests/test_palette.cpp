// The colour button and its pop-up, driven with simulated clicks and keys.
#include "harness.h"
#include "palette.h"

#include <QColorDialog>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QToolBar>

class PaletteTests : public QObject {
    Q_OBJECT
    using Cells = QVector<ColorPopup::Cell>;

    static ColorPopup *open(ColorButton &button)
    {
        button.click();
        return shown(button);
    }

    // A closed pop-up lingers until the event loop deletes it, so only a visible one counts.
    static ColorPopup *shown(const ColorButton &button)
    {
        const auto popups = button.findChildren<ColorPopup *>();
        for (ColorPopup *popup : popups)
            if (popup->isVisible())
                return popup;
        return nullptr;
    }

    static int find(const ColorPopup *popup, ColorPopup::Kind kind, const QColor &color = QColor(), int from = 0)
    {
        const Cells &cells = popup->cells();
        for (int i = from; i < cells.size(); ++i)
            if (cells[i].kind == kind && (kind != ColorPopup::Swatch || cells[i].color == color))
                return i;
        return -1;
    }

    static void clickCell(ColorPopup *popup, int cell)
    {
        QVERIFY(cell >= 0);
        QTest::mouseClick(popup, Qt::LeftButton, {}, popup->cells()[cell].rect.center());
    }

    static void hover(ColorPopup *popup, QPoint at)
    {
        QMouseEvent move(QEvent::MouseMove, at, popup->mapToGlobal(at), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(popup, &move);
    }

    // Answers the "More colours..." dialog once it is up.
    static void answerDialog(const QColor &color, bool accept)
    {
        QTimer::singleShot(200, qApp, [color, accept] {
            auto *dialog = qobject_cast<QColorDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            QVERIFY(dialog->testOption(QColorDialog::ShowAlphaChannel));
            dialog->setCurrentColor(color);
            accept ? dialog->accept() : dialog->reject();
        });
    }

    // A grabbed picture has more dots than the widget has points on a scaled-up display.
    static QColor pixel(const QImage &image, QPoint at) { return image.pixelColor(at * image.devicePixelRatio()); }

    void save(QWidget *widget, const QString &name)
    {
        if (!shots.isEmpty())
            widget->grab().save(shots + "/" + name + ".png");
    }

    QString shots;
    const QColor red{"#e8483f"}, sky{"#2f9be8"}, ink{"#1e222a"};

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("DriftlineTests");
        QCoreApplication::setApplicationName("DriftlineTests");
        shots = qEnvironmentVariable("DRIFTLINE_SHOTS");
        applyTheme();
    }

    void init() { QSettings().remove("colors/recent"); }

    void paletteIsTidy()
    {
        const QVector<QColor> all = swatches::colors();
        QCOMPARE(all.size(), 5 * swatches::Columns);
        QCOMPARE(all.first(), QColor(Qt::white));
        QCOMPARE(all[swatches::Columns - 1], QColor(Qt::black));
        for (int i = 0; i < all.size(); ++i) {
            QVERIFY(all[i].isValid() && all[i].alpha() == 255);
            // The first row is greys from light to dark; the rest are real colours.
            if (i < swatches::Columns)
                QVERIFY(all[i].hslSaturation() < 50 && (i == 0 || all[i].lightness() < all[i - 1].lightness()));
            else
                QVERIFY(all[i].hslSaturation() > 100);
            // Well spaced: no two are hard to tell apart.
            for (int j = 0; j < i; ++j) {
                const int apart = std::abs(all[i].red() - all[j].red()) + std::abs(all[i].green() - all[j].green()) +
                                  std::abs(all[i].blue() - all[j].blue());
                QVERIFY2(apart >= 30, qPrintable(all[i].name() + " is too close to " + all[j].name()));
            }
        }
    }

    void clickingASwatchChoosesIt()
    {
        ColorButton button("Line");
        QSignalSpy chosen(&button, &ColorButton::colorChosen);
        button.show();
        ColorPopup *popup = open(button);
        QVERIFY(popup);
        clickCell(popup, find(popup, ColorPopup::Swatch, red));
        QCOMPARE(chosen.count(), 1);
        QCOMPARE(chosen[0][0].value<QColor>(), red);
        QCOMPARE(button.color(), red);
        QVERIFY(!shown(button));                                        // it closes by itself
        QCOMPARE(button.icon().pixmap(64, 64).toImage().pixelColor(32, 32), red);
    }

    void clickingTheButtonAgainJustClosesIt()
    {
        ColorButton button("Line");
        QSignalSpy chosen(&button, &ColorButton::colorChosen);
        button.show();
        QVERIFY(QTest::qWaitForWindowExposed(&button));
        QVERIFY(open(button));
        // Through the window, as a real click arrives: the open pop-up sees the press first.
        const QPoint spot = button.rect().center();
        QTest::mousePress(button.windowHandle(), Qt::LeftButton, {}, spot);
        QTest::qWait(50);                                               // a hand is slower than the event loop
        QTest::mouseRelease(button.windowHandle(), Qt::LeftButton, {}, spot);
        QTest::qWait(50);
        QVERIFY(!shown(button));
        QCOMPARE(chosen.count(), 0);
        QTest::mouseClick(button.windowHandle(), Qt::LeftButton, {}, spot);     // the next click opens it again
        QVERIFY(shown(button));
    }

    void settingTheColourIsQuiet()
    {
        ColorButton button("Fill");
        QSignalSpy chosen(&button, &ColorButton::colorChosen);
        button.setColor(sky);
        QCOMPARE(button.color(), sky);
        QCOMPARE(button.icon().pixmap(64, 64).toImage().pixelColor(32, 32), sky);
        QCOMPARE(chosen.count(), 0);
        QVERIFY(swatches::recent().isEmpty());                          // only what the person picks is remembered
    }

    void recentColoursAreRemembered()
    {
        const QVector<QColor> all = swatches::colors();
        for (int i = 0; i < 14; ++i)
            swatches::remember(all[i]);
        swatches::remember(all[8]);                                     // again: moves to the front, no duplicate
        const QVector<QColor> recent = swatches::recent();
        QCOMPARE(recent.size(), swatches::MaxRecent);
        QCOMPARE(recent[0], all[8]);
        QCOMPARE(recent[1], all[13]);
        QCOMPARE(recent.count(all[8]), 1);

        // They are kept in the settings (which outlive the program), with how see-through they are.
        QSettings().remove("colors/recent");
        swatches::remember(QColor(10, 20, 30, 40));
        QSettings().sync();
        QCOMPARE(QSettings().value("colors/recent").toStringList(), QStringList{"#280a141e"});
        QCOMPARE(swatches::recent(), QVector<QColor>{QColor(10, 20, 30, 40)});
    }

    void pickedColoursShowUpUnderUsedLately()
    {
        ColorButton line("Line"), fill("Fill");
        line.show();
        fill.show();
        ColorPopup *popup = open(line);
        const int gridCells = popup->cells().size();
        clickCell(popup, find(popup, ColorPopup::Swatch, red));
        popup = open(line);
        clickCell(popup, find(popup, ColorPopup::Swatch, sky));

        // The other button offers them too, newest first, in a row under the grid.
        popup = open(fill);
        QCOMPARE(popup->cells().size(), gridCells + 2);
        const int first = find(popup, ColorPopup::Swatch, sky, 50);
        QCOMPARE(first, 50);
        QCOMPARE(popup->cells()[51].color, red);
        QVERIFY(popup->cells()[50].rect.top() > popup->cells()[49].rect.bottom());
        QSignalSpy chosen(&fill, &ColorButton::colorChosen);
        clickCell(popup, 51);
        QCOMPARE(chosen.count(), 1);
        QCOMPARE(fill.color(), red);
        QCOMPARE(swatches::recent(), (QVector<QColor>{red, sky}));
    }

    void noColourOnlyWhereAllowed()
    {
        ColorButton line("Line"), fill("Fill", true);
        line.show();
        fill.show();
        ColorPopup *popup = open(line);
        QCOMPARE(find(popup, ColorPopup::NoColor), -1);
        popup->close();

        QSignalSpy chosen(&fill, &ColorButton::colorChosen);
        popup = open(fill);
        clickCell(popup, find(popup, ColorPopup::NoColor));
        QCOMPARE(chosen.count(), 1);
        QVERIFY(!chosen[0][0].value<QColor>().isValid());
        QVERIFY(!fill.color().isValid());
        QVERIFY(swatches::recent().isEmpty());                          // "no colour" is not a colour to remember
        // The button shows the red diagonal on white.
        const QImage icon = fill.icon().pixmap(64, 64).toImage();
        QVERIFY(icon.pixelColor(32, 32).red() > 200 && icon.pixelColor(32, 32).green() < 90);
        QCOMPARE(icon.pixelColor(20, 20), QColor(Qt::white));
        // Next time the pop-up opens, "No colour" is where the keyboard starts.
        popup = open(fill);
        QCOMPARE(popup->active(), find(popup, ColorPopup::NoColor));
    }

    void keyboardWorks()
    {
        const QVector<QColor> all = swatches::colors();
        ColorButton button("Fill", true);
        button.setColor(ink);
        QSignalSpy chosen(&button, &ColorButton::colorChosen);
        button.show();
        ColorPopup *popup = open(button);
        QCOMPARE(popup->active(), 8);                                   // starts on the current colour
        QTest::keyClick(popup, Qt::Key_Right);
        QTest::keyClick(popup, Qt::Key_Right);
        QCOMPARE(popup->active(), 10);                                  // past the end of a row is the next row
        QTest::keyClick(popup, Qt::Key_Left);
        QCOMPARE(popup->active(), 9);
        QTest::keyClick(popup, Qt::Key_Down);
        QTest::keyClick(popup, Qt::Key_Down);
        QCOMPARE(popup->active(), 29);
        QTest::keyClick(popup, Qt::Key_Up);
        QCOMPARE(popup->active(), 19);
        QTest::keyClick(popup, Qt::Key_Return);
        QCOMPARE(chosen.count(), 1);
        QCOMPARE(button.color(), all[19]);
        QVERIFY(!shown(button));

        // Down from the grid reaches the used-lately row, then the wide buttons, and stops there.
        popup = open(button);
        QCOMPARE(popup->active(), 19);
        for (int i = 0; i < 3; ++i)
            QTest::keyClick(popup, Qt::Key_Down);
        QCOMPARE(popup->active(), 49);
        QTest::keyClick(popup, Qt::Key_Down);
        QCOMPARE(popup->active(), 50);                                  // the one colour used lately
        QTest::keyClick(popup, Qt::Key_Down);
        QCOMPARE(popup->active(), find(popup, ColorPopup::NoColor));
        QTest::keyClick(popup, Qt::Key_Right);
        QTest::keyClick(popup, Qt::Key_Down);
        QTest::keyClick(popup, Qt::Key_Right);
        QCOMPARE(popup->active(), find(popup, ColorPopup::More));
        QTest::keyClick(popup, Qt::Key_Up);
        QTest::keyClick(popup, Qt::Key_Up);
        QCOMPARE(popup->active(), 40);                                  // straight up from the first used-lately colour

        // Esc closes it and changes nothing.
        QTest::keyClick(popup, Qt::Key_Escape);
        QVERIFY(!shown(button));
        QCOMPARE(chosen.count(), 1);
        QCOMPARE(button.color(), all[19]);

        // With nothing highlighted, the first arrow key starts at the top left.
        button.setColor(QColor(1, 2, 3));
        popup = open(button);
        QCOMPARE(popup->active(), -1);
        QTest::keyClick(popup, Qt::Key_Enter);                          // nothing to pick yet
        QVERIFY(shown(button));
        QTest::keyClick(popup, Qt::Key_Down);
        QCOMPARE(popup->active(), 0);
        QTest::keyClick(popup, Qt::Key_Space);
        QCOMPARE(button.color(), all[0]);
    }

    void moreColoursAsksWithOpacity()
    {
        ColorButton button("Line");
        button.setColor(ink);
        QSignalSpy chosen(&button, &ColorButton::colorChosen);
        button.show();
        const QColor glass(40, 120, 200, 128);

        ColorPopup *popup = open(button);
        answerDialog(glass, true);
        clickCell(popup, find(popup, ColorPopup::More));
        QTRY_COMPARE(chosen.count(), 1);
        QCOMPARE(button.color(), glass);
        QCOMPARE(swatches::recent(), QVector<QColor>{glass});

        // Backing out of the dialog keeps the colour.
        popup = open(button);
        answerDialog(red, false);
        clickCell(popup, find(popup, ColorPopup::More));
        QTest::qWait(500);
        QVERIFY(!QApplication::activeModalWidget());
        QCOMPARE(chosen.count(), 1);
        QCOMPARE(button.color(), glass);
    }

    void looksRight()
    {
        swatches::remember(QColor(40, 120, 200, 128));
        swatches::remember(QColor("#ff7f50"));
        QMainWindow window;
        auto *bar = window.addToolBar("Tool settings");
        auto *line = new ColorButton("Line"), *fill = new ColorButton("Fill", true);
        line->setColor(ink);
        fill->setColor(QColor());
        bar->addWidget(line);
        bar->addWidget(fill);
        window.resize(420, 120);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        save(&window, "palette-buttons");

        ColorPopup *popup = open(*fill);
        QVERIFY(popup->y() >= fill->mapToGlobal(QPoint(0, fill->height())).y());    // under the button
        const Cells &cells = popup->cells();
        const QImage plain = popup->grab().toImage();
        save(popup, "palette-popup-fill");
        // Every swatch shows its colour; a corner of it, clear of any tick.
        for (int i = 0; i < 50; ++i)
            QCOMPARE(pixel(plain, cells[i].rect.topLeft() + QPoint(4, 4)), cells[i].color);
        // The current choice ("no colour") is highlighted, and nothing else is.
        const QColor teal(0, 138, 138), paper(Qt::white);
        QCOMPARE(pixel(plain, cells[find(popup, ColorPopup::NoColor)].rect.topLeft() + QPoint(8, 0)), teal);
        const QPoint beside = cells[21].rect.topLeft() + QPoint(8, -3);
        QCOMPARE(pixel(plain, beside), paper);

        // Pointing at a swatch rings it.
        hover(popup, cells[21].rect.center());
        QCOMPARE(popup->active(), 21);
        QCOMPARE(pixel(popup->grab().toImage(), beside), teal);
        save(popup, "palette-popup-hover");
        hover(popup, QPoint(2, 2));
        QCOMPARE(popup->active(), -1);
        popup->close();

        // The current colour carries a tick: light on dark ink.
        popup = open(*line);
        const QImage ticked = popup->grab().toImage();
        save(popup, "palette-popup-line");
        const QRect current = popup->cells()[8].rect;
        int light = 0;
        for (int y = current.top(); y <= current.bottom(); ++y)
            for (int x = current.left(); x <= current.right(); ++x)
                light += pixel(ticked, QPoint(x, y)).lightness() > 200;
        QVERIFY(light > 15);
        popup->close();
    }
};
DRIFT_TEST(PaletteTests)
#include "test_palette.moc"
