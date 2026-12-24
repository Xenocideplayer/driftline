// Exporting: rendering frames, animated GIFs, AVI video, PNG pictures, SVG, and the export dialog.
#include "harness.h"

#include "aviwriter.h"
#include "exportdialog.h"
#include "gifwriter.h"
#include "svgwriter.h"
#include "videowriter.h"

#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QImageReader>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QRandomGenerator>
#include <QSettings>
#include <QTemporaryDir>
#include <QXmlStreamReader>
#include <QtEndian>
#include <numeric>

namespace {

const QColor Red(220, 40, 40), Green(30, 160, 70), Blue(40, 80, 210), Cream(250, 244, 230);

Stroke box(const QRectF &area, const QColor &color)
{
    Stroke s;
    s.path.addRect(area);
    s.fill = true;
    s.color = color;
    return s;
}

Stroke line(QPointF from, QPointF to, const QColor &color, double width)
{
    Stroke s;
    s.path.moveTo(from);
    s.path.lineTo(to);
    s.color = color;
    s.width = width;
    return s;
}

// Three frames on a cream page: a red box that stays, and a second box that changes colour and place.
void fillSample(Document *doc)
{
    doc->setPage({400, 300}, Cream);
    doc->strokes() = {box({20, 20, 100, 100}, Red), box({200, 50, 80, 80}, Green)};
    doc->addFrame(false);
    doc->strokes() = {box({20, 20, 100, 100}, Red), box({220, 150, 80, 80}, Blue)};
    doc->addFrame(false);
    doc->strokes() = {box({20, 20, 100, 100}, Red)};
    doc->setHold(1, 3);
    doc->setFps(10);
}

QVector<QImage> readFrames(const QString &path, QVector<int> *delays = nullptr)
{
    QImageReader reader(path);
    QVector<QImage> frames;
    for (QImage image = reader.read(); !image.isNull(); image = reader.read()) {
        frames.append(image.convertToFormat(QImage::Format_ARGB32));
        if (delays)
            delays->append(reader.nextImageDelay());
    }
    return frames;
}

// Where each picture of a GIF sits on its canvas, found by walking the file's blocks.
QVector<QRect> pictureAreas(const QString &path)
{
    QFile file(path);
    file.open(QIODevice::ReadOnly);
    const QByteArray gif = file.readAll();
    const auto u16 = [&gif](int at) { return uchar(gif[at]) | uchar(gif[at + 1]) << 8; };
    QVector<QRect> areas;
    int at = 13 + 3 * (2 << (gif[10] & 7));                // the header and the shared colour table
    while (at < gif.size() && uchar(gif[at]) != 0x3B) {
        if (uchar(gif[at]) == 0x2C) {
            areas.append(QRect(u16(at + 1), u16(at + 3), u16(at + 5), u16(at + 7)));
            at += 11;                                      // the picture's header and its code size
        } else {
            at += 2;                                       // an extension and its kind
        }
        while (gif[at] != 0)                               // data blocks, each led by its length
            at += 1 + uchar(gif[at]);
        ++at;
    }
    return areas;
}

// Keeps a copy of an exported file next to the screenshots, for looking at by hand.
void keep(const QString &path)
{
    const QString shots = qEnvironmentVariable("DRIFTLINE_SHOTS");
    if (shots.isEmpty())
        return;
    const QString copy = shots + "/export-" + QFileInfo(path).fileName();
    QFile::remove(copy);
    QFile::copy(path, copy);
}

quint32 u32(const QByteArray &data, int at)
{
    return qFromLittleEndian<quint32>(data.constData() + at);
}

bool closeTo(const QColor &a, const QColor &b, int slack)
{
    return std::abs(a.red() - b.red()) <= slack && std::abs(a.green() - b.green()) <= slack
           && std::abs(a.blue() - b.blue()) <= slack;
}

} // namespace

class ExportTests : public QObject {
    Q_OBJECT
private slots:
    void renderShowsVisibleLayers()
    {
        Document doc;
        fillSample(&doc);
        doc.addLayer("Top");
        doc.strokes() = {box({300, 200, 50, 50}, Blue)};
        QImage image = renderFrame(doc, 0, {800, 600}, false);
        QCOMPARE(image.size(), QSize(800, 600));
        QCOMPARE(image.pixelColor(100, 100), Red);         // page point (50, 50) at twice the size
        QCOMPARE(image.pixelColor(480, 200), Green);
        QCOMPARE(image.pixelColor(700, 20), Cream);
        QCOMPARE(image.pixelColor(650, 450), Cream);       // the top layer's box is on the last frame only
        QCOMPARE(renderFrame(doc, 2, {800, 600}, false).pixelColor(650, 450), Blue);
        doc.setLayerVisible(1, false);
        QCOMPARE(renderFrame(doc, 2, {800, 600}, false).pixelColor(650, 450), Cream);

        image = renderFrame(doc, 1, {400, 300}, true);
        QCOMPARE(image.pixelColor(350, 20).alpha(), 0);
        QCOMPARE(image.pixelColor(260, 190), Blue);
    }

