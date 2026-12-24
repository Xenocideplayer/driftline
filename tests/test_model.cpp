// Line styles, tweens, symbols, sounds and retypeable words: the model, the painting and the files.
#include "harness.h"
#include "render.h"
#include "svgwriter.h"

#include <QFile>
#include <QTemporaryDir>

namespace {

Stroke line(QPointF from, QPointF to, const QColor &color, double width)
{
    Stroke s;
    s.path.moveTo(from);
    s.path.lineTo(to);
    s.color = color;
    s.width = width;
    return s;
}

Stroke block(const QRectF &r, const QColor &color)
{
    Stroke s;
    s.path.addRect(r);
    s.fill = true;
    s.color = color;
    return s;
}

void put(Document *doc, const Frame &shapes)
{
    doc->checkpoint();
    doc->strokes() = shapes;
    doc->commit();
}

QColor exported(const Document &doc, int x, int y)
{
    return renderFrame(doc, doc.current(), doc.page.toSize(), false).pixelColor(x, y);
}

} // namespace

class ModelTests : public GuiTest {
    Q_OBJECT
private slots:
    void aPictureIsKeptOnceHoweverOftenItIsPasted()
    {
        QImage photo(64, 48, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < photo.height(); ++y)
            for (int x = 0; x < photo.width(); ++x)
                photo.setPixelColor(x, y, QColor(x * 4, y * 5, 90, 40 + x * 3));
        Stroke box = block({10, 10, 64, 48}, Qt::gray);
        box.brush = QBrush(photo);
        put(doc, {box});
        const auto keyOf = [this](int shape) {
            return std::as_const(*doc).strokes()[shape].brush.textureImage().cacheKey();
        };
        const auto paste = [this](const QByteArray &bytes) {
            Frame shapes;
            QVector<Symbol> symbols;
            QVERIFY(Document::unpack(bytes, &shapes, &symbols));
            QCOMPARE(doc->pasteShapes(shapes, symbols), 1);
        };
        const QByteArray copied = doc->pack(std::as_const(*doc).strokes());
        paste(copied);
        paste(copied);
        QCOMPARE(keyOf(1), photo.cacheKey());
        QCOMPARE(keyOf(2), photo.cacheKey());

        // Cut, then paste on another frame: the drawing no longer shows it, but it is still the same one.
        doc->addFrame(false);
        put(doc, {});
        doc->setCurrent(0);
        put(doc, {});
        doc->setCurrent(1);
        paste(copied);
        QCOMPARE(keyOf(0), photo.cacheKey());

        // The same picture brought in afresh, and a different one of the same size.
        QImage other = photo;
        other.setPixelColor(0, 0, Qt::red);
        Stroke again = box, different = box;
        again.brush = QBrush(photo.copy());
        different.brush = QBrush(other);
        Frame arriving{again, different};
        doc->sharePictures(&arriving);
        QCOMPARE(arriving[0].brush.textureImage().cacheKey(), photo.cacheKey());
        QCOMPARE(arriving[1].brush.textureImage().cacheKey(), other.cacheKey());

        // A file holding the same picture twice, as older versions wrote, opens it once.
        QTemporaryDir dir;
        const QString file = dir.filePath("twice.drift");
        Stroke twin = box;
        twin.brush = QBrush(photo.copy());
        put(doc, {box, twin});
        QString error;
        QVERIFY2(doc->save(file, &error), qPrintable(error));
        QVERIFY2(doc->load(file, &error), qPrintable(error));
        doc->setCurrent(1);
        QCOMPARE(std::as_const(*doc).strokes().size(), 2);
        QCOMPARE(keyOf(0), keyOf(1));
    }

