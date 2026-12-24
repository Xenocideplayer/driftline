// Comfort features: backups and crash recovery, the list of recent drawings, and the page settings dialog.
#include "harness.h"
#include <QSignalSpy>

#include "autosave.h"
#include "pagedialog.h"
#include "recentfiles.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QMenuBar>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>

class ComfortTests : public GuiTest {
    Q_OBJECT

    // Backups from an earlier test (or an earlier, interrupted run) must not be mistaken for this test's.
    static void emptyRecoveryFolder() { QDir(Autosave::folder()).removeRecursively(); }

    static void drawLine(Document *d, double y)
    {
        Stroke line;
        line.path.moveTo(50, y);
        line.path.cubicTo(120, y + 40, 200, y - 40, 300, y);
        line.color = QColor("#c03020");
        line.width = 4.5;
        d->checkpoint();
        d->strokes().append(line);
        d->commit();
    }

    // Two layers (a locked backdrop under a hidden one), three frames with a held one, a gradient fill.
    static void drawALot(Document *d)
    {
        drawLine(d, 100);
        d->setLayerStill(0, true);
        d->setLayerLocked(0, true);
        d->addLayer("Robot");
        d->addFrame(false);
        d->addFrame(false);
        d->setHold(1, 6);
        Stroke blob;
        blob.path.addEllipse(QPointF(400, 300), 50, 40);
        blob.fill = true;
        QLinearGradient g(350, 300, 450, 300);
        g.setColorAt(0, Qt::red);
        g.setColorAt(1, Qt::blue);
        blob.brush = QBrush(g);
        d->checkpoint();
        d->strokes().append(blob);
        d->commit();
        drawLine(d, 200);
        d->setLayerVisible(1, false);
        d->setPage(QSizeF(1280, 720), QColor("#102030"));
        d->setFps(24);
    }

    static bool sameDrawing(const Document &a, const Document &b)
    {
        if (a.layerCount() != b.layerCount() || a.frameCount() != b.frameCount() || a.page != b.page
            || a.background != b.background || a.fps() != b.fps())
            return false;
        for (int f = 0; f < a.frameCount(); ++f)
            if (a.hold(f) != b.hold(f))
                return false;
        for (int l = 0; l < a.layerCount(); ++l) {
            const Layer &x = a.layers()[l], &y = b.layers()[l];
            if (x.name != y.name || x.visible != y.visible || x.locked != y.locked || x.still != y.still
                || x.frames.size() != y.frames.size())
                return false;
            for (int f = 0; f < x.frames.size(); ++f)
                if (!sameFrame(x.frames[f], y.frames[f]))
                    return false;
        }
        return true;
    }

    // What a crash leaves in the recovery folder: a backup and its note, looked after by nobody.
    static QString leaveCrashBehind(const Document &d, const QString &original)
    {
        const QString base = Autosave::folder() + "/crashed";
        QString error;
        QDir().mkpath(Autosave::folder());
        QFile note(base + ".json");
        if (!d.saveCopy(base + ".drift", &error) || !note.open(QIODevice::WriteOnly))
            return QString();
        note.write(QJsonDocument(QJsonObject{{"file", original}, {"time", "2026-03-04T05:06:07"}}).toJson());
        return base + ".drift";
    }

    // Presses a button on the question that is about to pop up, as the user would.
    void answerNext(const QString &button, const QString &shotName = QString())
    {
        QTimer::singleShot(0, this, [this, button, shotName] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            QVERIFY(box);
            m_asked = box->text() + "\n" + box->informativeText();
            if (!shots.isEmpty() && !shotName.isEmpty())
                box->grab().save(shots + "/" + shotName + ".png");
            for (QAbstractButton *b : box->buttons())
                if (b->text() == button)
                    return b->click();
            box->close();
        });
    }

    QString m_asked;