    void gifRoundTrip()
    {
        Document doc;
        fillSample(&doc);
        QTemporaryDir dir;
        const QString path = dir.filePath("out.gif");
        QString error;
        QVERIFY2(exportAs(ExportKind::Gif, doc, 0, path, {}, &error), qPrintable(error));

        QImageReader reader(path);
        QCOMPARE(reader.format(), QByteArray("gif"));
        QCOMPARE(reader.size(), QSize(400, 300));
        QCOMPARE(reader.imageCount(), 3);
        QCOMPARE(reader.loopCount(), -1);                  // for ever
        QVector<int> delays;
        const QVector<QImage> frames = readFrames(path, &delays);
        QCOMPARE(frames.size(), 3);
        QCOMPARE(delays, (QVector<int>{100, 300, 100}));   // 10 a second, the middle frame held for 3
        for (const QImage &frame : frames) {
            QCOMPARE(frame.size(), QSize(400, 300));
            QCOMPARE(frame.pixelColor(50, 50), Red);       // flat colours come back exactly
            QCOMPARE(frame.pixelColor(380, 10), Cream);
        }
        QCOMPARE(frames[0].pixelColor(240, 90), Green);
        QCOMPARE(frames[1].pixelColor(240, 90), Cream);    // only the changed part is stored, and it still clears
        QCOMPARE(frames[1].pixelColor(260, 190), Blue);
        QCOMPARE(frames[2].pixelColor(260, 190), Cream);
    }

    void gifStoresOnlyWhatChanged()
    {
        Document doc;
        fillSample(&doc);
        doc.addFrame(true);                                // a fourth frame, the same as the third
        QTemporaryDir dir;
        QString error;
        QVERIFY2(exportGif(doc, dir.filePath("out.gif"), {}, &error), qPrintable(error));
        QCOMPARE(pictureAreas(dir.filePath("out.gif")),
                 (QVector<QRect>{{0, 0, 400, 300}, {200, 50, 100, 180}, {220, 150, 80, 80}, {0, 0, 1, 1}}));
        const QVector<QImage> frames = readFrames(dir.filePath("out.gif"));
        QCOMPARE(frames.size(), 4);
        QCOMPARE(frames[3], frames[2]);
        QCOMPARE(frames[3].pixelColor(50, 50), Red);

        // See-through frames are wiped between pictures, so they are stored whole.
        ExportOptions clear;
        clear.transparent = true;
        QVERIFY2(exportGif(doc, dir.filePath("clear.gif"), clear, &error), qPrintable(error));
        QCOMPARE(pictureAreas(dir.filePath("clear.gif")), QVector<QRect>(4, QRect(0, 0, 400, 300)));
    }

    void gifDelaysKeepTheTotalLength()
    {
        Document doc;
        for (int i = 1; i < 30; ++i)
            doc.addFrame(false);
        doc.setFps(12);                                    // 8.33 hundredths each: not a whole number
        QVector<int> delays = gifDelays(doc);
        QCOMPARE(delays.size(), 30);
        QCOMPARE(std::accumulate(delays.begin(), delays.end(), 0), 250);
        for (int d : std::as_const(delays))
            QVERIFY(d == 8 || d == 9);

        doc.setFps(24);
        doc.setHold(4, 7);
        delays = gifDelays(doc);
        QCOMPARE(std::accumulate(delays.begin(), delays.end(), 0), 150);   // 36 ticks at 24 a second
        QVERIFY(delays[4] == 29 || delays[4] == 30);
    }

    void gifAt60FramesASecondKeepsItsLength()
    {
        Document doc;
        doc.setPage({100, 100}, Cream);
        for (int f = 0; f < 60; ++f) {
            if (f)
                doc.addFrame(false);
            doc.strokes() = {box({double(f), 10, 20, 20}, Red)};
        }
        doc.setFps(60);
        QTemporaryDir dir;
        QString error;
        QVERIFY2(exportGif(doc, dir.filePath("fast.gif"), {}, &error), qPrintable(error));
        QVector<int> delays;
        const QVector<QImage> frames = readFrames(dir.filePath("fast.gif"), &delays);
        QCOMPARE(std::accumulate(delays.begin(), delays.end(), 0), 1000);   // one second, not 1.2
        for (int d : std::as_const(delays))
            QVERIFY(d >= 20);                              // players slow anything quicker right down
        QCOMPARE(frames.size(), delays.size());
        QVERIFY(frames.size() < 60 && frames.size() >= 45);
        QCOMPARE(frames.last().pixelColor(70, 20), Red);   // the last picture is always there
    }