    void lineStylesPaintAndAreKept()
    {
        Stroke flat = line({100, 100}, {300, 100}, Qt::black, 40);
        flat.cap = Qt::FlatCap;
        Stroke square = line({100, 200}, {300, 200}, Qt::black, 40);
        square.cap = Qt::SquareCap;
        square.join = Qt::MiterJoin;
        Stroke shaded = line({100, 300}, {300, 300}, Qt::black, 40);
        QLinearGradient gradient(100, 0, 300, 0);
        gradient.setColorAt(0, Qt::red);
        gradient.setColorAt(1, Qt::blue);
        shaded.brush = QBrush(gradient);
        shaded.join = Qt::BevelJoin;
        put(doc, {flat, square, shaded});

        QCOMPARE(exported(*doc, 90, 100), QColor(Qt::white));       // a flat end stops where the line does
        QCOMPARE(exported(*doc, 90, 200), QColor(Qt::black));       // a square one goes half a width further
        QVERIFY(exported(*doc, 110, 300).red() > 200);
        QVERIFY(exported(*doc, 290, 300).blue() > 200);
        QVERIFY(pixelAt({290, 300}).blue() > 200);

        const QByteArray svg = svgOfFrame(*doc, 0, true);
        QVERIFY(svg.contains("stroke-linecap=\"butt\"") && svg.contains("stroke-linecap=\"square\""));
        QVERIFY(svg.contains("stroke-linejoin=\"miter\"") && svg.contains("stroke=\"url(#paint1)\""));

        QTemporaryDir dir;
        QString error;
        QVERIFY2(doc->save(dir.filePath("a.drift"), &error), qPrintable(error));
        Document again;
        QVERIFY2(again.load(dir.filePath("a.drift"), &error), qPrintable(error));
        QVERIFY(sameFrame(again.strokes(), doc->strokes()));
        QCOMPARE(again.strokes()[1].join, Qt::MiterJoin);
    }

    void tweensFollowTheirFrames()
    {
        doc->addFrame(false);
        doc->addFrame(false);                       // three frames, on the last
        doc->setTween(0, 0, true, 250);
        doc->setTween(0, 2, true, -30);
        QCOMPARE(doc->tween(0, 0).ease, 100);
        doc->setCurrent(0);
        doc->addFrame(true);                        // a copy takes its tween along
        QVERIFY(doc->tween(0, 1).on);
        QCOMPARE(doc->tween(0, 3).ease, -30);
        doc->moveFrame(3, 0);
        QCOMPARE(doc->tween(0, 0).ease, -30);
        doc->removeFrame();
        QVERIFY(doc->undo());
        QCOMPARE(doc->tween(0, 0).ease, -30);

        QTemporaryDir dir;
        QString error;
        QVERIFY(doc->save(dir.filePath("t.drift"), &error));
        Document again;
        QVERIFY2(again.load(dir.filePath("t.drift"), &error), qPrintable(error));
        for (int f = 0; f < doc->frameCount(); ++f) {
            QCOMPARE(again.tween(0, f).on, doc->tween(0, f).on);
            QCOMPARE(again.tween(0, f).ease, doc->tween(0, f).ease);
        }
        doc->setLayerStill(0, true);
        QVERIFY(!doc->tween(0, 0).on);
    }

