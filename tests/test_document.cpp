// The document model on its own: invariants under random use, undo, the modified flag, files good and bad, cost.
#include "harness.h"

#include <QBuffer>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QSet>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtEndian>
#include <functional>

namespace {

const int HistoryKept = 200;   // the undo steps the document promises to keep

// Everything undo has to bring back. The id is the test's own name for a content, used for the modified flag.
struct Snapshot {
    QVector<Layer> layers;
    QVector<int> holds;
    int current = 0;
    int layer = 0;
    QSizeF page;
    QColor background;
    int id = 0;
};

Snapshot snap(const Document &d)
{
    Snapshot s;
    s.layers = d.layers();
    for (int f = 0; f < d.frameCount(); ++f)
        s.holds.append(d.hold(f));
    s.current = d.current();
    s.layer = d.currentLayer();
    s.page = d.page;
    s.background = d.background;
    return s;
}

// Exact to the last bit, unlike QPainterPath's own comparison.
bool samePath(const QPainterPath &a, const QPainterPath &b)
{
    if (a.elementCount() != b.elementCount() || a.fillRule() != b.fillRule())
        return false;
    for (int i = 0; i < a.elementCount(); ++i) {
        const QPainterPath::Element x = a.elementAt(i), y = b.elementAt(i);
        if (x.type != y.type || x.x != y.x || x.y != y.y)
            return false;
    }
    return true;
}

// Pictures are compared by their pixels, so one that went through a file still counts as the same.
bool sameBrush(const QBrush &a, const QBrush &b)
{
    if (a.style() != b.style() || a.transform() != b.transform())
        return false;
    if (a.style() == Qt::TexturePattern)
        return a.textureImage().convertToFormat(QImage::Format_ARGB32)
            == b.textureImage().convertToFormat(QImage::Format_ARGB32);
    if (a.gradient())
        return *a.gradient() == *b.gradient();
    return true;
}

bool sameShape(const Stroke &a, const Stroke &b)
{
    return a.fill == b.fill && a.color == b.color && a.width == b.width && samePath(a.path, b.path)
        && sameBrush(a.brush, b.brush);
}

bool sameDrawing(const Frame &a, const Frame &b)
{
    if (a.size() != b.size())
        return false;
    for (int i = 0; i < a.size(); ++i)
        if (!sameShape(a[i], b[i]))
            return false;
    return true;
}

bool sameLayers(const QVector<Layer> &a, const QVector<Layer> &b)
{
    if (a.size() != b.size())
        return false;
    for (int i = 0; i < a.size(); ++i) {
        const Layer &x = a[i], &y = b[i];
        if (x.name != y.name || x.visible != y.visible || x.locked != y.locked || x.still != y.still
            || x.frames.size() != y.frames.size())
            return false;
        for (int f = 0; f < x.frames.size(); ++f)
            if (!sameDrawing(x.frames[f], y.frames[f]))
                return false;
    }
    return true;
}

// What a file holds: everything but which frame and layer are selected.
bool sameContent(const Snapshot &a, const Snapshot &b)
{
    return a.holds == b.holds && a.page.width() == b.page.width() && a.page.height() == b.page.height()
        && a.background == b.background && sameLayers(a.layers, b.layers);
}

bool sameSnapshot(const Snapshot &a, const Snapshot &b)
{
    return a.current == b.current && a.layer == b.layer && sameContent(a, b);
}

// Empty when the document keeps all its promises, otherwise the one it broke.
QString broken(const Document &d)
{
    if (d.frameCount() < 1 || d.frameCount() > Document::MaxFrames)
        return "the frame count is outside its limits";
    if (d.layerCount() < 1 || d.layerCount() > Document::MaxLayers || d.layers().size() != d.layerCount())
        return "the layer count is outside its limits";
    if (d.current() < 0 || d.current() >= d.frameCount())
        return "the current frame does not exist";
    if (d.currentLayer() < 0 || d.currentLayer() >= d.layerCount())
        return "the current layer does not exist";
    int ticks = 0;
    for (int f = 0; f < d.frameCount(); ++f) {
        if (d.hold(f) < 1 || d.hold(f) > Document::MaxHold)
            return "a hold is outside its limits";
        ticks += d.hold(f);
    }
    if (ticks != d.totalTicks())
        return "totalTicks disagrees with the holds";
    for (const Layer &l : d.layers()) {
        if (l.frames.size() != (l.still ? 1 : d.frameCount()))
            return "a layer has the wrong number of frames";
        if (l.name.isEmpty() || l.name.size() > 60)
            return "a layer name is empty or too long";
    }
    const Layer &now = d.layers()[d.currentLayer()];
    if (d.canDraw() != (now.visible && !now.locked))
        return "canDraw disagrees with the current layer";
    if (&d.strokes() != &d.drawing(d.currentLayer(), d.current()))
        return "strokes() is not the current drawing";
    if (!(d.page.width() >= 1 && d.page.width() <= 10000 && d.page.height() >= 1 && d.page.height() <= 10000))
        return "the page size is outside its limits";
    if (!d.background.isValid() || d.fps() < 1 || d.fps() > 60)
        return "the background or the speed is not valid";
    return QString();
}

// ----- random drawings -----

double coordinate(QRandomGenerator &rng)
{
    switch (rng.bounded(8)) {
    case 0: return rng.bounded(-2000, 2000);
    case 1: return (rng.generateDouble() - 0.5) * 1e7;
    case 2: return (rng.generateDouble() - 0.5) * 1e-6;
    default: return rng.generateDouble() * 1000;
    }
}

QPointF point(QRandomGenerator &rng) { return {coordinate(rng), coordinate(rng)}; }

QColor colour(QRandomGenerator &rng)
{
    return QColor(rng.bounded(256), rng.bounded(256), rng.bounded(256), rng.bounded(256));
}

// Every kind of element: moves, lines, curves (with their two extra points) and closed parts.
QPainterPath randomPath(QRandomGenerator &rng)
{
    QPainterPath path;
    path.moveTo(point(rng));
    const int parts = rng.bounded(1, 8);
    for (int i = 0; i < parts; ++i) {
        const QPointF a = point(rng), b = point(rng), c = point(rng);
        switch (rng.bounded(7)) {
        case 0: path.moveTo(a); break;
        case 1: path.cubicTo(a, b, c); break;
        case 2: path.quadTo(a, b); break;
        case 3:   // not straight after a move: Qt then repeats the move, and a repeated move is not kept by files
            if (path.elementAt(path.elementCount() - 1).type != QPainterPath::MoveToElement)
                path.closeSubpath();
            break;
        case 4: path.addEllipse(a, 1 + rng.bounded(300), 1 + rng.bounded(300)); break;
        case 5: path.addRect(QRectF(a, QSizeF(1 + rng.bounded(300), 1 + rng.bounded(300)))); break;
        default: path.lineTo(a); break;
        }
    }
    if (rng.bounded(2))
        path.setFillRule(Qt::WindingFill);
    return path;
}

QImage picture(int seed, QImage::Format format)
{
    QImage image(5 + seed, 4, format);
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            image.setPixel(x, y, qRgba(x * 20 + seed, y * 60, 255 - x * 20, 40 + y * 50));
    return image;
}

QBrush randomBrush(QRandomGenerator &rng, const QVector<QImage> &pictures)
{
    QBrush brush;
    const int kind = rng.bounded(4);
    if (kind == 0)
        return brush;
    if (kind == 1) {
        brush = QBrush(pictures[rng.bounded(int(pictures.size()))]);
    } else {
        QLinearGradient linear(point(rng), point(rng));
        QRadialGradient radial(point(rng), 0.5 + rng.generateDouble() * 500);
        radial.setFocalPoint(point(rng));
        QGradient &g = kind == 2 ? static_cast<QGradient &>(linear) : static_cast<QGradient &>(radial);
        g.setColorAt(rng.bounded(2) ? 0 : rng.generateDouble(), colour(rng));
        const int stops = rng.bounded(1, 6);
        for (int i = 0; i < stops; ++i)
            g.setColorAt(rng.bounded(4) ? rng.generateDouble() : 1, colour(rng));
        g.setSpread(QGradient::Spread(rng.bounded(3)));
        brush = kind == 2 ? QBrush(linear) : QBrush(radial);
    }
    if (rng.bounded(2))
        brush.setTransform(QTransform(rng.generateDouble() * 4 - 2, rng.generateDouble(), rng.generateDouble(),
                                      rng.generateDouble() * 4 - 2, coordinate(rng), coordinate(rng)));
    return brush;
}

Stroke randomStroke(QRandomGenerator &rng, const QVector<QImage> &pictures)
{
    Stroke s;
    s.path = randomPath(rng);
    s.color = colour(rng);
    s.fill = rng.bounded(2) == 1;
    s.width = rng.bounded(3) ? 0.01 + rng.generateDouble() * 9000 : 1 + rng.bounded(40);
    s.brush = randomBrush(rng, pictures);
    return s;
}

const QStringList &oddNames()
{
    static const QStringList names{"Sky", QStringLiteral("B\u00e4ume \U0001F333"), "quote \" and \\ slash",
                                   "line\nbreak\ttab", QStringLiteral("\u540d\u524d"), "<b>&amp;</b>",
                                   "{\"json\":[1]}", "  padded  ", "", "   ", QString(100, QChar('x')),
                                   QStringLiteral("\u202Eright to left"), "a/b:c*d?"};
    return names;
}

QString randomName(QRandomGenerator &rng) { return oddNames()[rng.bounded(int(oddNames().size()))]; }

QVector<QImage> somePictures()
{
    return {picture(0, QImage::Format_ARGB32), picture(1, QImage::Format_RGB32), picture(2, QImage::Format_ARGB32)};
}

void adoptRandom(Document &d, QRandomGenerator &rng, const QVector<QImage> &pictures)
{
    const int frames = rng.bounded(1, 6);
    QVector<Layer> layers(rng.bounded(1, 5));
    for (Layer &l : layers) {
        l.name = randomName(rng);
        l.visible = rng.bounded(2) == 1;
        l.locked = rng.bounded(2) == 1;
        l.still = rng.bounded(4) == 0;
        l.frames.resize(l.still ? 1 : frames);
        for (Frame &f : l.frames) {
            const int shapes = rng.bounded(4);
            for (int i = 0; i < shapes; ++i)
                f.append(randomStroke(rng, pictures));
        }
    }
    QVector<int> holds;
    for (int f = 0; f < frames; ++f)
        holds.append(rng.bounded(1, Document::MaxHold + 1));
    d.adopt(layers, holds, QSizeF(1 + rng.generateDouble() * 9000, 1 + rng.bounded(9999)), colour(rng),
            rng.bounded(1, 61));
}

// A small drawing with a bit of everything and an undo history, for the tests that try to spoil it.
void makeSample(Document &d)
{
    QRandomGenerator rng(77);
    const QVector<QImage> pictures = somePictures();
    QVector<Layer> layers(2);
    layers[0].name = "Backdrop";
    layers[0].still = true;
    layers[0].frames.resize(1);
    layers[1].name = "Hero";
    layers[1].frames.resize(3);
    for (Layer &l : layers)
        for (Frame &f : l.frames)
            for (int i = 0; i < 3; ++i)
                f.append(randomStroke(rng, pictures));
    Stroke shared = randomStroke(rng, pictures);
    shared.fill = true;
    shared.brush = QBrush(pictures[0]);
    layers[0].frames[0].append(shared);
    layers[1].frames[2].append(shared);
    d.adopt(layers, {1, 4, 2}, QSizeF(640, 480), QColor(10, 20, 30), 24);
    d.checkpoint();
    d.strokes().append(randomStroke(rng, pictures));
    d.commit();
}

int depth(Document &d)   // the number of undo steps; leaves the drawing as it was
{
    int n = 0;
    while (d.undo())
        ++n;
    for (int i = 0; i < n; ++i)
        d.redo();
    return n;
}

// Empty when the change made exactly the given number of undo steps and undo and redo cross it exactly.
QString stepProblem(Document &d, const std::function<void()> &change, int steps)
{
    const int was = depth(d);
    const Snapshot before = snap(d);
    change();
    const Snapshot after = snap(d);
    if (depth(d) != was + steps)
        return QString("made %1 undo step(s), not %2").arg(depth(d) - was).arg(steps);
    if (!broken(d).isEmpty())
        return broken(d);
    if (steps == 0)
        return QString();
    if (sameSnapshot(before, after))
        return "changed nothing";
    if (!d.undo() || !sameSnapshot(snap(d), before))
        return "undo did not bring the old drawing back";
    if (!d.redo() || !sameSnapshot(snap(d), after))
        return "redo did not bring the change back";
    return QString();
}

bool writeFile(const QString &path, const QByteArray &bytes)
{
    QFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size();
}

QByteArray readFile(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

// Opens the text as a file. Empty when the document behaved: a refused file explains itself and leaves the open
// drawing exactly as it was; an accepted one gives a drawing that keeps every promise.
QString loadProblem(Document &d, const QString &path, const QByteArray &text, bool mustRefuse)
{
    if (!writeFile(path, text))
        return "could not write the test file";
    const Snapshot before = snap(d);
    const bool modified = d.isModified(), undo = d.canUndo(), redo = d.canRedo();
    const int fps = d.fps();
    QString error;
    if (d.load(path, &error)) {
        if (mustRefuse)
            return "a damaged file was accepted";
        return broken(d);
    }
    if (error.isEmpty())
        return "a refused file gave no message";
    if (!sameSnapshot(snap(d), before) || d.isModified() != modified || d.canUndo() != undo || d.canRedo() != redo
        || d.fps() != fps)
        return "a refused file changed the open drawing";
    return QString();
}

QByteArray drawingText(const QByteArray &layers, const QByteArray &holds = "[1]", const QByteArray &more = "")
{
    return "{\"format\":\"driftline\",\"version\":2,\"holds\":" + holds + ",\"layers\":" + layers + more + "}";
}

QByteArray oneShape(const QByteArray &shape) { return "[{\"name\":\"a\",\"frames\":[[" + shape + "]]}]"; }

QByteArray repeated(const QByteArray &item, int times)
{
    QByteArray list = "[";
    for (int i = 0; i < times; ++i)
        list += (i ? "," : "") + item;
    return list + "]";
}

quint32 crc32(const QByteArray &bytes)
{
    quint32 crc = 0xffffffffu;
    for (const char ch : bytes) {
        crc ^= uchar(ch);
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

// A real little PNG whose header claims another size, as base64 ready for a file.
QByteArray pngClaiming(quint32 width, quint32 height)
{
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    picture(0, QImage::Format_ARGB32).save(&buffer, "PNG");
    qToBigEndian(width, png.data() + 16);
    qToBigEndian(height, png.data() + 20);
    qToBigEndian(crc32(png.mid(12, 17)), png.data() + 29);
    return "\"" + png.toBase64() + "\"";
}

int countValues(const QJsonValue &v)
{
    int n = 1;
    const QJsonArray a = v.toArray();
    for (int i = 0; i < a.size(); ++i)
        n += countValues(a.at(i));
    const QJsonObject o = v.toObject();
    for (const QString &key : o.keys())
        n += countValues(o.value(key));
    return n;
}

// A copy with the value number *target (counting depth first) swapped for another, or taken out if undefined.
QJsonValue swapped(const QJsonValue &v, int *target, const QJsonValue &with)
{
    if ((*target)-- == 0)
        return with;
    if (v.isArray()) {
        QJsonArray a;
        const QJsonArray old = v.toArray();
        for (int i = 0; i < old.size(); ++i) {
            const QJsonValue item = swapped(old.at(i), target, with);
            if (!item.isUndefined())
                a.append(item);
        }
        return a;
    }
    if (v.isObject()) {
        QJsonObject o;
        const QJsonObject old = v.toObject();
        for (const QString &key : old.keys()) {
            const QJsonValue item = swapped(old.value(key), target, with);
            if (!item.isUndefined())
                o.insert(key, item);
        }
        return o;
    }
    return v;
}

} // namespace

class DocumentTests : public QObject {
    Q_OBJECT
private slots:
    void randomUseKeepsEveryPromise_data()
    {
        QTest::addColumn<quint32>("seed");
        for (quint32 seed : {1u, 2u, 3u, 4u})
            QTest::newRow(qPrintable(QString::number(seed))) << seed;
    }

    // A model of what undo, redo and the modified flag must do is kept beside the document and compared with it
    // after every one of a few thousand random operations.
    void randomUseKeepsEveryPromise()
    {
        QFETCH(quint32, seed);
        QRandomGenerator rng(seed);
        QTemporaryDir dir;
        const QVector<QImage> pictures = somePictures();
        Document d;
        QSignalSpy changes(&d, &Document::changed);
        QVector<Snapshot> undo, redo;
        auto push = [](QVector<Snapshot> &stack, const Snapshot &s) {
            stack.append(s);
            if (stack.size() > HistoryKept)
                stack.removeFirst();
        };
        int id = 0, lastId = 0, savedId = 0, savedFps = d.fps();
        Snapshot saved = snap(d);
        const QVector<QSizeF> sizes{{800, 600}, {640, 480}, {0, -5}, {1e9, 300}, {123.5, 77.25}, {10000, 10000}};
        const QVector<QColor> colours{Qt::white, QColor(1, 2, 3, 4), QColor(), Qt::red};

        for (int step = 0; step < 3000; ++step) {
            Snapshot taken = snap(d);
            taken.id = id;
            const Snapshot before = taken;
            const int frames = d.frameCount(), layers = d.layerCount(), fps = d.fps();
            const int f = rng.bounded(-1, frames + 1), f2 = rng.bounded(-1, frames + 1);
            const int l = rng.bounded(-1, layers + 1), l2 = rng.bounded(-1, layers + 1);
            const bool on = rng.bounded(2) == 1;
            const QString name = randomName(rng);
            const auto frameOk = [&](int i) { return i >= 0 && i < frames; };
            const auto layerOk = [&](int i) { return i >= 0 && i < layers; };
            changes.clear();
            bool made = false;       // whether this must be an undo step
            bool history = false;    // whether this was undo or redo, which check themselves
            bool flag = false;       // a change that is saved but is no undo step
            const int op = rng.bounded(25);
            const QByteArray where = QString("seed %1 step %2 operation %3").arg(seed).arg(step).arg(op).toLatin1();
            switch (op) {
            case 0:
            case 1:
                d.addFrame(op == 1);
                made = frames < Document::MaxFrames;
                if (made) {
                    QVERIFY2(d.frameCount() == frames + 1 && d.current() == before.current + 1, where.constData());
                    QVERIFY2(d.hold(d.current()) == 1, where.constData());
                    for (int i = 0; i < layers; ++i) {
                        if (before.layers[i].still)
                            continue;
                        const Frame fresh = d.drawing(i, d.current());
                        QVERIFY2(op == 1 ? sameDrawing(fresh, before.layers[i].frames[before.current])
                                         : fresh.isEmpty(), where.constData());
                    }
                }
                break;
            case 2:
            case 3: {
                bool drawn = false;
                for (const Layer &layer : std::as_const(before.layers))
                    drawn = drawn || (!layer.still && !layer.frames[0].isEmpty());
                d.removeFrame();
                made = frames > 1 || drawn;
                QVERIFY2(d.frameCount() == qMax(1, frames - 1), where.constData());
                break;
            }
            case 4:
                d.moveFrame(f, f2);
                made = frameOk(f) && frameOk(f2) && f != f2;
                if (made)
                    QVERIFY2(d.hold(f2) == before.holds[f], where.constData());
                break;
            case 5: {
                const int ticks = rng.bounded(-5, 300);
                d.setHold(f, ticks);
                made = frameOk(f) && qBound(1, ticks, int(Document::MaxHold)) != before.holds[f];
                break;
            }
            case 6:
                d.addLayer(name);
                made = layers < Document::MaxLayers;
                if (made)
                    QVERIFY2(d.layerCount() == layers + 1 && d.currentLayer() == before.layer + 1
                             && d.strokes().isEmpty(), where.constData());
                break;
            case 7: {
                bool drawn = false;
                for (const Frame &frame : std::as_const(before.layers[0].frames))
                    drawn = drawn || !frame.isEmpty();
                d.removeLayer(l);
                made = layerOk(l) && (layers > 1 || drawn);
                break;
            }
            case 8:
                d.moveLayer(l, l2);
                made = layerOk(l) && layerOk(l2) && l != l2;
                break;
            case 9: {
                const QString tidy = name.trimmed().left(60);
                d.renameLayer(l, name);
                made = layerOk(l) && !tidy.isEmpty() && tidy != before.layers[l].name;
                if (made)
                    QVERIFY2(d.layers()[l].name == tidy, where.constData());
                break;
            }
            case 10:
                d.setLayerVisible(l, on);
                flag = layerOk(l) && before.layers[l].visible != on;
                break;
            case 11:
                d.setLayerLocked(l, on);
                flag = layerOk(l) && before.layers[l].locked != on;
                break;
            case 12:
                d.setLayerStill(l, on);
                made = layerOk(l) && before.layers[l].still != on;
                if (made)   // what was showing stays showing
                    QVERIFY2(sameDrawing(d.drawing(l, d.current()),
                                         before.layers[l].frames[on ? before.current : 0]), where.constData());
                break;
            case 13: d.setCurrent(rng.bounded(-2, frames + 2)); break;
            case 14: d.setCurrentLayer(rng.bounded(-2, layers + 2)); break;
            case 15:
            case 16:
            case 17:
                d.checkpoint();
                if (on && !d.strokes().isEmpty())
                    d.strokes().removeAt(rng.bounded(int(d.strokes().size())));
                else
                    d.strokes().append(randomStroke(rng, pictures));
                d.commit();
                made = true;
                break;
            case 18:
                d.checkpoint();
                d.strokes().append(randomStroke(rng, pictures));
                d.restoreCheckpoint();
                d.strokes().clear();
                d.restoreCheckpoint();
                d.dropCheckpoint();
                break;
            case 19: {
                const QSizeF size = sizes[rng.bounded(int(sizes.size()))];
                const QColor c = colours[rng.bounded(int(colours.size()))];
                const QSizeF kept(qBound(1.0, size.width(), 10000.0), qBound(1.0, size.height(), 10000.0));
                d.setPage(size, c);
                made = c.isValid() && (kept != before.page || c != before.background);
                if (made)
                    QVERIFY2(d.page == kept && d.background == c, where.constData());
                break;
            }
            case 20: d.setFps(rng.bounded(-3, 70)); break;
            case 21:
            case 22:
                history = true;
                QVERIFY2(d.undo() == !undo.isEmpty(), where.constData());
                if (!undo.isEmpty()) {
                    push(redo, before);
                    QVERIFY2(sameSnapshot(snap(d), undo.last()), where.constData());
                    id = undo.takeLast().id;
                }
                break;
            case 23:
                history = true;
                QVERIFY2(d.redo() == !redo.isEmpty(), where.constData());
                if (!redo.isEmpty()) {
                    push(undo, before);
                    QVERIFY2(sameSnapshot(snap(d), redo.last()), where.constData());
                    id = redo.takeLast().id;
                }
                break;
            default: {
                QString error;
                QVERIFY2(d.save(dir.filePath("walk.drift"), &error), where.constData());
                savedId = id;
                savedFps = d.fps();
                saved = before;
                break;
            }
            }

            const Snapshot after = snap(d);
            if (made) {
                push(undo, before);
                redo.clear();
                id = ++lastId;
            } else if (flag) {
                id = ++lastId;
                QVERIFY2(!sameSnapshot(before, after), where.constData());
            } else if (!history && op != 13 && op != 14) {
                QVERIFY2(sameSnapshot(before, after), where.constData());   // refused or cancelled: no trace
            }
            QVERIFY2(broken(d).isEmpty(), (where + ": " + broken(d).toLatin1()).constData());
            QVERIFY2(d.canUndo() == !undo.isEmpty() && d.canRedo() == !redo.isEmpty(), where.constData());
            if (!sameSnapshot(before, after) || d.fps() != fps)
                QVERIFY2(changes.size() > 0, where.constData());
            // The flag may never hide a difference from the file, and must clear when the file's content is back.
            if (!sameContent(after, saved) || d.fps() != savedFps)
                QVERIFY2(d.isModified(), where.constData());
            if (id == savedId && d.fps() == savedFps)
                QVERIFY2(!d.isModified(), where.constData());
        }

        // Unwinding the whole history meets every remembered drawing, newest first, and nothing more.
        while (!undo.isEmpty()) {
            push(redo, snap(d));
            QVERIFY(d.undo());
            QVERIFY(sameSnapshot(snap(d), undo.takeLast()));
        }
        QVERIFY(!d.undo());
        while (!redo.isEmpty()) {
            QVERIFY(d.redo());
            QVERIFY(sameSnapshot(snap(d), redo.takeLast()));
        }
        QVERIFY(!d.redo());
    }

    void everyChangeIsOneUndoStep()
    {
        Document d;
        makeSample(d);
        QRandomGenerator rng(5);
        const QVector<QImage> pictures = somePictures();
        const Stroke shape = randomStroke(rng, pictures);
        const QVector<QPair<const char *, std::function<void()>>> steps{
            {"draw", [&] { d.checkpoint(); d.strokes().append(shape); d.commit(); }},
            {"add frame", [&] { d.addFrame(false); }},
            {"copy frame", [&] { d.addFrame(true); }},
            {"move frame", [&] { d.moveFrame(0, 2); }},
            {"hold", [&] { d.setHold(1, 7); }},
            {"remove frame", [&] { d.removeFrame(); }},
            {"add layer", [&] { d.addLayer("Top"); }},
            {"add unnamed layer", [&] { d.addLayer(); }},
            {"rename layer", [&] { d.renameLayer(0, "  Far away  "); }},
            {"move layer", [&] { d.moveLayer(0, 2); }},
            {"still on", [&] { d.setLayerStill(1, true); }},
            {"still off", [&] { d.setLayerStill(1, false); }},
            {"remove layer", [&] { d.removeLayer(1); }},
            {"page", [&] { d.setPage(QSizeF(320, 200), QColor(9, 8, 7, 6)); }},
        };
        for (const auto &step : steps) {
            const QString problem = stepProblem(d, step.second, 1);
            QVERIFY2(problem.isEmpty(), qPrintable(QLatin1String(step.first) + ": " + problem));
        }

        // Asking for what is already so, or for the impossible, is no step at all.
        const QVector<QPair<const char *, std::function<void()>>> nothings{
            {"same hold", [&] { d.setHold(0, d.hold(0)); }},
            {"hold of no frame", [&] { d.setHold(99, 3); }},
            {"move to itself", [&] { d.moveFrame(1, 1); }},
            {"move no frame", [&] { d.moveFrame(-1, 0); }},
            {"same name", [&] { d.renameLayer(0, d.layers()[0].name); }},
            {"empty name", [&] { d.renameLayer(0, "   "); }},
            {"same page", [&] { d.setPage(d.page, d.background); }},
            {"no colour", [&] { d.setPage(QSizeF(5, 5), QColor()); }},
            {"same still", [&] { d.setLayerStill(0, d.layers()[0].still); }},
            {"no layer", [&] { d.removeLayer(77); d.moveLayer(0, 77); d.setLayerStill(-1, true); }},
            {"select", [&] { d.setCurrent(1); d.setCurrentLayer(0); }},
            {"hide and lock", [&] { d.setLayerVisible(0, false); d.setLayerLocked(0, true); }},
            {"speed", [&] { d.setFps(30); }},
            {"cancelled", [&] { d.checkpoint(); d.strokes().clear(); d.restoreCheckpoint(); d.dropCheckpoint(); }},
        };
        for (const auto &nothing : nothings)
            QVERIFY2(stepProblem(d, nothing.second, 0).isEmpty(), nothing.first);
    }

    void cancellingLeavesNoTrace()
    {
        QTemporaryDir dir;
        Document d;
        makeSample(d);
        QString error;
        QVERIFY2(d.save(dir.filePath("c.drift"), &error), qPrintable(error));
        d.addFrame(true);
        QVERIFY(d.undo());   // so there is something to redo, which a cancelled change must not throw away
        const Snapshot before = snap(d);
        const int steps = depth(d);
        QVERIFY(!d.isModified() && d.canRedo());

        d.checkpoint();
        d.strokes().clear();
        d.restoreCheckpoint();
        QVERIFY(sameSnapshot(snap(d), before));
        d.strokes().append(Stroke());
        d.restoreCheckpoint();
        d.dropCheckpoint();
        QVERIFY(sameSnapshot(snap(d), before));
        QVERIFY(!d.isModified());
        QCOMPARE(depth(d), steps);
        QVERIFY(d.redo());
        QCOMPARE(d.frameCount(), 4);
    }

    void modifiedFollowsTheFile()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("m.drift"), copy = dir.filePath("copy.drift");
        QString error;
        Document d;
        QVERIFY(!d.isModified());
        const Stroke dot{QPainterPath(QPointF(1, 2)), Qt::red, 2};
        auto draw = [&] { d.checkpoint(); d.strokes().append(dot); d.commit(); };
        draw();
        QVERIFY(d.isModified());
        QVERIFY(d.saveCopy(copy, &error));
        QVERIFY(d.isModified());                       // a backup is not a save
        QVERIFY(!d.save(dir.filePath("no/such/folder/m.drift"), &error));
        QVERIFY(d.isModified() && !error.isEmpty());   // nor is a save that failed
        QVERIFY2(d.save(file, &error), qPrintable(error));
        QVERIFY(!d.isModified());
        QVERIFY(d.saveCopy(copy, &error));
        QVERIFY(!d.isModified());

        draw();
        QVERIFY(d.isModified());
        QVERIFY(d.undo());
        QVERIFY(!d.isModified());                      // back at what the file holds
        QVERIFY(d.redo());
        QVERIFY(d.isModified());
        QVERIFY(d.undo() && d.undo());
        QVERIFY(d.isModified());                       // before the save is not the file either
        QVERIFY(d.redo());
        QVERIFY(!d.isModified());
        d.addFrame(false);                             // a new branch of history
        QVERIFY(d.isModified());
        QVERIFY(d.undo());
        QVERIFY(!d.isModified());

        d.setLayerVisible(0, false);
        QVERIFY(d.isModified());
        QVERIFY(d.save(file, &error));
        d.setLayerLocked(0, true);
        QVERIFY(d.isModified());
        QVERIFY(d.save(file, &error));
        d.setFps(48);
        QVERIFY(d.isModified());
        QVERIFY(d.save(file, &error));
        QVERIFY(!d.isModified());
        // Undo brings a layer's switches back as they were, and that is what the file holds.
        draw();
        d.setLayerVisible(0, true);
        QVERIFY(d.undo());
        QVERIFY(!d.layers()[0].visible && !d.isModified());

        draw();
        QVERIFY(!d.load(dir.filePath("missing.drift"), &error));
        QVERIFY(d.isModified() && d.canUndo());        // a file that would not open changes nothing
        QVERIFY2(d.load(file, &error), qPrintable(error));
        QVERIFY(!d.isModified() && !d.canUndo() && !d.canRedo());
        QCOMPARE(d.fps(), 48);
        d.adopt(QVector<Frame>(2), QSizeF(100, 100), Qt::white, 12);
        QVERIFY(d.isModified() && !d.canUndo());       // imported artwork is in no file yet
        d.clear();
        QVERIFY(!d.isModified());
    }

    void savingAndOpeningIsExact_data()
    {
        QTest::addColumn<quint32>("seed");
        for (quint32 seed = 1; seed <= 12; ++seed)
            QTest::newRow(qPrintable(QString::number(seed))) << seed;
    }

    void savingAndOpeningIsExact()
    {
        QFETCH(quint32, seed);
        QRandomGenerator rng(seed);
        QTemporaryDir dir;
        const QString file = dir.filePath("a.drift"), again = dir.filePath("b.drift");
        const QVector<QImage> pictures = somePictures();
        Document d;
        adoptRandom(d, rng, pictures);
        QVERIFY2(broken(d).isEmpty(), qPrintable(broken(d)));
        const Snapshot made = snap(d);
        QString error;
        QVERIFY2(d.saveCopy(file, &error), qPrintable(error));
        QVERIFY(d.isModified());
        QVERIFY(sameSnapshot(snap(d), made));          // saving changes nothing

        Document opened;
        QVERIFY2(opened.load(file, &error), qPrintable(error));
        QVERIFY2(broken(opened).isEmpty(), qPrintable(broken(opened)));
        QVERIFY(sameContent(snap(opened), made));
        QCOMPARE(opened.fps(), d.fps());
        QCOMPARE(opened.page, d.page);
        QCOMPARE(opened.background, d.background);
        QVERIFY(!opened.isModified());
        QCOMPARE(opened.currentLayer(), opened.layerCount() - 1);

        // Each picture is in the file once, however many shapes show it, and is one picture again when opened.
        QSet<qint64> used, reopened;
        for (const Layer &l : d.layers())
            for (const Frame &f : l.frames)
                for (const Stroke &s : f)
                    if (s.brush.style() == Qt::TexturePattern)
                        used.insert(s.brush.textureImage().cacheKey());
        for (const Layer &l : opened.layers())
            for (const Frame &f : l.frames)
                for (const Stroke &s : f)
                    if (s.brush.style() == Qt::TexturePattern)
                        reopened.insert(s.brush.textureImage().cacheKey());
        const QJsonObject root = QJsonDocument::fromJson(readFile(file)).object();
        QCOMPARE(root["images"].toArray().size(), used.size());
        QCOMPARE(reopened.size(), used.size());

        // Saving what was opened gives the same file, byte for byte.
        QVERIFY2(opened.save(again, &error), qPrintable(error));
        QCOMPARE(readFile(again), readFile(file));
    }

    void oddShapesSurviveAFile()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("odd.drift");
        QPainterPath loop;
        loop.addRect(0, 0, 50, 50);
        loop.addRect(10, 10, 20, 20);
        loop.setFillRule(Qt::WindingFill);
        QRadialGradient outside(QPointF(10, 10), 5);
        outside.setFocalPoint(QPointF(300, -40));        // a focus outside the circle
        outside.setColorAt(0.25, QColor(1, 2, 3, 4));
        Frame frame;
        frame.append({loop, QColor(1, 2, 3, 0), 0.125});                       // a line that winds, see-through
        frame.append({loop, QColor(255, 0, 0, 128), 0, true, QBrush(outside)});
        frame.append({QPainterPath(QPointF(3, 4)), Qt::blue, 9999.5});         // a lone point, a very thick line
        Document d;
        d.adopt(QVector<Frame>{frame}, QSizeF(1, 10000), QColor(0, 0, 0, 0), 60);
        QString error;
        QVERIFY2(d.save(file, &error), qPrintable(error));
        Document opened;
        QVERIFY2(opened.load(file, &error), qPrintable(error));
        QVERIFY(sameContent(snap(opened), snap(d)));
        QCOMPARE(opened.strokes()[0].path.fillRule(), Qt::WindingFill);
        QCOMPARE(opened.background.alpha(), 0);
        QCOMPARE(static_cast<const QRadialGradient *>(opened.strokes()[1].brush.gradient())->focalPoint(),
                 QPointF(300, -40));
    }

    void firstFormatStillOpens()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("old.drift");
        const QByteArray shape = "{\"color\":\"#80112233\",\"width\":2.5,"
                                 "\"path\":[[0,1,2],[1,30,40],[2,5,6],[3,7,8],[3,9,10]]}";
        Document d;
        QCOMPARE(loadProblem(d, file, "{\"format\":\"driftline\",\"version\":1,\"fps\":24,\"page\":[640,480],"
                                      "\"background\":\"#ffdd00\",\"frames\":[[" + shape + "],[],[" + shape + ","
                                      + shape + "]]}", false), QString());
        QCOMPARE(d.layerCount(), 1);
        QCOMPARE(d.frameCount(), 3);
        QCOMPARE(d.totalTicks(), 3);
        QCOMPARE(d.fps(), 24);
        QCOMPARE(d.page, QSizeF(640, 480));
        QCOMPARE(d.background, QColor("#ffdd00"));
        QCOMPARE(d.drawing(0, 2).size(), 2);
        QCOMPARE(d.drawing(0, 0)[0].color, QColor(0x11, 0x22, 0x33, 0x80));
        QCOMPARE(d.drawing(0, 0)[0].width, 2.5);
        QCOMPARE(d.drawing(0, 0)[0].path.elementCount(), 5);
        QVERIFY(!d.isModified() && !d.canUndo() && d.canDraw());

        // Without its optional parts it opens with the usual page and speed.
        QCOMPARE(loadProblem(d, file, "{\"format\":\"driftline\",\"version\":1,\"frames\":[[]]}", false), QString());
        QCOMPARE(d.frameCount(), 1);
        QVERIFY(d.isBlank());
        QCOMPARE(d.fps(), 12);
        QCOMPARE(d.page, QSizeF(800, 600));
        QCOMPARE(d.background, QColor(Qt::white));

        makeSample(d);
        const QByteArray old = "{\"format\":\"driftline\",\"version\":1";
        const QVector<QByteArray> bads{old + "}", old + ",\"frames\":[]}", old + ",\"frames\":7}",
                                       old + ",\"frames\":[[7]]}", old + ",\"frames\":" + repeated("[]", Document::MaxFrames + 1) + "}",
                                       old + ",\"frames\":" + repeated("[]", 200000) + "}"};
        for (const QByteArray &bad : bads)
            QVERIFY2(loadProblem(d, file, bad, true).isEmpty(), bad.left(80).constData());
    }