    void gifKeepsFlatColoursAmongMany()
    {
        Document doc;
        fillSample(&doc);
        doc.setCurrent(0);
        Stroke sky = box({0, 200, 400, 100}, Qt::black);
        QLinearGradient fade(0, 0, 400, 0);
        fade.setColorAt(0, QColor(255, 120, 0));
        fade.setColorAt(0.5, QColor(250, 250, 90));
        fade.setColorAt(1, QColor(20, 40, 160));
        sky.brush = fade;
        doc.strokes().append(sky);
        doc.strokes().append(line({150, 20}, {190, 180}, QColor(30, 34, 42), 6));   // soft edges: more colours
        const QColor purple(150, 60, 200);
        doc.strokes().append(box({330, 150, 6, 6}, purple));                        // a detail in one frame only

        QTemporaryDir dir;
        QString error;
        QVERIFY2(exportGif(doc, dir.filePath("many.gif"), {}, &error), qPrintable(error));
        keep(dir.filePath("many.gif"));
        const QVector<QImage> frames = readFrames(dir.filePath("many.gif"));
        const QImage truth = renderFrame(doc, 0, {400, 300}, false);
        QCOMPARE(frames[0].pixelColor(50, 50), Red);
        QCOMPARE(frames[0].pixelColor(240, 90), Green);
        QCOMPARE(frames[0].pixelColor(380, 10), Cream);
        QCOMPARE(frames[1].pixelColor(260, 190), Blue);
        QCOMPARE(frames[0].pixelColor(333, 153), purple);
        for (int x = 5; x < 400; x += 10)
            QVERIFY2(closeTo(frames[0].pixelColor(x, 250), truth.pixelColor(x, 250), 12),
                     qPrintable(QString::number(x)));
    }

    void gifSeeThroughBackground()
    {
        Document doc;
        fillSample(&doc);
        QTemporaryDir dir;
        QString error;
        ExportOptions options;
        options.transparent = true;
        options.percent = 50;
        QVERIFY2(exportGif(doc, dir.filePath("clear.gif"), options, &error), qPrintable(error));
        keep(dir.filePath("clear.gif"));
        const QVector<QImage> frames = readFrames(dir.filePath("clear.gif"));
        QCOMPARE(frames.size(), 3);
        QCOMPARE(frames[0].size(), QSize(200, 150));
        QCOMPARE(frames[0].pixelColor(190, 5).alpha(), 0);
        QCOMPARE(frames[0].pixelColor(25, 25), Red);
        QCOMPARE(frames[0].pixelColor(120, 45), Green);
        QCOMPARE(frames[1].pixelColor(120, 45).alpha(), 0);    // the green box is gone, not left behind
        QCOMPARE(frames[1].pixelColor(130, 95), Blue);
    }

    void gifOfABlankSeeThroughPage()
    {
        Document doc;
        QTemporaryDir dir;
        QString error;
        ExportOptions clear;
        clear.transparent = true;
        QVERIFY2(exportGif(doc, dir.filePath("blank.gif"), clear, &error), qPrintable(error));
        const QVector<QImage> frames = readFrames(dir.filePath("blank.gif"));
        QCOMPARE(frames.size(), 1);
        QCOMPARE(frames[0].size(), QSize(800, 600));
        QCOMPARE(frames[0].pixelColor(400, 300).alpha(), 0);
    }

    // Speckled pictures fill the LZW dictionary again and again, at every code width.
    void gifPackingSurvivesNoise_data()
    {
        QTest::addColumn<int>("colors");
        QTest::newRow("2 colours") << 2;
        QTest::newRow("5 colours") << 5;
        QTest::newRow("16 colours") << 16;
        QTest::newRow("256 colours") << 256;
    }
    void gifPackingSurvivesNoise()
    {
        QFETCH(int, colors);
        QVector<QRgb> palette;
        for (int i = 0; i < colors; ++i)
            palette.append(qRgb(i, 255 - i, i * 7 % 256));
        const QSize size(301, 211);
        QRandomGenerator random(colors);
        QByteArray noise(size.width() * size.height(), '\0'), stripes = noise;
        for (int i = 0; i < noise.size(); ++i) {
            noise[i] = char(random.bounded(colors));
            stripes[i] = char(i / 7 % colors);
        }
        QTemporaryDir dir;
        QString error;
        GifWriter gif;
        QVERIFY(gif.open(dir.filePath("noise.gif"), size, palette, -1, &error));
        gif.addFrame(noise, 5);
        gif.addFrame(stripes, 5);
        gif.addFrame(stripes, 5);      // nothing changed: still a frame
        QVERIFY(gif.close(&error));
        const QVector<QImage> frames = readFrames(dir.filePath("noise.gif"));
        QCOMPARE(frames.size(), 3);
        for (int y = 0; y < size.height(); ++y) {
            for (int x = 0; x < size.width(); ++x) {
                const int i = y * size.width() + x;
                if (frames[0].pixel(x, y) != palette[uchar(noise[i])]
                    || frames[1].pixel(x, y) != palette[uchar(stripes[i])]
                    || frames[2].pixel(x, y) != frames[1].pixel(x, y))
                    QFAIL(qPrintable(QString("wrong pixel at %1, %2").arg(x).arg(y)));
            }
        }
    }