    void symbolsPaintExportAndSave()
    {
        put(doc, {block({100, 100, 100, 100}, Qt::red), block({400, 400, 50, 50}, Qt::green)});
        const int id = doc->convertToSymbol({0}, "Box");
        QVERIFY(id > 0);
        QCOMPARE(doc->strokes().size(), 2);
        QVERIFY(doc->strokes()[0].isInstance());
        QCOMPARE(doc->strokes()[0].path.boundingRect(), QRectF(100, 100, 100, 100));
        QCOMPARE(exported(*doc, 150, 150), QColor(Qt::red));
        QCOMPARE(pixelAt({150, 150}), QColor(Qt::red));

        // A second copy, moved and sized; both show a change to the symbol.
        doc->checkpoint();
        doc->strokes().append(doc->instance(id, QTransform().translate(600, 150).scale(2, 2)));
        doc->commit();
        QCOMPARE(exported(*doc, 690, 240), QColor(Qt::red));
        QVERIFY(doc->setSymbolShapes(id, {block({-50, -50, 100, 100}, Qt::blue)}));
        QCOMPARE(exported(*doc, 150, 150), QColor(Qt::blue));
        QCOMPARE(pixelAt({150, 150}), QColor(Qt::blue));
        QCOMPARE(pixelAt({690, 240}), QColor(Qt::blue));
        shot("model-symbols");

        // A copy made before the symbol changed gets the right box when it is put back.
        Stroke stale = doc->instance(id, QTransform::fromTranslate(300, 300));
        stale.path = QPainterPath(QPointF(1, 1));
        doc->checkpoint();
        doc->strokes().append(stale);
        doc->commit();
        QCOMPARE(doc->strokes().last().path.boundingRect(), QRectF(250, 250, 100, 100));
        QVERIFY(doc->undo());

        // Moving a copy moves what it shows.
        const Stroke moved = transformed(doc->strokes()[0], QTransform::fromTranslate(200, 0));
        QCOMPARE(moved.path.boundingRect(), QRectF(300, 100, 100, 100));
        QCOMPARE(moved.use->place.dx(), 350.0);

        const QByteArray svg = svgOfFrame(*doc, 0, true);
        QCOMPARE(svg.count("<g transform=\"matrix("), 2);

        QTemporaryDir dir;
        QString error;
        QVERIFY2(doc->save(dir.filePath("s.drift"), &error), qPrintable(error));
        Document again;
        QVERIFY2(again.load(dir.filePath("s.drift"), &error), qPrintable(error));
        QCOMPARE(again.symbols().size(), 1);
        QCOMPARE(again.symbol(id)->name, QString("Box"));
        QVERIFY(sameFrame(again.strokes(), doc->strokes()));
        QCOMPARE(exported(again, 690, 240), QColor(Qt::blue));

        // Deleting the symbol leaves the picture as it was.
        QVERIFY(doc->removeSymbol(id));
        QVERIFY(doc->symbols().isEmpty() && !doc->strokes()[0].isInstance());
        QCOMPARE(exported(*doc, 690, 240), QColor(Qt::blue));
        QVERIFY(doc->undo());
        QVERIFY(doc->strokes()[0].isInstance());
        QCOMPARE(doc->symbols().size(), 1);
        QVERIFY(doc->breakApart(0));
        QVERIFY(!doc->strokes()[0].isInstance());
        QCOMPARE(exported(*doc, 150, 150), QColor(Qt::blue));
    }

    void symbolsNeverContainThemselves()
    {
        const int a = doc->addSymbol("A", {block({0, 0, 10, 10}, Qt::red)});
        const int b = doc->addSymbol("B", {doc->instance(a, QTransform::fromTranslate(20, 0))});
        QVERIFY(a > 0 && b > 0);
        QVERIFY(!doc->setSymbolShapes(a, {doc->instance(a)}));
        QVERIFY(!doc->setSymbolShapes(a, {doc->instance(b)}));
        QCOMPARE(doc->expanded({doc->instance(b)}).size(), 1);
        QCOMPARE(doc->expanded({doc->instance(b)})[0].path.boundingRect(), QRectF(20, 0, 10, 10));

        // A chain stops growing at the limit, from either end.
        int top = b;
        for (int i = 0; i < Document::MaxSymbolDepth + 3; ++i) {
            const int next = doc->addSymbol("deeper", {doc->instance(top)});
            if (!next)
                break;
            top = next;
        }
        QCOMPARE(doc->symbols().size(), Document::MaxSymbolDepth + 1);
        const int leaf = doc->addSymbol("leaf", {block({0, 0, 5, 5}, Qt::red)});
        QVERIFY(!doc->setSymbolShapes(a, {doc->instance(leaf)}));
        QCOMPARE(doc->symbol(a)->shapes.size(), 1);
        QVERIFY(!doc->symbol(a)->shapes[0].isInstance());

        // A library that does go round in a circle (made by hand) is cut when it comes in.
        Stroke toTwo, toOne;
        toTwo.use = QSharedPointer<const SymbolUse>::create(SymbolUse{2, {}});
        toOne.use = QSharedPointer<const SymbolUse>::create(SymbolUse{1, {}});
        Document other;
        other.adopt(QVector<Layer>(), {}, {100, 100}, Qt::white, 12,
                    {Symbol{1, "one", {toTwo}}, Symbol{2, "two", {toOne}}});
        QCOMPARE(other.symbols()[0].shapes.size() + other.symbols()[1].shapes.size(), 1);
        other.expanded({other.instance(1), other.instance(2)});
    }