private slots:
    void backupIsWrittenAfterAChangeAndRemovedAfterSaving()
    {
        emptyRecoveryFolder();
        Document d;
        Autosave a(&d, [] { return QString(); }, nullptr, 40, 5000);
        QTest::qWait(150);
        QVERIFY(!QFile::exists(a.backupFile()));        // nothing drawn, nothing to back up

        drawLine(&d, 100);
        QVERIFY(!QFile::exists(a.backupFile()));        // it waits for a pause
        QTRY_VERIFY(QFile::exists(a.backupFile()));
        QVERIFY(a.backupFile().startsWith(Autosave::folder()));
        QVERIFY(d.isModified());                        // a backup is not a save...
        QVERIFY(d.canUndo() && !d.canRedo());           // ...and leaves undo alone
        Document copy;
        QString error;
        QVERIFY2(copy.load(a.backupFile(), &error), qPrintable(error));
        QVERIFY(sameDrawing(copy, d));

        QTemporaryDir dir;
        QVERIFY(d.save(dir.filePath("mine.drift"), &error));
        QVERIFY(!QFile::exists(a.backupFile()));
        QVERIFY(QDir(Autosave::folder()).isEmpty());    // no note or lock left either
    }

    void failedBackupIsReportedUntilOneWorks()
    {
        emptyRecoveryFolder();
        Document d;
        Autosave a(&d, [] { return QString(); }, nullptr, 40, 5000);
        QSignalSpy trouble(&a, &Autosave::troubleChanged);
        QDir().mkpath(a.backupFile());                     // a folder in the way: the file cannot be written
        d.checkpoint(); d.strokes().append(Stroke{QPainterPath(QPointF(1, 1))}); d.commit();
        QTRY_COMPARE(trouble.size(), 1);
        QVERIFY(!trouble[0][0].toString().isEmpty());
        d.checkpoint(); d.strokes().append(Stroke{QPainterPath(QPointF(2, 2))}); d.commit();
        QTest::qWait(300);
        QCOMPARE(trouble.size(), 1);                       // said once, not on every try
        QVERIFY(QDir().rmdir(a.backupFile()));
        d.checkpoint(); d.strokes().append(Stroke{QPainterPath(QPointF(3, 3))}); d.commit();
        QTRY_COMPARE(trouble.size(), 2);
        QVERIFY(trouble[1][0].toString().isEmpty());
    }

    void longWorkIsBackedUpWithoutAPause()
    {
        emptyRecoveryFolder();
        Document d;
        Autosave a(&d, [] { return QString(); }, nullptr, 60000, 300);
        for (int i = 0; i < 12 && !QFile::exists(a.backupFile()); ++i) {
            drawLine(&d, 100 + i * 10);                 // never a pause long enough
            QTest::qWait(100);
        }
        QVERIFY(QFile::exists(a.backupFile()));
    }

    void lookingAroundDoesNotWriteAgain()
    {
        emptyRecoveryFolder();
        Document d;
        d.addFrame(false);
        Autosave a(&d, [] { return QString(); }, nullptr, 40, 5000);
        drawLine(&d, 100);
        QTRY_VERIFY(QFile::exists(a.backupFile()));
        QVERIFY(QFile::remove(a.backupFile()));         // so that a second write would show

        d.setCurrent(0);                                // going to another frame changes nothing in the drawing
        d.setCurrent(1);
        QTest::qWait(300);
        QVERIFY(!QFile::exists(a.backupFile()));
        drawLine(&d, 200);                              // a real change does
        QTRY_VERIFY(QFile::exists(a.backupFile()));
    }

    void backupGoesWithANewDrawingAndWhenTheWindowCloses()
    {
        emptyRecoveryFolder();
        Document d;
        auto a = std::make_unique<Autosave>(&d, [] { return QString(); }, nullptr, 40, 5000);
        const QString backup = a->backupFile();
        drawLine(&d, 100);
        QTRY_VERIFY(QFile::exists(backup));
        d.clear();                                      // "New"
        QVERIFY(!QFile::exists(backup));

        drawLine(&d, 100);
        QTRY_VERIFY(QFile::exists(backup));
        a.reset();                                      // the window closes normally
        QVERIFY(QDir(Autosave::folder()).isEmpty());
        QVERIFY(Autosave::leftBehind().isEmpty());
    }

    void crashLeavesABackupThatComesBackIdentical()
    {
        emptyRecoveryFolder();
        Document running;                               // another window, still open and with its own backup
        Autosave other(&running, [] { return QString(); }, nullptr, 40, 5000);
        drawLine(&running, 100);
        QTRY_VERIFY(QFile::exists(other.backupFile()));

        Document lost;
        drawALot(&lost);
        const QString crashed = leaveCrashBehind(lost, "C:/drawings/robot.drift");
        QVERIFY(!crashed.isEmpty());

        Document d;
        Autosave a(&d, [] { return QString(); }, nullptr, 40, 5000);
        {
            const QVector<Autosave::Found> found = Autosave::leftBehind();
            QCOMPARE(found.size(), 1);                  // the running window's backup is not on offer
            QCOMPARE(found[0].backup, crashed);
            QCOMPARE(found[0].original, QString("C:/drawings/robot.drift"));
            QCOMPARE(found[0].when, QDateTime(QDate(2026, 3, 4), QTime(5, 6, 7)));
            QVERIFY(Autosave::leftBehind().isEmpty());  // and while one window offers it, no other does

            QString error;
            QVERIFY2(a.restore(found[0], &error), qPrintable(error));
        }
        QVERIFY(sameDrawing(d, lost));
        QVERIFY(d.drawing(1, 2)[0].brush.gradient());
        QVERIFY(d.isModified());                        // it still needs saving
        QTRY_VERIFY(QFile::exists(a.backupFile()));     // protected again straight away...
        QTRY_VERIFY(!QFile::exists(crashed));           // ...and only then is the old backup dropped
        QTRY_VERIFY(Autosave::leftBehind().isEmpty());
    }

    // The real thing: a second Driftline is killed in the middle of its work, and this one picks up after it.
    void killedProgramLeavesItsBackupForTheNextStart()
    {
        const char *victim = "DRIFTLINE_TEST_VICTIM";
        if (qEnvironmentVariableIsSet(victim)) {            // this run is the one that gets killed
            Document d;
            Autosave a(&d, [] { return QString("C:/drawings/robot.drift"); }, nullptr, 40, 5000);
            drawALot(&d);
            QTest::qWait(60000);
            return;
        }
        emptyRecoveryFolder();
        QProcess other;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(victim, "1");
        other.setProcessEnvironment(env);
        other.start(QCoreApplication::applicationFilePath(), {"Comfort", QTest::currentTestFunction()});
        const QDir folder(Autosave::folder());
        QTRY_VERIFY_WITH_TIMEOUT(!folder.entryList({"*.drift"}).isEmpty(), 30000);
        QVERIFY(Autosave::leftBehind().isEmpty());          // still running: its backup is its own
        other.kill();
        QVERIFY(other.waitForFinished());

        const QVector<Autosave::Found> found = Autosave::leftBehind();
        QCOMPARE(found.size(), 1);
        QCOMPARE(found[0].original, QString("C:/drawings/robot.drift"));
        QVERIFY(qAbs(found[0].when.secsTo(QDateTime::currentDateTime())) < 120);
        Document expected, d;
        drawALot(&expected);
        Autosave a(&d, [] { return QString(); }, nullptr, 40, 5000);
        QString error;
        QVERIFY2(a.restore(found[0], &error), qPrintable(error));
        QVERIFY(sameDrawing(d, expected));
        QTRY_VERIFY(!QFile::exists(found[0].backup));       // dropped once this window has its own backup
    }

    void recoveryQuestionBringsBackOrThrowsAway()
    {
        emptyRecoveryFolder();
        Document lost;
        drawALot(&lost);
        Document d;
        QString file = "untouched";
        Autosave a(&d, [&file] { return file; }, nullptr, 40, 5000);
        QVERIFY(!a.offerRecovery(window.get(), &file));     // nothing left behind: no question at all

        QString crashed = leaveCrashBehind(lost, "C:/drawings/robot.drift");
        QVERIFY(!crashed.isEmpty());
        answerNext("Throw it away");
        QVERIFY(!a.offerRecovery(window.get(), &file));
        QVERIFY(m_asked.contains("Driftline did not close properly last time. "
                                 "Bring back the drawing you were working on?"));
        QVERIFY(m_asked.contains("\"robot\""));
        QVERIFY(d.isBlank());
        QCOMPARE(file, QString("untouched"));
        QVERIFY(QDir(Autosave::folder()).isEmpty());

        crashed = leaveCrashBehind(lost, "C:/drawings/robot.drift");
        answerNext("Bring it back", "comfort-recover");
        QVERIFY(a.offerRecovery(window.get(), &file));
        QCOMPARE(file, QString("C:/drawings/robot.drift"));
        QVERIFY(sameDrawing(d, lost));
        QTRY_VERIFY(!QFile::exists(crashed));
        QFile note(a.backupFile().chopped(6) + ".json");    // the new backup remembers where the drawing lives
        QVERIFY(note.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(note.readAll()).object()["file"].toString(), file);
    }

    void backupThatFailedIsTriedAgainWithoutMoreDrawing()
    {
        emptyRecoveryFolder();
        Document d;
        Autosave a(&d, [] { return QString(); }, nullptr, 40, 300);
        QSignalSpy trouble(&a, &Autosave::troubleChanged);
        QDir().mkpath(a.backupFile());                     // a folder in the way, for now
        drawLine(&d, 100);
        QTRY_COMPARE(trouble.size(), 1);
        QVERIFY(QDir().rmdir(a.backupFile()));
        QTRY_VERIFY(QFileInfo(a.backupFile()).isFile());   // nothing more was drawn
        QTRY_COMPARE(trouble.size(), 2);
    }

    void recoveredBackupIsKeptUntilTheDrawingIsSafe()
    {
        emptyRecoveryFolder();
        Document lost;
        drawALot(&lost);
        const QString crashed = leaveCrashBehind(lost, QString());
        QVERIFY(!crashed.isEmpty());
        Document d;
        Autosave a(&d, [] { return QString(); }, nullptr, 40, 5000);
        QSignalSpy trouble(&a, &Autosave::troubleChanged);
        QDir().mkpath(a.backupFile());                     // this window cannot write its own
        {
            const QVector<Autosave::Found> found = Autosave::leftBehind();
            QCOMPARE(found.size(), 1);
            QString error;
            QVERIFY2(a.restore(found[0], &error), qPrintable(error));
        }
        QTRY_COMPARE(trouble.size(), 1);
        QVERIFY(QFile::exists(crashed));                   // still the only copy
        QVERIFY(Autosave::leftBehind().isEmpty());         // and no other window offers it meanwhile
        QVERIFY(QDir().rmdir(a.backupFile()));
        QTemporaryDir dir;
        QString error;
        QVERIFY2(d.save(dir.filePath("mine.drift"), &error), qPrintable(error));
        QVERIFY(!QFile::exists(crashed));
        QVERIFY(QDir(Autosave::folder()).isEmpty());
    }

    void drawingOpenedByAShortNameIsRememberedInFull()
    {
        QTemporaryDir dir;
        Document made;
        QString error;
        const QString name = QString::fromUtf8("\xd1\x80\xd0\xbe\xd0\xb1\xd0\xbe\xd1\x82 \xe7\x8c\xab.drift");
        QVERIFY2(made.save(dir.filePath(name), &error), qPrintable(error));
        const QString before = QDir::currentPath();
        QVERIFY(QDir::setCurrent(dir.path()));
        const bool opened = window->openFile(name);        // as "driftline name.drift" in a terminal does
        drawLine(doc, 100);
        QVERIFY(QDir::setCurrent(before));
        QVERIFY(opened);
        QTest::keyClick(window.get(), Qt::Key_S, Qt::ControlModifier);
        QVERIFY(!doc->isModified());                       // saved where it came from
        QVERIFY2(made.load(dir.filePath(name), &error), qPrintable(error));
        QCOMPARE(made.strokes().size(), 1);
        recent::clear();
    }

    void damagedBackupIsExplainedNotLoaded()
    {
        emptyRecoveryFolder();
        QDir().mkpath(Autosave::folder());
        QFile junk(Autosave::folder() + "/crashed.drift");
        QVERIFY(junk.open(QIODevice::WriteOnly));
        junk.write("not a drawing");
        junk.close();
        Document d;
        drawLine(&d, 100);
        Autosave a(&d, [] { return QString(); }, nullptr, 60000, 60000);
        QString file;
        QTimer::singleShot(0, this, [this] {
            QApplication::activeModalWidget()->close();     // closing the question counts as "Bring it back"
            answerNext("OK");
        });
        QVERIFY(!a.offerRecovery(window.get(), &file));
        QVERIFY(m_asked.contains("damaged"));
        QCOMPARE(d.strokes().size(), 1);                    // the drawing on the page was not touched
        QVERIFY(QDir(Autosave::folder()).isEmpty());
    }

    void openingADrawingStopsPlayback()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("two.drift");
        Document other;
        other.addFrame(false);
        QString error;
        QVERIFY2(other.save(file, &error), qPrintable(error));
        doc->addFrame(false);
        canvas->play();
        QVERIFY(canvas->isPlaying());
        QVERIFY(window->openFile(file));
        QVERIFY(!canvas->isPlaying());
        QCOMPARE(doc->frameCount(), 2);
        recent::clear();
    }

    void recentListIsNewestFirstWithoutRepeatsOrMissingFiles()
    {
        recent::clear();
        QTemporaryDir dir;
        QStringList made;
        for (int i = 0; i < 10; ++i) {
            made.append(QDir::cleanPath(dir.filePath(QString("drawing%1.drift").arg(i))));
            QFile f(made.last());
            QVERIFY(f.open(QIODevice::WriteOnly));
        }
        recent::add(made[0]);
        recent::add(made[1]);
        recent::add(made[2]);
        QCOMPARE(recent::files(), QStringList({made[2], made[1], made[0]}));
        recent::add(made[0]);                               // opened again: moves to the top, listed once
        QCOMPARE(recent::files(), QStringList({made[0], made[2], made[1]}));
        recent::add(dir.path() + "/./drawing2.drift");      // the same file, spelled another way
        QCOMPARE(recent::files(), QStringList({made[2], made[0], made[1]}));

        QVERIFY(QFile::remove(made[0]));                    // deleted behind our back
        QCOMPARE(recent::files(), QStringList({made[2], made[1]}));

        for (int i = 1; i < 10; ++i)
            recent::add(made[i]);
        const QStringList list = recent::files();
        QCOMPARE(list.size(), 8);                           // only the last eight are kept
        QCOMPARE(list.first(), made[9]);
        QCOMPARE(list.last(), made[2]);
        recent::clear();
        QVERIFY(recent::files().isEmpty());
    }

    void recentMenuOpensTheChosenDrawingAndClears()
    {
        recent::clear();
        QTemporaryDir dir;
        const QString cat = QDir::cleanPath(dir.filePath("cat & dog.drift"));
        const QString sun = QDir::cleanPath(dir.filePath("sun.drift"));
        for (const QString &path : {cat, sun}) {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
        }
        QMenu menu("Open recent");
        QString opened;
        recent::attach(&menu, [&](const QString &path) { opened = path; });
        QCOMPARE(menu.actions().size(), 3);                 // "Nothing here yet", a line, "Clear this list"
        QCOMPARE(menu.actions()[0]->text(), QString("Nothing here yet"));
        QVERIFY(!menu.actions()[0]->isEnabled() && !menu.actions()[2]->isEnabled());

        recent::add(sun);
        recent::add(cat);
        emit menu.aboutToShow();                            // what opening the menu does
        QCOMPARE(menu.actions().size(), 4);
        QVERIFY(menu.actions()[0]->text().startsWith("&1  cat && dog.drift"));
        QVERIFY(menu.actions()[1]->text().startsWith("&2  sun.drift"));
        if (!shots.isEmpty()) {
            menu.ensurePolished();
            menu.resize(menu.sizeHint());
            menu.grab().save(shots + "/comfort-recent.png");
        }
        menu.actions()[1]->trigger();
        QCOMPARE(opened, sun);
        menu.actions()[0]->trigger();
        QCOMPARE(opened, cat);

        QCOMPARE(menu.actions()[3]->text(), QString("Clear this list"));
        menu.actions()[3]->trigger();
        QVERIFY(recent::files().isEmpty());
        emit menu.aboutToShow();
        QCOMPARE(menu.actions()[0]->text(), QString("Nothing here yet"));
    }

    void pageDialogFollowsPresetsNumbersAndColour()
    {
        PageDialog dialog(QSizeF(800, 600), Qt::white, window.get());
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        auto *preset = dialog.findChild<QComboBox *>();
        const QList<QSpinBox *> numbers = dialog.findChildren<QSpinBox *>();
        QCOMPARE(numbers.size(), 2);
        QCOMPARE(preset->count(), 6);
        QCOMPARE(preset->currentText(), QString("Standard  800 x 600"));
        bool told = false;                                  // the one sentence about what the page is
        const QList<QLabel *> labels = dialog.findChildren<QLabel *>();
        for (const QLabel *label : labels)
            told = told || label->text() == "Your drawings stay where they are. The page is only the part that shows.";
        QVERIFY(told);

        QTest::keyClick(preset, Qt::Key_Down);              // picking the next preset fills in the numbers
        QCOMPARE(preset->currentText(), QString("Widescreen HD  1280 x 720"));
        QCOMPARE(dialog.pageSize(), QSizeF(1280, 720));

        numbers[0]->selectAll();                            // typing a width of one's own
        QTest::keyClicks(numbers[0], "640");
        QCOMPARE(preset->currentText(), QString("My own size"));
        QCOMPARE(dialog.pageSize(), QSizeF(640, 720));
        numbers[0]->selectAll();                            // numbers that happen to be a preset name it
        QTest::keyClicks(numbers[0], "1080");
        numbers[1]->selectAll();
        QTest::keyClicks(numbers[1], "1920");
        QCOMPARE(preset->currentText(), QString("Phone upright  1080 x 1920"));
        numbers[1]->selectAll();
        QTest::keyClicks(numbers[1], "99999");              // far too big: the limit holds
        QVERIFY(dialog.pageSize().height() <= 10000);
        numbers[1]->setValue(1920);

        QTimer::singleShot(0, this, [] {                    // the colour picker opens; choose a dark blue
            auto *picker = qobject_cast<QColorDialog *>(QApplication::activeModalWidget());
            QVERIFY(picker);
            picker->setCurrentColor(QColor("#204060"));
            picker->accept();
        });
        QTest::mouseClick(dialog.findChild<QToolButton *>(), Qt::LeftButton);
        QCOMPARE(dialog.background(), QColor("#204060"));

        // The little preview shows an upright page in that colour, with grey beside it.
        const QImage preview = dialog.findChild<QWidget *>("preview")->grab().toImage();
        int blue = 0, top = preview.height(), bottom = 0, left = preview.width(), right = 0;
        for (int y = 0; y < preview.height(); ++y)
            for (int x = 0; x < preview.width(); ++x)
                if (preview.pixelColor(x, y) == QColor("#204060")) {
                    ++blue;
                    top = qMin(top, y), bottom = qMax(bottom, y), left = qMin(left, x), right = qMax(right, x);
                }
        QVERIFY(blue > 1000);
        QVERIFY(bottom - top > (right - left) * 1.5);
        if (!shots.isEmpty())
            dialog.grab().save(shots + "/comfort-page.png");

        QTest::mouseClick(dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok), Qt::LeftButton);
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        QCOMPARE(dialog.pageSize(), QSizeF(1080, 1920));
    }

    void editPageReturnsWhatWasChosenOrNothingOnCancel()
    {
        QSizeF size(800, 600);
        QColor colour("#fff8e0");
        auto drive = [this](QDialogButtonBox::StandardButton press) {
            QTimer::singleShot(0, this, [press] {
                auto *dialog = qobject_cast<PageDialog *>(QApplication::activeModalWidget());
                QVERIFY(dialog);
                QTest::keyClick(dialog->findChild<QComboBox *>(), Qt::Key_Down);
                QTest::keyClick(dialog->findChild<QComboBox *>(), Qt::Key_Down);
                dialog->setBackground(Qt::black);
                QTest::mouseClick(dialog->findChild<QDialogButtonBox *>()->button(press), Qt::LeftButton);
            });
        };
        drive(QDialogButtonBox::Cancel);
        QVERIFY(!editPage(window.get(), &size, &colour));
        QCOMPARE(size, QSizeF(800, 600));                   // cancelled: nothing changes
        QCOMPARE(colour, QColor("#fff8e0"));

        drive(QDialogButtonBox::Ok);
        QVERIFY(editPage(window.get(), &size, &colour));
        QCOMPARE(size, QSizeF(1920, 1080));
        QCOMPARE(colour, QColor(Qt::black));

        // A page with an in-between size keeps it when only looked at, and the result is one undo step.
        size = QSizeF(550.5, 400);
        QTimer::singleShot(0, this, [] { qobject_cast<QDialog *>(QApplication::activeModalWidget())->accept(); });
        QVERIFY(editPage(window.get(), &size, &colour));
        QCOMPARE(size, QSizeF(550.5, 400));
        doc->setPage(QSizeF(1920, 1080), colour);
        QCOMPARE(doc->page, QSizeF(1920, 1080));
        QVERIFY(doc->undo());
        QCOMPARE(doc->page, QSizeF(800, 600));
        QVERIFY(!doc->canUndo());
    }

    void firstLookHasNoDeadOrMisleadingControls()
    {
        for (const char *name : {"symbolPlace", "symbolEdit", "symbolRename", "symbolDelete"})
            QVERIFY2(!window->findChild<QPushButton *>(name)->isEnabled(), name);
        auto *ease = window->findChild<QComboBox *>("ease");
        QVERIFY(ease->isHidden());                          // no lone greyed "Steady"
        drawLine(doc, 100);
        doc->addFrame(true);
        canvas->goToFrame(0);
        window->findChild<QCheckBox *>("glide")->click();
        QVERIFY(!ease->isHidden());
        doc->clear();

        const auto menuItem = [this](const QString &part) {
            for (QAction *menu : window->menuBar()->actions())
                for (QAction *a : menu->menu()->actions())
                    if (a->text().contains(part))
                        return a;
            return static_cast<QAction *>(nullptr);
        };
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        QString title, filter, help;
        QTimer::singleShot(200, this, [&] {
            if (auto *d = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
                title = d->windowTitle();
                filter = d->nameFilters().value(0);
                d->reject();
            }
        });
        menuItem("Import Flash")->trigger();
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, false);
        QCOMPARE(title, QString("Import Flash movie"));
        QCOMPARE(filter, QString("Flash movies (*.swf)"));

        QTimer::singleShot(200, this, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                help = box->text();
                box->accept();
            }
        });
        menuItem("Shortcuts")->trigger();
        for (const char *key : {"Ctrl+0", "Ctrl+A", "F8"})
            QVERIFY2(help.contains(key), key);
    }
};
DRIFT_TEST(ComfortTests)
#include "test_comfort.moc"