    void gifOfALongAnimationIsQuick()
    {
        Document doc;
        doc.setPage({800, 600}, Cream);
        for (int f = 0; f < 100; ++f) {
            if (f)
                doc.addFrame(false);
            doc.strokes() = {box({20, 20, 200, 200}, Red), box({100.0 + f * 5, 300, 120, 120}, Blue),
                             line({50, 500}, {750.0 - f * 3, 450}, QColor(30, 34, 42), 5)};
        }
        QTemporaryDir dir;
        QString error;
        QElapsedTimer timer;
        timer.start();
        QVERIFY2(exportGif(doc, dir.filePath("long.gif"), {}, &error), qPrintable(error));
        const qint64 took = timer.elapsed();
        qInfo("100 frames at 800 x 600: %lld ms, %lld KB", took, QFileInfo(dir.filePath("long.gif")).size() / 1024);
        keep(dir.filePath("long.gif"));
        QVERIFY2(took < 6000, qPrintable(QString("took %1 ms").arg(took)));
        QImageReader reader(dir.filePath("long.gif"));
        QCOMPARE(reader.imageCount(), 100);
        QVector<QImage> frames = readFrames(dir.filePath("long.gif"));
        QCOMPARE(frames[99].pixelColor(100 + 99 * 5 + 60, 360), Blue);
        QCOMPARE(frames[99].pixelColor(160, 360), Cream);
    }

    void videoIsAWellFormedAvi()
    {
        Document doc;
        fillSample(&doc);
        doc.setPage({401, 300}, Cream);                    // odd sizes are rounded up to even for video
        QTemporaryDir dir;
        const QString path = dir.filePath("out.avi");
        QString error;
        QVERIFY2(exportAs(ExportKind::Video, doc, 0, path, {}, &error), qPrintable(error));
        keep(path);
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray avi = file.readAll();
        const int frames = 5;                              // 1 + 3 + 1 ticks

        QCOMPARE(avi.mid(0, 4), QByteArray("RIFF"));
        QCOMPARE(u32(avi, 4), quint32(avi.size() - 8));
        QCOMPARE(avi.mid(8, 4), QByteArray("AVI "));
        QCOMPARE(avi.mid(12, 4), QByteArray("LIST"));
        const int hdrlEnd = 20 + int(u32(avi, 16));
        QCOMPARE(avi.mid(20, 4), QByteArray("hdrl"));
        QCOMPARE(avi.mid(24, 4), QByteArray("avih"));
        QCOMPARE(u32(avi, 28), 56u);
        QCOMPARE(u32(avi, 32), 100000u);                   // microseconds per frame at 10 a second
        QCOMPARE(u32(avi, 44), 0x10u);                     // has an index
        QCOMPARE(u32(avi, 48), quint32(frames));
        QCOMPARE(u32(avi, 56), 1u);                        // one stream
        QCOMPARE(u32(avi, 64), 402u);
        QCOMPARE(u32(avi, 68), 300u);
        QCOMPARE(avi.mid(88, 4), QByteArray("LIST"));
        QCOMPARE(88 + 8 + int(u32(avi, 92)), hdrlEnd);
        QCOMPARE(avi.mid(96, 8), QByteArray("strlstrh"));
        QCOMPARE(u32(avi, 104), 56u);
        QCOMPARE(avi.mid(108, 8), QByteArray("vidsMJPG"));
        QCOMPARE(u32(avi, 128), 1u);                       // scale
        QCOMPARE(u32(avi, 132), 10u);                      // rate
        QCOMPARE(u32(avi, 140), quint32(frames));          // length
        QCOMPARE(avi.mid(164, 4), QByteArray("strf"));
        QCOMPARE(u32(avi, 168), 40u);
        QCOMPARE(u32(avi, 172), 40u);
        QCOMPARE(u32(avi, 176), 402u);
        QCOMPARE(u32(avi, 180), 300u);
        QCOMPARE(avi.mid(188, 4), QByteArray("MJPG"));
        QCOMPARE(hdrlEnd, 212);

        QCOMPARE(avi.mid(212, 4), QByteArray("LIST"));
        QCOMPARE(avi.mid(220, 4), QByteArray("movi"));
        const int moviEnd = 220 + int(u32(avi, 216));
        QVector<int> starts;
        quint32 biggest = 0;
        for (int at = 224; at < moviEnd;) {
            QCOMPARE(avi.mid(at, 4), QByteArray("00dc"));
            QCOMPARE(at % 2, 0);
            starts.append(at);
            biggest = std::max(biggest, u32(avi, at + 4));
            at += 8 + int(u32(avi, at + 4) + (u32(avi, at + 4) & 1));
        }
        QCOMPARE(starts.size(), frames);
        QCOMPARE(u32(avi, 60), biggest);                   // suggested buffer size
        QCOMPARE(avi.mid(moviEnd, 4), QByteArray("idx1"));
        QCOMPARE(u32(avi, moviEnd + 4), quint32(frames * 16));
        QCOMPARE(moviEnd + 8 + frames * 16, int(avi.size()));
        for (int i = 0; i < frames; ++i) {
            const int entry = moviEnd + 8 + i * 16;
            QCOMPARE(avi.mid(entry, 4), QByteArray("00dc"));
            QCOMPARE(u32(avi, entry + 4), 0x10u);          // every frame is a whole picture
            QCOMPARE(220 + int(u32(avi, entry + 8)), starts[i]);
            QCOMPARE(u32(avi, entry + 12), u32(avi, starts[i] + 4));
        }

        const auto picture = [&](int i) {
            return QImage::fromData(avi.mid(starts[i] + 8, int(u32(avi, starts[i] + 4))), "JPG");
        };
        const QImage first = picture(0);
        QCOMPARE(first.size(), QSize(402, 300));
        QVERIFY(closeTo(first.pixelColor(60, 60), Red, 12));
        QVERIFY(closeTo(first.pixelColor(240, 90), Green, 12));
        QVERIFY(closeTo(picture(2).pixelColor(260, 190), Blue, 12));   // the held frame, repeated
        QVERIFY(closeTo(picture(3).pixelColor(260, 190), Blue, 12));
        QVERIFY(closeTo(picture(4).pixelColor(260, 190), Cream, 12));
    }