    void soundsAndWordsAreKept()
    {
        QVERIFY(!doc->addSound({"empty", QByteArray(), 0, 1}));
        doc->addFrame(false);
        doc->addFrame(false);
        QVERIFY(doc->addSound({"Splash", QByteArray("RIFF\0\1\2", 7), 2, 0.5}));
        doc->setCurrent(0);
        doc->addFrame(false);
        QCOMPARE(doc->sounds()[0].start, 3);        // it stays with its frame
        doc->removeFrame();
        QCOMPARE(doc->sounds()[0].start, 2);

        Stroke word = block({10, 10, 40, 20}, Qt::black);
        word.words = QSharedPointer<const EditableText>::create(
            EditableText{"Hello", "Arial", 32, Qt::red, true, false, QTransform::fromTranslate(10, 10)});
        put(doc, {transformed(word, QTransform::fromTranslate(5, 0))});
        QCOMPARE(doc->strokes()[0].words->place.dx(), 15.0);

        QTemporaryDir dir;
        QString error;
        QVERIFY2(doc->save(dir.filePath("w.drift"), &error), qPrintable(error));
        Document again;
        QVERIFY2(again.load(dir.filePath("w.drift"), &error), qPrintable(error));
        QCOMPARE(again.sounds().size(), 1);
        QCOMPARE(again.sounds()[0].data, doc->sounds()[0].data);
        QCOMPARE(again.sounds()[0].volume, 0.5);
        again.setCurrent(doc->current());
        QVERIFY(sameFrame(again.strokes(), doc->strokes()));

        doc->removeSound(0);
        QVERIFY(doc->sounds().isEmpty() && doc->isModified());
        QVERIFY(doc->undo());
        QVERIFY(!doc->isModified());
    }

    void version2StillOpens()
    {
        QTemporaryDir dir;
        QFile f(dir.filePath("old.drift"));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("{\"format\":\"driftline\",\"version\":2,\"holds\":[1],\"layers\":[{\"name\":\"a\",\"frames\":"
                "[[{\"color\":\"#ff000000\",\"width\":3,\"path\":[[0,1,1],[1,9,9]]}]]}]}");
        f.close();
        QString error;
        QVERIFY2(doc->load(f.fileName(), &error), qPrintable(error));
        QCOMPARE(doc->strokes()[0].cap, Qt::RoundCap);
        QVERIFY(!doc->tween(0, 0).on && doc->symbols().isEmpty() && doc->sounds().isEmpty());
    }

    void aVeryLongDrawingStaysQuick()
    {
        QVector<Layer> layers(Document::MaxLayers);
        for (Layer &l : layers)
            l.frames.resize(Document::MaxFrames - 1);
        QElapsedTimer timer;
        timer.start();
        doc->adopt(layers, {}, {800, 600}, Qt::white, 12);
        QCOMPARE(doc->frameCount(), 1999);
        QCOMPARE(doc->layerCount(), 100);
        QTest::qWait(50);
        timer.start();
        put(doc, {line({10, 10}, {200, 200}, Qt::black, 3)});
        canvas->grab();
        const qint64 edit = timer.restart();
        doc->addFrame(true);
        QCOMPARE(doc->frameCount(), 2000);
        canvas->grab();
        const qint64 add = timer.restart();
        QString error;
        QTemporaryDir dir;
        doc->removeFrame();
        timer.start();
        QVERIFY2(doc->save(dir.filePath("big.drift"), &error), qPrintable(error));
        const qint64 save = timer.restart();
        Document again;
        QVERIFY2(again.load(dir.filePath("big.drift"), &error), qPrintable(error));
        qInfo("100 layers x 2000 frames: draw %lld ms, add frame %lld ms, save %lld ms, open %lld ms", edit, add,
              save, timer.elapsed());
        QVERIFY2(edit < 300 && add < 600, qPrintable(QString("%1 %2").arg(edit).arg(add)));
    }
};

DRIFT_TEST(ModelTests)
#include "test_model.moc"