    // Whatever is in memory, the saved file must open again.
    void extremeShapesStillOpen()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("extreme.drift");
        const QPainterPath line = [] { QPainterPath p(QPointF(0, 0)); p.lineTo(3e7, -3e7); return p; }();
        QRadialGradient dot(QPointF(10, 10), 0);
        QImage wide(9000, 3, QImage::Format_ARGB32);
        wide.fill(Qt::red);
        QLinearGradient busy(0, 0, 10, 0);
        for (int i = 0; i <= 300; ++i)
            busy.setColorAt(i / 300.0, Qt::blue);
        Frame frame;
        frame.append({line, Qt::black, 0});                                   // no thickness, far off the page
        frame.append({line, Qt::black, 50000});
        frame.append({line, Qt::black, 0, true, QBrush(dot)});
        frame.append({line, Qt::black, 0, true, QBrush(wide)});
        frame.append({line, Qt::black, 0, true, QBrush(busy)});
        Document d;
        d.adopt(QVector<Frame>{frame}, QSizeF(800, 600), Qt::white, 12);
        QString error;
        QVERIFY2(d.save(file, &error), qPrintable(error));
        Document opened;
        QVERIFY2(opened.load(file, &error), qPrintable(error));
        QCOMPARE(opened.strokes().size(), 5);
        QVERIFY(opened.strokes()[0].width > 0);
        const QBrush picture = opened.strokes()[3].brush;
        QCOMPARE(picture.textureImage().width(), 8192);
        QCOMPARE(qRound(picture.transform().m11() * 8192), 9000);             // it covers the same ground
        QCOMPARE(picture.textureImage().pixelColor(0, 0), QColor(Qt::red));
    }

    void damagedFilesAreRefused()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("bad.drift");
        const QByteArray path = "\"path\":[[0,0,0],[1,5,5]]";
        const QByteArray line = "{\"color\":\"#ff000000\",\"width\":2," + path;
        const QByteArray stops = "\"stops\":[[0,\"#ff000000\"],[1,\"#ffffffff\"]]";
        const QByteArray layer = "{\"name\":\"a\",\"frames\":[[]]}";
        Document d;
        makeSample(d);
        // The good ones first, so each refusal below is for the one thing that is wrong.
        QCOMPARE(loadProblem(d, file, drawingText(oneShape(line + "}")), false), QString());
        QCOMPARE(d.strokes().size(), 1);
        QCOMPARE(loadProblem(d, file, drawingText(oneShape(
                     line + ",\"brush\":{\"type\":\"radial\",\"center\":[1,2],\"radius\":3,\"focus\":[1,2],"
                     + stops + ",\"spread\":2,\"matrix\":[1,0,0,1,5,6]}}")), false), QString());
        QVERIFY(d.strokes()[0].brush.gradient());
        makeSample(d);

        const QVector<QByteArray> shapes{
            "{\"color\":\"nope\",\"width\":2," + path + "}",
            "{\"color\":7,\"width\":2," + path + "}",
            "{\"width\":2," + path + "}",
            "{\"color\":\"#ff000000\",\"width\":-1," + path + "}",
            "{\"color\":\"#ff000000\",\"width\":1e9," + path + "}",
            "{\"color\":\"#ff000000\",\"width\":\"2\"," + path + "}",
            "{\"color\":\"#ff000000\"," + path + "}",
            "{\"color\":\"#ff000000\",\"width\":2,\"path\":[[7,0,0]]}",
            "{\"color\":\"#ff000000\",\"width\":2,\"path\":[[0,1e300,0]]}",
            "{\"color\":\"#ff000000\",\"width\":2,\"path\":[[0,0,0],[2,1,1],[3,2,2]]}",
            "{\"color\":\"#ff000000\",\"width\":2,\"path\":[[0,0,0],[3,1,1]]}",
            "{\"color\":\"#ff000000\",\"width\":2,\"path\":[5]}",
            "{\"color\":\"#ff000000\",\"width\":2,\"path\":[[]]}",
            "{\"color\":\"#ff000000\",\"width\":2,\"path\":[\"M 0 0\"]}",
            "7", "\"shape\"", "[]", "null",
            line + ",\"brush\":7}",
            line + ",\"brush\":[]}",
            line + ",\"brush\":{}}",
            line + ",\"brush\":{\"type\":\"plaid\"}}",
            line + ",\"brush\":{\"type\":\"image\",\"image\":0}}",
            line + ",\"brush\":{\"type\":\"image\",\"image\":-1}}",
            line + ",\"brush\":{\"type\":\"image\"}}",
            line + ",\"brush\":{\"type\":\"linear\",\"from\":[0,0],\"to\":[1,1],\"stops\":[]}}",
            line + ",\"brush\":{\"type\":\"linear\",\"from\":[0,0],\"to\":[1,1]}}",
            line + ",\"brush\":{\"type\":\"linear\",\"from\":[0,0],\"to\":[1,1],\"stops\":[[2,\"#ff000000\"]]}}",
            line + ",\"brush\":{\"type\":\"linear\",\"from\":[0,0],\"to\":[1,1],\"stops\":[[-0.5,\"#ff000000\"]]}}",
            line + ",\"brush\":{\"type\":\"linear\",\"from\":[0,0],\"to\":[1,1],\"stops\":[[0,\"nope\"]]}}",
            line + ",\"brush\":{\"type\":\"linear\",\"from\":[0,0],\"to\":[1,1],\"stops\":[[0]]}}",
            line + ",\"brush\":{\"type\":\"linear\",\"from\":[0,0],\"to\":[1,1],\"stops\":[7]}}",
            line + ",\"brush\":{\"type\":\"linear\",\"from\":[0,0],\"to\":[1,1],\"stops\":"
                + repeated("[0.5,\"#ff000000\"]", 300) + "}}",
            line + ",\"brush\":{\"type\":\"linear\",\"from\":[0,0],\"to\":[1,1]," + stops + ",\"spread\":9}}",
            line + ",\"brush\":{\"type\":\"linear\",\"from\":[0],\"to\":[1,1]," + stops + "}}",
            line + ",\"brush\":{\"type\":\"linear\",\"from\":\"x\",\"to\":[1,1]," + stops + "}}",
            line + ",\"brush\":{\"type\":\"linear\",\"from\":[0,0],\"to\":[1e300,1]," + stops + "}}",
            line + ",\"brush\":{\"type\":\"linear\",\"from\":[0,0]," + stops + "}}",
            line + ",\"brush\":{\"type\":\"radial\",\"center\":[1,2],\"radius\":0,\"focus\":[1,2]," + stops + "}}",
            line + ",\"brush\":{\"type\":\"radial\",\"center\":[1,2],\"radius\":-5,\"focus\":[1,2]," + stops + "}}",
            line + ",\"brush\":{\"type\":\"radial\",\"center\":[1,2],\"radius\":1e300,\"focus\":[1,2]," + stops + "}}",
            line + ",\"brush\":{\"type\":\"radial\",\"center\":[1,2],\"radius\":\"3\",\"focus\":[1,2]," + stops + "}}",
            line + ",\"brush\":{\"type\":\"radial\",\"center\":[1,2],\"radius\":3," + stops + "}}",
            line + ",\"brush\":{\"type\":\"linear\",\"from\":[0,0],\"to\":[1,1]," + stops + ",\"matrix\":[1,0,0,1,0]}}",
            line + ",\"brush\":{\"type\":\"linear\",\"from\":[0,0],\"to\":[1,1]," + stops
                + ",\"matrix\":[\"a\",0,0,1,0,0]}}",
            line + ",\"brush\":{\"type\":\"linear\",\"from\":[0,0],\"to\":[1,1]," + stops
                + ",\"matrix\":[1e300,0,0,1,0,0]}}",
            line + ",\"brush\":{\"type\":\"linear\",\"from\":[0,0],\"to\":[1,1]," + stops + ",\"matrix\":7}}",
        };
        for (const QByteArray &shape : shapes)
            QVERIFY2(loadProblem(d, file, drawingText(oneShape(shape)), true).isEmpty(), shape.left(110).constData());

        const QByteArray good = drawingText(oneShape(line + "}"));
        const QByteArray tiny = pngClaiming(5, 4);
        const QVector<QByteArray> files{
            "", " ", "garbage", "[]", "null", "42", "\"driftline\"", "{}", "{\"format\":\"driftline\"}",
            "{\"format\":\"driftline\",\"version\":0}",
            QByteArray(good).replace("\"version\":2", "\"version\":-1"),
            QByteArray(good).replace("\"version\":2", "\"version\":\"2\""),
            QByteArray(good).replace("\"version\":2", "\"version\":2.5"),
            QByteArray(good).replace("\"version\":2", "\"version\":5"),          // from a newer Driftline
            QByteArray(good).replace("\"version\":2", "\"version\":99999"),
            QByteArray(good).replace("\"version\":2", "\"version\":1e300"),
            QByteArray(good).replace("\"version\":2", "\"version\":null"),
            QByteArray(good).replace("\"driftline\"", "\"other\""),
            QByteArray(good).replace("\"driftline\"", "7"),
            QByteArray(good).replace("\"format\"", "\"form\""),
            QByteArray(4096, '['), QByteArray(4096, '{'), QByteArray(100000, '\0'),
            drawingText("[" + layer + "]", "[]"),
            drawingText("[" + layer + "]", "7"),
            drawingText("[" + layer + "]", "{\"0\":1}"),
            "{\"format\":\"driftline\",\"version\":2,\"layers\":[" + layer + "]}",
            "{\"format\":\"driftline\",\"version\":2,\"holds\":[1]}",
            drawingText("[]"), drawingText("7"), drawingText("\"layers\""), drawingText("{}"),
            drawingText("[7]"), drawingText("[[]]"), drawingText("[null]"), drawingText("[{}]"),
            drawingText(repeated(layer, Document::MaxLayers + 1)),
            drawingText(repeated(layer, 5000)),
            drawingText("[" + layer + "]", repeated("1", Document::MaxFrames + 1)),
            drawingText("[" + layer + "]", repeated("1", 100000)),
            drawingText("[{\"name\":\"a\",\"frames\":[[],[]]}]"),
            drawingText("[{\"name\":\"a\",\"frames\":[]}]"),
            drawingText("[{\"name\":\"a\",\"frames\":7}]"),
            drawingText("[{\"name\":\"a\"}]"),
            drawingText("[{\"name\":\"a\",\"frames\":" + repeated("[]", 100000) + "}]"),
            drawingText("[{\"name\":\"a\",\"still\":true,\"frames\":[[],[]]}]", "[1,1]"),
            drawingText("[" + layer + "]", "[1]", ",\"images\":[\"@@@@\"]"),
            drawingText("[" + layer + "]", "[1]", ",\"images\":[\"aGVsbG8=\"]"),
            drawingText("[" + layer + "]", "[1]", ",\"images\":[7]"),
            drawingText("[" + layer + "]", "[1]", ",\"images\":[null]"),
            drawingText("[" + layer + "]", "[1]", ",\"images\":[\"\"]"),
            // Pictures that claim to be enormous, or too many to hold, cost nothing: only their sizes are read.
            drawingText("[" + layer + "]", "[1]", ",\"images\":[" + pngClaiming(60000, 60000) + "]"),
            drawingText("[" + layer + "]", "[1]", ",\"images\":[" + pngClaiming(9000, 2) + "]"),
            drawingText("[" + layer + "]", "[1]", ",\"images\":[" + pngClaiming(0, 4) + "]"),
            drawingText("[" + layer + "]", "[1]", ",\"images\":" + repeated(pngClaiming(8192, 8192), 6)),
            drawingText("[" + layer + "]", "[1]", ",\"images\":" + repeated(tiny, 5000)),
        };
        for (const QByteArray &text : files)
            QVERIFY2(loadProblem(d, file, text, true).isEmpty(), text.left(110).constData());

        // A real picture is still welcome.
        QCOMPARE(loadProblem(d, file, drawingText(oneShape(line + ",\"fill\":true,\"brush\":{\"type\":\"image\","
                                                               "\"image\":1}}"),
                                                  "[1]", ",\"images\":[" + tiny + "," + tiny + "]"), false), QString());
        QCOMPARE(d.strokes()[0].brush.textureImage().size(), QSize(5, 4));
    }

    // Things a careless or hostile writer may get wrong without the file being unusable: whatever is decided,
    // nothing crashes and the drawing that results keeps every promise.
    void sloppyFilesDoNoHarm()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("sloppy.drift");
        const QByteArray layer = "{\"name\":\"a\",\"frames\":[[]]}";
        Document d;
        const QVector<QByteArray> files{
            drawingText("[" + layer + "]", "[1]", ",\"fps\":\"fast\""),
            drawingText("[" + layer + "]", "[1]", ",\"fps\":-3"),
            drawingText("[" + layer + "]", "[1]", ",\"fps\":1e300"),
            drawingText("[" + layer + "]", "[1]", ",\"fps\":[24]"),
            drawingText("[" + layer + "]", "[1]", ",\"page\":\"big\""),
            drawingText("[" + layer + "]", "[1]", ",\"page\":[1]"),
            drawingText("[" + layer + "]", "[1]", ",\"page\":[-5,1e300]"),
            drawingText("[" + layer + "]", "[1]", ",\"page\":[0,0]"),
            drawingText("[" + layer + "]", "[1]", ",\"page\":[\"a\",{}]"),
            drawingText("[" + layer + "]", "[1]", ",\"page\":{\"w\":1}"),
            drawingText("[" + layer + "]", "[1]", ",\"background\":9"),
            drawingText("[" + layer + "]", "[1]", ",\"background\":\"nope\""),
            drawingText("[" + layer + "]", "[1]", ",\"images\":7"),
            drawingText("[" + layer + "]", "[1]", ",\"images\":{}"),
            drawingText("[" + layer + "]", "[\"a\"]"),
            drawingText("[" + layer + "]", "[-7]"),
            drawingText("[" + layer + "]", "[1e300]"),
            drawingText("[" + layer + "]", "[100000]"),
            drawingText("[" + layer + "]", "[null]"),
            drawingText("[{\"name\":5,\"frames\":[[]]}]"),
            drawingText("[{\"name\":null,\"frames\":[[]]}]"),
            drawingText("[{\"name\":\"\",\"frames\":[[]]}]"),
            drawingText("[{\"frames\":[[]]}]"),
            drawingText("[{\"name\":\"" + QByteArray(5000, 'n') + "\",\"frames\":[[]]}]"),
            drawingText("[{\"name\":\"a\",\"visible\":\"yes\",\"locked\":1,\"still\":\"no\",\"frames\":[[]]}]"),
            drawingText("[{\"name\":\"a\",\"visible\":false,\"locked\":true,\"still\":true,\"frames\":[[]]}]"),
            drawingText("[{\"name\":\"a\",\"frames\":[7]}]"),
            drawingText("[{\"name\":\"a\",\"frames\":[\"x\"]}]"),
            drawingText("[{\"name\":\"a\",\"frames\":[{}]}]"),
            drawingText("[{\"name\":\"a\",\"frames\":[null]}]"),
            drawingText("[{\"name\":\"a\",\"unknown\":[1,2,3],\"frames\":[[]]}]", "[1]", ",\"future\":{\"x\":1}"),
            drawingText("[{\"name\":\"a\",\"frames\":[[{\"color\":\"#ff000000\",\"width\":2,\"path\":[]}]]}]"),
            drawingText("[{\"name\":\"a\",\"frames\":[[{\"color\":\"red\",\"width\":0,\"fill\":1,\"path\":7}]]}]"),
            drawingText("[{\"name\":\"a\",\"frames\":[[{\"color\":\"#ff000000\",\"width\":2,\"winding\":\"x\","
                        "\"path\":[[1,5,5],[0],[1,\"a\",null]],\"brush\":null}]]}]"),
        };
        for (const QByteArray &text : files) {
            makeSample(d);
            QVERIFY2(loadProblem(d, file, text, false).isEmpty(), text.left(110).constData());
        }
    }

    // A good file with one value anywhere in it swapped for nonsense or missing, and a good file cut short.
    void spoiledFilesDoNoHarm()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("spoiled.drift");
        Document d;
        makeSample(d);
        QString error;
        QVERIFY2(d.save(dir.filePath("good.drift"), &error), qPrintable(error));
        const QByteArray good = readFile(dir.filePath("good.drift"));
        const QJsonValue root = QJsonDocument::fromJson(good).object();
        const int values = countValues(root);
        QVERIFY(values > 200);
        const QVector<QJsonValue> nonsense{QJsonValue(QJsonValue::Undefined), QJsonValue(), true, false, 0, -1, 7, 2.5,
                                           1e300, -1e300, 1e-300, 2147483648.0, "", "x", "#ff000000", "linear",
                                           QJsonArray(), QJsonArray{1, 2}, QJsonArray{QJsonArray()}, QJsonObject(),
                                           QJsonObject{{"type", "image"}, {"image", 0}}};
        QRandomGenerator rng(2026);
        int refused = 0;
        for (int round = 0; round < 1500; ++round) {
            int target = rng.bounded(1, values);
            const QJsonValue spoiled = swapped(root, &target, nonsense[rng.bounded(int(nonsense.size()))]);
            const QByteArray text = QJsonDocument(spoiled.toObject()).toJson(QJsonDocument::Compact);
            QString problem = loadProblem(d, file, text, false);
            QVERIFY2(problem.isEmpty(), qPrintable(QString("round %1: %2").arg(round).arg(problem)));
            if (d.canUndo())
                ++refused;      // the sample is still open
            else
                makeSample(d);
        }
        QVERIFY(refused > 0 && refused < 1500);   // both outcomes were really tried

        const int end = good.trimmed().size();
        for (int cut = 0; cut < end; cut += qMax(1, end / 300))
            QVERIFY2(loadProblem(d, file, good.left(cut), true).isEmpty(), qPrintable(QString::number(cut)));
        QVERIFY(loadProblem(d, file, good.left(end - 1), true).isEmpty());
        QVERIFY(loadProblem(d, file, good + good, true).isEmpty());
    }

    void aCutShortDrawingIsCalledDamaged()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("cut.drift");
        Document d;
        makeSample(d);
        QString error;
        QVERIFY2(d.save(file, &error), qPrintable(error));
        const QByteArray good = readFile(file);
        auto problem = [&](const QByteArray &bytes) {
            QFile f(file);
            if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size())
                return QString("not written");
            f.close();
            QString said;
            return d.load(file, &said) ? QString("opened") : said;
        };
        QCOMPARE(problem(good.left(good.size() / 2)), QString("The drawing is damaged."));
        QCOMPARE(problem(good.left(good.size() - 1)), QString("The drawing is damaged."));
        QCOMPARE(problem("just some words"), QString("This is not a Driftline drawing."));
        QCOMPARE(problem(""), QString("This is not a Driftline drawing."));
    }

    void aReadOnlyDrawingOpensAndIsNeverWrittenOver()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("kept.drift");
        Document d;
        makeSample(d);
        QString error;
        QVERIFY2(d.save(file, &error), qPrintable(error));
        const QByteArray good = readFile(file);
        const QFile::Permissions before = QFile::permissions(file);
        QVERIFY(QFile::setPermissions(file, QFile::ReadOwner | QFile::ReadUser));
        if (QFileInfo(file).isWritable()) {
            QFile::setPermissions(file, before);
            QSKIP("this account can write to anything");
        }
        const bool opened = d.load(file, &error);
        d.addFrame(false);
        const bool saved = d.save(file, &error);
        const QByteArray after = readFile(file);
        QFile::setPermissions(file, before);      // or the folder cannot be cleared away
        QVERIFY(opened);
        QVERIFY(!saved && !error.isEmpty());
        QVERIFY(d.isModified());
        QCOMPARE(after, good);
    }

    void limitsHold()
    {
        Document d;
        for (int i = 0; i < Document::MaxFrames + 50; ++i)
            d.addFrame(i % 2 == 1);
        QCOMPARE(d.frameCount(), int(Document::MaxFrames));
        QCOMPARE(d.current(), Document::MaxFrames - 1);
        for (int i = 0; i < Document::MaxLayers + 10; ++i)
            d.addLayer(i % 3 ? QString() : QString("Layer 2"));
        QCOMPARE(d.layerCount(), int(Document::MaxLayers));
        d.setHold(3, 100000);
        QCOMPARE(d.hold(3), int(Document::MaxHold));
        d.setHold(3, -100000);
        QCOMPARE(d.hold(3), 1);
        d.setPage(QSizeF(-1, 1e12), Qt::green);
        QCOMPARE(d.page, QSizeF(1, 10000));
        d.setFps(1000);
        QCOMPARE(d.fps(), 60);
        d.setFps(-1000);
        QCOMPARE(d.fps(), 1);
        QVERIFY2(broken(d).isEmpty(), qPrintable(broken(d)));
        QVERIFY2(stepProblem(d, [&] { d.addFrame(true); d.addLayer("One too many"); }, 0).isEmpty(), "at the limits");

        // Imported artwork is cut to the same limits.
        QVector<Layer> layers(Document::MaxLayers + 5);
        for (Layer &l : layers)
            l.frames.resize(Document::MaxFrames + 7);
        layers[1].still = true;
        layers[2].name = QString(500, QChar('n'));
        layers[3].frames.resize(2);
        d.adopt(layers, QVector<int>(Document::MaxFrames + 9, 100000), QSizeF(1e9, -3), QColor(), 500);
        QVERIFY2(broken(d).isEmpty(), qPrintable(broken(d)));
        QCOMPARE(d.frameCount(), int(Document::MaxFrames));
        QCOMPARE(d.layerCount(), int(Document::MaxLayers));
        QCOMPARE(d.hold(0), int(Document::MaxHold));
        QCOMPARE(d.page, QSizeF(10000, 1));
        QCOMPARE(d.background, QColor(Qt::white));
        d.adopt(QVector<Layer>(), QVector<int>(), QSizeF(10, 10), Qt::white, 12);
        QVERIFY2(broken(d).isEmpty(), qPrintable(broken(d)));
        d.adopt(QVector<Frame>(Document::MaxFrames * 3), QSizeF(10, 10), Qt::white, 12);
        QCOMPARE(d.frameCount(), int(Document::MaxFrames));
        d.adopt(QVector<Frame>(), QSizeF(10, 10), Qt::white, 12);
        QVERIFY2(broken(d).isEmpty(), qPrintable(broken(d)));
    }

    void historyKeepsOnlyTheNewestSteps()
    {
        Document d;
        for (int i = 0; i < HistoryKept + 150; ++i) {
            d.checkpoint();
            d.strokes().append(Stroke{QPainterPath(QPointF(i, i)), Qt::black, 1});
            d.commit();
        }
        int undone = 0;
        while (d.undo())
            ++undone;
        QCOMPARE(undone, HistoryKept);
        QCOMPARE(d.strokes().size(), 150);        // the oldest steps are the ones forgotten
        int redone = 0;
        while (d.redo())
            ++redone;
        QCOMPARE(redone, HistoryKept);
        QCOMPARE(d.strokes().size(), HistoryKept + 150);

        // Neither history may grow without end, whatever order things are called in.
        for (int round = 0; round < 6; ++round) {
            for (int i = 0; i < HistoryKept + 50; ++i)
                d.checkpoint();
            while (d.undo()) { }
        }
        redone = 0;
        while (d.redo())
            ++redone;
        QVERIFY2(redone <= HistoryKept, qPrintable(QString::number(redone)));
        undone = 0;
        while (d.undo())
            ++undone;
        QVERIFY2(undone <= HistoryKept, qPrintable(QString::number(undone)));
    }

    void aClickThatChangesNothingForgetsNothing()
    {
        Document d;
        for (int i = 0; i < HistoryKept; ++i) {
            d.checkpoint();
            d.strokes().append(Stroke{QPainterPath(QPointF(i, i)), Qt::black, 1});
            d.commit();
        }
        for (int i = 0; i < 5; ++i) {             // the eraser clicked on empty page
            d.checkpoint();
            d.dropCheckpoint();
        }
        int undone = 0;
        while (d.undo())
            ++undone;
        QCOMPARE(undone, HistoryKept);
    }

    // The symbol editor can paste a copy of a symbol that only it knows; "Done" must keep what it shows.
    void symbolsPastedWhileEditingComeAlong()
    {
        Document d;
        const Stroke dot{QPainterPath(QPointF(1, 2)), Qt::red, 2};
        const int id = d.addSymbol("host", {dot});
        Document other;
        const int inner = other.addSymbol("inner", {dot});
        const int outer = other.addSymbol("outer", {other.instance(inner)});
        other.addSymbol("unused", {dot});
        QVERIFY(d.setSymbolShapes(id, {dot, other.instance(outer)}, other.symbols()));
        QCOMPARE(d.symbols().size(), 3);          // outer and inner, not the unused one
        QVERIFY(d.symbol(outer) && d.symbol(inner));
        QCOMPARE(d.expanded({d.instance(id)}).size(), 2);
        QVERIFY(d.undo());                        // one step
        QCOMPARE(d.symbols().size(), 1);
        QCOMPARE(d.symbol(id)->shapes.size(), 1);
    }

    // Thousands of frames of 2000 shapes: a change and its undo must cost what changed, not the whole drawing.
    void bigDrawingsStayQuick()
    {
        QPainterPath path(QPointF(1, 1));
        path.lineTo(20, 30);
        const Stroke shape{path, Qt::black, 2};
        const Frame full(2000, shape);
        QVector<Frame> frames(Document::MaxFrames, full);
        for (int i = 0; i < frames.size(); ++i)
            frames[i][0].width = i + 1;           // every frame its own 2000 shapes, nothing shared
        Document d;
        d.adopt(frames, QSizeF(800, 600), Qt::white, 12);
        frames.clear();
        d.setCurrent(250);
        const QVector<Layer> original = d.layers();

        qint64 checkpoint = 0, edit = 0, commit = 0, undo = 0, redo = 0;
        QElapsedTimer timer;
        const int runs = 40;
        for (int run = 0; run < runs; ++run) {    // the best of many runs: other programs share this computer
            auto lap = [&](qint64 *best) {
                const qint64 took = timer.nsecsElapsed();
                *best = run ? qMin(*best, took) : took;
                timer.start();
            };
            timer.start();
            d.checkpoint();
            lap(&checkpoint);
            d.strokes().append(shape);
            lap(&edit);
            d.commit();
            lap(&commit);
            QVERIFY(d.undo());
            lap(&undo);
            QVERIFY(d.redo());
            lap(&redo);
        }
        const qint64 limit = 5 * 1000 * 1000;
        const QString times = QString("checkpoint %1, change %2, commit %3, undo %4, redo %5 (ns)")
                                  .arg(checkpoint).arg(edit).arg(commit).arg(undo).arg(redo);
        QVERIFY2(checkpoint < limit && edit < limit && commit < limit && undo < limit && redo < limit,
                 qPrintable(times));

        // And not by luck: every frame that was not drawn on is still the very same memory as before.
        QCOMPARE(d.strokes().size(), 2000 + runs);
        for (int f = 0; f < d.frameCount(); ++f)
            if (f != 250)
                QVERIFY(d.layers()[0].frames[f].constData() == original[0].frames[f].constData());
        // So a full history of changes to one frame holds that frame's shapes 200 times, never the drawing.
        for (int i = 0; i < HistoryKept + 20; ++i) {
            d.checkpoint();
            d.strokes().removeLast();
            d.strokes().append(shape);
            d.commit();
        }
        for (int f = 0; f < d.frameCount(); ++f)
            if (f != 250)
                QVERIFY(d.layers()[0].frames[f].constData() == original[0].frames[f].constData());
        int undone = 0;
        timer.start();
        while (d.undo())
            ++undone;
        QCOMPARE(undone, HistoryKept);
        QVERIFY2(timer.elapsed() < 1000, qPrintable(QString::number(timer.elapsed())));
    }
};

DRIFT_TEST(DocumentTests)
#include "test_document.moc"