    void picturesOfOneFrameAndOfEveryFrame()
    {
        Document doc;
        fillSample(&doc);
        QTemporaryDir dir;
        QString error;
        ExportOptions half;
        half.percent = 50;
        QVERIFY2(exportAs(ExportKind::Picture, doc, 1, dir.filePath("one.png"), half, &error), qPrintable(error));
        const QImage one(dir.filePath("one.png"));
        QCOMPARE(one.size(), QSize(200, 150));
        QCOMPARE(one.pixelColor(130, 95), Blue);
        QCOMPARE(one.pixelColor(190, 5), Cream);

        ExportOptions clear;
        clear.transparent = true;
        int calls = 0;
        QVERIFY2(exportAs(ExportKind::Pictures, doc, 0, dir.filePath("all.png"), clear, &error,
                          [&calls](int, int total) { ++calls; return total == 3; }), qPrintable(error));
        QCOMPARE(calls, 3);
        QCOMPARE(QDir(dir.path()).entryList({"all*"}, QDir::Files, QDir::Name),
                 (QStringList{"all-0001.png", "all-0002.png", "all-0003.png"}));
        const QImage second(dir.filePath("all-0002.png"));
        QCOMPARE(second.size(), QSize(400, 300));
        QCOMPARE(second.pixelColor(260, 190), Blue);
        QCOMPARE(second.pixelColor(380, 10).alpha(), 0);
        QCOMPARE(QImage(dir.filePath("all-0003.png")).pixelColor(260, 190).alpha(), 0);
    }

    void sheetHoldsEveryFrame()
    {
        Document doc;
        fillSample(&doc);
        for (int f = 3; f < 5; ++f)
            doc.addFrame(true);                            // five frames: three across, two down
        QCOMPARE(sheetGrid(doc), QSize(3, 2));
        QTemporaryDir dir;
        QString error;
        ExportOptions half;
        half.percent = 50;
        QVERIFY2(exportAs(ExportKind::Sheet, doc, 0, dir.filePath("sheet.png"), half, &error), qPrintable(error));
        const QImage sheet(dir.filePath("sheet.png"));
        QCOMPARE(sheet.size(), QSize(600, 300));
        QCOMPARE(sheet.size(), sheetSize(doc, 50));
        QCOMPARE(sheet.pixelColor(120, 45), Green);                // frame 1, top left
        QCOMPARE(sheet.pixelColor(200 + 130, 95), Blue);           // frame 2, beside it
        QCOMPARE(sheet.pixelColor(200 + 120, 45), Cream);
        QCOMPARE(sheet.pixelColor(400 + 25, 25), Red);             // frame 3
        QCOMPARE(sheet.pixelColor(200 + 25, 150 + 25), Red);       // frame 5, on the second row
        QCOMPARE(sheet.pixelColor(400 + 25, 150 + 25), Cream);     // the unused place is plain page

        half.transparent = true;
        QVERIFY2(exportSheet(doc, dir.filePath("clear.png"), half, &error), qPrintable(error));
        const QImage clear(dir.filePath("clear.png"));
        QCOMPARE(clear.pixelColor(120, 45), Green);
        QCOMPARE(clear.pixelColor(200 + 120, 45).alpha(), 0);
        QCOMPARE(clear.pixelColor(400 + 25, 150 + 25).alpha(), 0);
    }

    void svgFadesGradientsAsThePageDoes()
    {
        Document doc;
        Stroke s = box({0, 0, 100, 100}, Red);
        QLinearGradient g(0, 0, 100, 0);
        g.setColorAt(0, QColor(255, 0, 0));
        g.setColorAt(0.5, QColor(0, 0, 255, 0));    // hidden blue: the red must not turn purple on its way out
        g.setColorAt(1, QColor(0, 255, 0, 100));
        s.brush = QBrush(g);
        doc.strokes() = {s};
        QByteArray svg = svgOfFrame(doc, 0, true);
        QVERIFY(!svg.contains("#0000ff"));
        QVERIFY(svg.contains("stop-color=\"#ff0000\" stop-opacity=\"0\""));
        QVERIFY(svg.contains("stop-color=\"#00ff00\" stop-opacity=\"0\""));

        // Partly see-through at both ends: the solid red counts for more than the faint blue.
        g.setStops({{0, QColor(255, 0, 0)}, {1, QColor(0, 0, 255, 51)}});
        doc.strokes()[0].brush = QBrush(g);
        svg = svgOfFrame(doc, 0, true);
        QVERIFY(svg.contains("offset=\"0.5\" stop-color=\"#d5002b\" stop-opacity=\"0.6\""));
    }

    void svgDescribesEveryShape()
    {
        Document doc;
        doc.setPage({400, 300}, Cream);
        Stroke ring = box({20, 20, 100, 100}, QColor(220, 40, 40, 128));
        ring.path.addRect(50, 50, 40, 40);                 // a hole
        Stroke sky = box({0, 200, 400, 100}, Qt::black);
        QLinearGradient fade(0, 0, 100, 0);
        fade.setColorAt(0, QColor(255, 120, 0));
        fade.setColorAt(1, QColor(20, 40, 160, 51));
        fade.setSpread(QGradient::ReflectSpread);
        sky.brush = fade;
        sky.brush.setTransform(QTransform(2, 0, 0, 1, 30, 200));
        Stroke sun = box({300, 20, 60, 60}, Qt::black);
        QRadialGradient glow({330, 50}, 30, {320, 40});
        glow.setColorAt(0, Qt::white);
        glow.setColorAt(1, QColor(255, 200, 0));
        sun.brush = glow;
        Stroke tiles = box({150, 100, 64, 64}, Qt::black);
        QImage tile(8, 8, QImage::Format_ARGB32);
        tile.fill(Green);
        tile.setPixelColor(3, 3, Blue);
        tiles.brush = QBrush(tile);
        Stroke curve = line({10, 280}, {60, 280}, Blue, 4.5);
        curve.path.cubicTo(80, 250, 100, 250, 120, 280);
        doc.strokes() = {ring, sky, sun, tiles, curve};
        doc.addLayer("Hidden");
        doc.strokes() = {box({0, 0, 10, 10}, Blue)};
        doc.setLayerVisible(1, false);

        QXmlStreamReader xml(svgOfFrame(doc, 0, true));
        QVector<QXmlStreamAttributes> paths, stops;
        QXmlStreamAttributes root, page, linear, radial, pattern, image;
        while (!xml.atEnd()) {
            if (xml.readNext() != QXmlStreamReader::StartElement)
                continue;
            QCOMPARE(xml.namespaceUri().toString(), QString("http://www.w3.org/2000/svg"));
            const QString name = xml.name().toString();
            const QXmlStreamAttributes a = xml.attributes();
            if (name == "svg") root = a;
            else if (name == "rect") page = a;
            else if (name == "path") paths.append(a);
            else if (name == "stop") stops.append(a);
            else if (name == "linearGradient") linear = a;
            else if (name == "radialGradient") radial = a;
            else if (name == "pattern") pattern = a;
            else if (name == "image") image = a;
        }
        QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
        QCOMPARE(root.value("viewBox").toString(), QString("0 0 400 300"));
        QCOMPARE(root.value("width").toString(), QString("400"));
        QCOMPARE(page.value("fill").toString(), QString("#faf4e6"));
        QCOMPARE(paths.size(), 5);                         // nothing from the hidden layer

        QCOMPARE(paths[0].value("fill").toString(), QString("#dc2828"));
        QCOMPARE(paths[0].value("fill-opacity").toString(), QString("0.502"));
        QCOMPARE(paths[0].value("fill-rule").toString(), QString("evenodd"));
        QCOMPARE(paths[0].value("d").toString(),
                 QString("M20 20 L120 20 L120 120 L20 120 L20 20 Z M50 50 L90 50 L90 90 L50 90 L50 50 Z"));
        QVERIFY(!paths[0].hasAttribute("stroke"));

        QCOMPARE(paths[1].value("fill").toString(), QString("url(#%1)").arg(linear.value("id").toString()));
        QCOMPARE(linear.value("gradientUnits").toString(), QString("userSpaceOnUse"));
        QCOMPARE(linear.value("x2").toString(), QString("100"));
        QCOMPARE(linear.value("gradientTransform").toString(), QString("matrix(2 0 0 1 30 200)"));
        QCOMPARE(linear.value("spreadMethod").toString(), QString("reflect"));
        QCOMPARE(stops.size(), 19);                        // the fading blend is spelled out in 17
        QCOMPARE(stops[0].value("offset").toString(), QString("0"));
        QCOMPARE(stops[0].value("stop-color").toString(), QString("#ff7800"));
        QCOMPARE(stops[16].value("stop-color").toString(), QString("#1428a0"));
        QCOMPARE(stops[16].value("stop-opacity").toString(), QString("0.2"));

        QCOMPARE(paths[2].value("fill").toString(), QString("url(#%1)").arg(radial.value("id").toString()));
        QCOMPARE(radial.value("cx").toString(), QString("330"));
        QCOMPARE(radial.value("r").toString(), QString("30"));
        QCOMPARE(radial.value("fx").toString(), QString("320"));
        QCOMPARE(stops[18].value("stop-color").toString(), QString("#ffc800"));
        QVERIFY(linear.value("id") != radial.value("id"));

        QCOMPARE(paths[3].value("fill").toString(), QString("url(#%1)").arg(pattern.value("id").toString()));
        QCOMPARE(pattern.value("width").toString(), QString("8"));
        const QString href = image.value("http://www.w3.org/1999/xlink", "href").toString();
        QVERIFY(href.startsWith("data:image/png;base64,"));
        const QImage inside = QImage::fromData(QByteArray::fromBase64(href.mid(22).toLatin1()), "PNG");
        QCOMPARE(inside.size(), QSize(8, 8));
        QCOMPARE(inside.pixelColor(3, 3), Blue);

        QCOMPARE(paths[4].value("fill").toString(), QString("none"));
        QCOMPARE(paths[4].value("stroke").toString(), QString("#2850d2"));
        QCOMPARE(paths[4].value("stroke-width").toString(), QString("4.5"));
        QCOMPARE(paths[4].value("stroke-linecap").toString(), QString("round"));
        QCOMPARE(paths[4].value("stroke-linejoin").toString(), QString("round"));
        QCOMPARE(paths[4].value("d").toString(), QString("M10 280 L60 280 C80 250 100 250 120 280"));

        // Without the page colour there is no rectangle, and the file is what exportAs writes.
        QTemporaryDir dir;
        QString error;
        ExportOptions clear;
        clear.transparent = true;
        QVERIFY2(exportAs(ExportKind::Svg, doc, 0, dir.filePath("out.svg"), clear, &error), qPrintable(error));
        QVERIFY(exportSvg(doc, 0, dir.filePath("page.svg"), {}, &error));
        keep(dir.filePath("page.svg"));
        QFile file(dir.filePath("out.svg"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray saved = file.readAll();
        QCOMPARE(saved, svgOfFrame(doc, 0, false));
        QVERIFY(!saved.contains("<rect"));
        QVERIFY(saved.contains("<path"));
    }

    void tooBigIsRefusedKindly()
    {
        Document doc;
        doc.setPage({2500, 300}, Cream);
        ExportOptions huge;
        huge.percent = 400;
        QTemporaryDir dir;
        for (ExportKind kind : {ExportKind::Gif, ExportKind::Video, ExportKind::Picture, ExportKind::Pictures,
                                ExportKind::Sheet}) {
            QString error;
            QVERIFY(!exportAs(kind, doc, 0, dir.filePath("big.out"), huge, &error));
            QVERIFY2(error.contains("10000") && error.contains("smaller size"), qPrintable(error));
        }
        QVERIFY(QDir(dir.path()).isEmpty());
    }

    void stoppingKeepsWhatWasThere()
    {
        Document doc;
        fillSample(&doc);
        QTemporaryDir dir;
        for (ExportKind kind : {ExportKind::Gif, ExportKind::Video, ExportKind::Sheet}) {
            const QString path = dir.filePath("old.file");
            QFile old(path);
            QVERIFY(old.open(QIODevice::WriteOnly));
            old.write("precious");
            old.close();
            QString error = "x";
            // Stop on the last step, when nearly everything has been written.
            QVERIFY(!exportAs(kind, doc, 0, path, {}, &error, [](int done, int total) { return done < total - 1; }));
            QVERIFY(error.isEmpty());
            QVERIFY(old.open(QIODevice::ReadOnly));
            QCOMPARE(old.readAll(), QByteArray("precious"));
            old.close();
            QCOMPARE(QDir(dir.path()).entryList(QDir::Files).size(), 1);
        }
    }

    void failingToSaveSaysWhy()
    {
        Document doc;
        QTemporaryDir dir;
        const QString nowhere = dir.filePath("no/such/folder/out");
        for (ExportKind kind : {ExportKind::Gif, ExportKind::Video, ExportKind::Picture, ExportKind::Pictures,
                                ExportKind::Sheet, ExportKind::Svg}) {
            QString error;
            QVERIFY(!exportAs(kind, doc, 0, nowhere, {}, &error));
            QVERIFY(error.startsWith("Couldn't save"));
        }
    }
};
DRIFT_TEST(ExportTests)

class ExportDialogTests : public GuiTest {
    Q_OBJECT
private slots:
    void offersEveryKindInPlainWords()
    {
        QSettings().remove("export");
        ExportDialog dialog(doc, window.get());
        QStringList labels;
        for (const QRadioButton *b : dialog.findChildren<QRadioButton *>())
            labels.append(b->text());
        const auto video = [](const QString &name, VideoFormat format) {
            return canMakeVideo(format) ? name : name + " - needs ffmpeg";
        };
        QCOMPARE(labels, (QStringList{"Animated GIF", video("Video (MP4)", VideoFormat::Mp4),
                                      video("Video for web pages (WebM)", VideoFormat::WebM), "Video (AVI)",
                                      "A picture of this frame (PNG)", "A picture of every frame (PNG)",
                                      "Every frame on one picture (PNG sprite sheet)",
                                      "A vector picture of this frame (SVG)",
                                      "The whole animation as a vector picture (animated SVG)"}));
        QCOMPARE(dialog.kind(), ExportKind::Gif);
        QCOMPARE(dialog.options().percent, 100);
        QVERIFY(!dialog.options().transparent);

        const QComboBox *size = dialog.findChild<QComboBox *>();
        QCOMPARE(size->count(), 4);
        QVERIFY2(size->itemText(0).contains("400 \u00D7 300 pixels"), qPrintable(size->itemText(0)));
        QVERIFY(size->itemText(3).contains("3200 \u00D7 2400 pixels"));
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        if (!shots.isEmpty())
            dialog.grab().save(shots + "/export-dialog.png");
    }

    void optionsFollowTheKind()
    {
        QSettings().remove("export");
        ExportDialog dialog(doc, window.get());
        QCheckBox *clear = dialog.findChild<QCheckBox *>();
        QComboBox *size = dialog.findChild<QComboBox *>();
        QCOMPARE(clear->text(), QString("See-through background"));
        clear->setChecked(true);
        QVERIFY(dialog.options().transparent);

        dialog.findChildren<QRadioButton *>()[3]->click();     // video: no see-through
        QCOMPARE(dialog.kind(), ExportKind::Video);
        QVERIFY(!clear->isEnabled());
        QVERIFY(!dialog.options().transparent);

        dialog.setKind(ExportKind::Svg);                       // shapes have no pixel size
        QVERIFY(clear->isEnabled() && !size->isEnabled());
        QVERIFY(dialog.options().transparent);
        dialog.setKind(ExportKind::Pictures);
        QVERIFY(size->isEnabled());
        size->setCurrentIndex(2);
        QCOMPARE(dialog.options().percent, 200);
    }

    void refusesSizesThatAreTooBig()
    {
        QSettings().remove("export");
        doc->setPage({2500, 600}, Qt::white);
        ExportDialog dialog(doc, window.get());
        QPushButton *go = nullptr;
        for (QPushButton *b : dialog.findChildren<QPushButton *>())
            if (b->text().startsWith("Choose"))
                go = b;
        QVERIFY(go && go->isEnabled());
        dialog.setOptions({400, false});
        QVERIFY(!go->isEnabled());
        QVERIFY(dialog.problem().contains("10000 x 2400") && dialog.problem().contains("smaller size"));
        bool shown = false;
        for (const QLabel *label : dialog.findChildren<QLabel *>())
            shown = shown || label->text() == dialog.problem();
        QVERIFY(shown);
        dialog.accept();                                       // even if asked, it will not go ahead
        QCOMPARE(dialog.result(), int(QDialog::Rejected));
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        if (!shots.isEmpty())
            dialog.grab().save(shots + "/export-too-big.png");

        dialog.setKind(ExportKind::Svg);                       // but shapes are fine at any size
        QVERIFY(go->isEnabled());
        dialog.setKind(ExportKind::Gif);
        dialog.setOptions({200, false});
        QVERIFY(go->isEnabled());
    }

    void remembersTheLastChoices()
    {
        QSettings().remove("export");
        {
            ExportDialog dialog(doc, window.get());
            dialog.setKind(ExportKind::Pictures);
            dialog.setOptions({200, true});
            dialog.accept();
            QCOMPARE(dialog.result(), int(QDialog::Accepted));
        }
        ExportDialog again(doc, window.get());
        QCOMPARE(again.kind(), ExportKind::Pictures);
        QCOMPARE(again.options().percent, 200);
        QVERIFY(again.options().transparent);
    }

    void cancellingAsksForNothingMore()
    {
        QSettings().remove("export");
        QTimer closer;      // presses Cancel once the dialog is up
        connect(&closer, &QTimer::timeout, [] {
            if (QWidget *dialog = QApplication::activeModalWidget())
                dialog->close();
        });
        closer.start(50);
        showExportDialog(window.get(), doc, 0);
        QVERIFY(!QSettings().contains("export/kind"));     // nothing chosen, nothing remembered
        QVERIFY(!doc->isModified());
    }
};
DRIFT_TEST(ExportDialogTests)
#include "test_export.moc"
