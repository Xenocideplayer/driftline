#include "document.h"

#include <QBuffer>
#include <QFile>
#include <QHash>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QSet>
#include <cmath>
#include <functional>

namespace {

const int MaxNameLength = 60;
const qint64 MaxFileBytes = 200 * 1024 * 1024;
// A file may not make us open more pictures than a real drawing could hold in memory anyway.
const int MaxPictures = 4096;
const int MaxPictureSide = 8192;
const qint64 MaxPicturePixels = 4 * qint64(MaxPictureSide) * MaxPictureSide;
const int MaxTextLength = 4000;
const int MaxFamilyLength = 200;
// Symbols within symbols multiply quickly: no drawing is ever shown with more shapes from them than this.
const int MaxExpanded = 200000;

bool sane(double v) { return std::isfinite(v) && std::abs(v) <= 1e7; }

// The saver's side of the same limits: nothing is written that the loader would turn away, because one odd
// shape must never make a whole drawing impossible to open.
double kept(double v) { return std::isnan(v) ? 0.0 : qBound(-1e7, v, 1e7); }

double keptWidth(double width, bool fill)
{
    if (fill)
        return qBound(0.0, kept(width), 9999.0);
    return width > 0 ? qBound(0.01, width, 9999.5) : 0.1;   // a line squeezed to nothing stays as a hairline
}

Layer blankLayer(const QString &name, int frames)
{
    Layer layer;
    layer.name = name;
    layer.frames = QVector<Frame>(frames);
    layer.tweens = QVector<Tween>(frames);
    return layer;
}

// ---------- symbols ----------

int indexOfSymbol(const QVector<Symbol> &symbols, int id)
{
    for (int i = 0; i < symbols.size(); ++i)
        if (symbols[i].id == id)
            return i;
    return -1;
}

// How many levels of symbols a drawing of these shapes shows. -1 when it would reach `forbidden` or is deeper
// than allowed (which includes going round in a circle). `known` saves walking a symbol twice.
int depthOf(const Frame &shapes, const QVector<Symbol> &symbols, int forbidden, QHash<int, int> &known, int level)
{
    int deepest = 0;
    for (const Stroke &s : shapes) {
        if (!s.use)
            continue;
        const int id = s.use->symbol;
        if (id == forbidden || level >= Document::MaxSymbolDepth)
            return -1;
        int depth = known.value(id, -2);
        if (depth == -2) {
            const int i = indexOfSymbol(symbols, id);
            if (i < 0)
                continue;
            depth = depthOf(symbols[i].shapes, symbols, forbidden, known, level + 1);
            if (depth < 0)
                return -1;
            known.insert(id, depth);
        }
        if (level + depth + 1 > Document::MaxSymbolDepth)
            return -1;
        deepest = qMax(deepest, depth + 1);
    }
    return deepest;
}

// The box around what a symbol shows, in its own coordinates. The copies inside it must be up to date.
QRectF boxOf(const Frame &shapes)
{
    QRectF box;
    for (const Stroke &s : shapes) {
        const double pad = s.fill ? 0 : s.width / 2;
        const QRectF part = s.path.controlPointRect().adjusted(-pad, -pad, pad, pad);
        if (!s.path.isEmpty())
            box = box.isNull() ? part : box.united(part);
    }
    return box.isEmpty() ? QRectF(box.center() - QPointF(5, 5), QSizeF(10, 10)) : box;
}

QPainterPath outlineOf(const QRectF &box, const QTransform &place)
{
    QPainterPath path;
    path.addPolygon(place.map(QPolygonF(box)));     // a rectangle's polygon already comes back to its start
    return path;
}

// Gives every placed copy in a drawing the right box. Drawings without copies are not touched at all.
void refreshFrame(Frame &frame, const QHash<int, QRectF> &boxes)
{
    for (int i = 0; i < frame.size(); ++i) {
        const Stroke &s = std::as_const(frame)[i];
        if (!s.use || !boxes.contains(s.use->symbol))
            continue;
        const QPainterPath path = outlineOf(boxes[s.use->symbol], s.use->place);
        if (path != s.path)
            frame[i].path = path;
    }
}

void refreshSymbol(QVector<Symbol> &symbols, int index, QHash<int, QRectF> &boxes, int level)
{
    const int id = symbols[index].id;
    if (boxes.contains(id) || level > Document::MaxSymbolDepth)
        return;
    const Frame shapes = symbols[index].shapes;
    for (const Stroke &s : shapes) {
        const int inner = s.use && !boxes.contains(s.use->symbol) ? indexOfSymbol(symbols, s.use->symbol) : -1;
        if (inner >= 0)
            refreshSymbol(symbols, inner, boxes, level + 1);
    }
    refreshFrame(symbols[index].shapes, boxes);
    boxes.insert(id, boxOf(symbols[index].shapes));
}

void refreshAll(QVector<Symbol> &symbols, QVector<Layer> &layers)
{
    QHash<int, QRectF> boxes;
    for (int i = 0; i < symbols.size(); ++i)
        refreshSymbol(symbols, i, boxes, 0);
    if (boxes.isEmpty())
        return;
    for (int l = 0; l < layers.size(); ++l) {
        for (int f = 0; f < std::as_const(layers)[l].frames.size(); ++f) {
            Frame frame = std::as_const(layers)[l].frames[f];
            const Stroke *before = frame.constData();
            refreshFrame(frame, boxes);
            if (frame.constData() != before)
                layers[l].frames[f] = frame;
        }
    }
}

void collectPictures(const Frame &frame, QHash<qint64, QImage> *found)
{
    for (const Stroke &s : frame) {
        if (s.brush.style() != Qt::TexturePattern)
            continue;
        const QImage image = s.brush.textureImage();
        found->insert(image.cacheKey(), image);
    }
}

bool hasCopies(const Frame &frame)
{
    for (const Stroke &s : frame)
        if (s.use)
            return true;
    return false;
}

void expandInto(Frame *out, const Frame &frame, const QVector<Symbol> &symbols, const QTransform *place, int level,
                int *budget)
{
    for (const Stroke &s : frame) {
        if (level > 0 && (*budget -= 1 + s.path.elementCount() / 16) < 0)
            return;
        if (!s.use) {
            out->append(place ? transformed(s, *place) : s);
            continue;
        }
        const int i = indexOfSymbol(symbols, s.use->symbol);
        if (i < 0 || level > Document::MaxSymbolDepth)
            continue;
        const QTransform inner = place ? s.use->place * *place : s.use->place;
        expandInto(out, symbols[i].shapes, symbols, &inner, level + 1, budget);
    }
}

// Takes out of symbol i the copies of nothing, the ones that lead back to a symbol still being looked at (a
// circle) and the ones nested too deeply. Returns how many levels of symbols are left in it. Every symbol is
// looked at once, so a file full of copies costs no more than reading it.
int pruneSymbol(QVector<Symbol> &symbols, int i, const QHash<int, int> &indexes, QHash<int, int> &depths, int level)
{
    const int Looking = -1;
    depths.insert(i, Looking);
    const Frame shapes = symbols[i].shapes;
    Frame good;
    int deepest = 0;
    for (const Stroke &s : shapes) {
        if (!s.use) {
            good.append(s);
            continue;
        }
        const int inner = indexes.value(s.use->symbol, -1);
        if (inner < 0)
            continue;
        int depth = depths.value(inner, -2);
        if (depth == -2 && level < Document::MaxSymbolDepth)
            depth = pruneSymbol(symbols, inner, indexes, depths, level + 1);
        if (depth < 0 || depth >= Document::MaxSymbolDepth)
            continue;
        good.append(s);
        deepest = qMax(deepest, depth + 1);
    }
    if (good.size() != shapes.size())
        symbols[i].shapes = good;
    depths.insert(i, deepest);
    return deepest;
}

// Keeps a library valid: ids above 0 and unique, names tidy, no symbol inside itself and no copy of nothing.
void normaliseSymbols(QVector<Symbol> &symbols)
{
    QVector<Symbol> kept;
    QHash<int, int> indexes;
    for (const Symbol &s : std::as_const(symbols)) {
        if (s.id <= 0 || indexes.contains(s.id) || kept.size() >= Document::MaxSymbols)
            continue;
        indexes.insert(s.id, kept.size());
        kept.append(s);
        kept.last().name = s.name.left(MaxNameLength);
        if (kept.last().name.isEmpty())
            kept.last().name = "Symbol";
    }
    QHash<int, int> depths;
    for (int i = 0; i < kept.size(); ++i)
        if (!depths.contains(i))
            pruneSymbol(kept, i, indexes, depths, 0);
    symbols = kept;
}

bool usableSound(const SoundClip &clip) { return !clip.data.isEmpty() && clip.data.size() <= Document::MaxSoundBytes; }

SoundClip tidySound(SoundClip clip)
{
    clip.name = clip.name.left(MaxNameLength);
    if (clip.name.isEmpty())
        clip.name = "Sound";
    clip.start = qBound(0, clip.start, Document::MaxFrames - 1);
    clip.volume = std::isnan(clip.volume) ? 1.0 : qBound(0.0, clip.volume, 1.0);
    return clip;
}

void normaliseSounds(QVector<SoundClip> &sounds)
{
    QVector<SoundClip> kept;
    qint64 bytes = 0;
    for (const SoundClip &clip : std::as_const(sounds)) {
        if (!usableSound(clip) || kept.size() >= Document::MaxSounds || bytes + clip.data.size() > Document::MaxSoundBytes)
            continue;
        bytes += clip.data.size();
        kept.append(tidySound(clip));
    }
    sounds = kept;
}

// Makes any set of layers and holds into a valid drawing: same frame count everywhere, limits kept.
void normalise(QVector<Layer> &layers, QVector<int> &holds)
{
    int count = holds.size();
    for (const Layer &l : std::as_const(layers))
        if (!l.still)
            count = qMax(count, int(l.frames.size()));
    count = qBound(1, count, int(Document::MaxFrames));
    holds.resize(count);
    for (int &h : holds)
        h = qBound(1, h, int(Document::MaxHold));
    if (layers.size() > Document::MaxLayers)
        layers.resize(Document::MaxLayers);
    if (layers.isEmpty())
        layers.append(blankLayer("Layer 1", count));
    for (Layer &l : layers) {
        l.frames.resize(l.still ? 1 : count);
        l.tweens.resize(l.frames.size());
        for (int i = 0; i < l.tweens.size(); ++i)
            if (const int ease = std::as_const(l.tweens)[i].ease; ease < -100 || ease > 100)
                l.tweens[i].ease = qBound(-100, ease, 100);
        l.name = l.name.left(MaxNameLength);   // the same length a file keeps, so saving changes nothing
        if (l.name.isEmpty())
            l.name = "Layer";
    }
}

// ---------- JSON ----------

// Each path element is [type, x, y]; full double precision is kept.
QJsonArray pathToJson(const QPainterPath &path)
{
    QJsonArray a;
    for (int i = 0; i < path.elementCount(); ++i) {
        const QPainterPath::Element e = path.elementAt(i);
        a.append(QJsonArray{int(e.type), kept(e.x), kept(e.y)});
    }
    return a;
}

bool pathFromJson(const QJsonValue &value, QPainterPath *path)
{
    const QJsonArray a = value.toArray();
    auto read = [&](int i, QPointF *p) {
        const QJsonArray e = a[i].toArray();
        *p = QPointF(e[1].toDouble(), e[2].toDouble());
        return sane(p->x()) && sane(p->y());
    };
    for (int i = 0; i < a.size(); ++i) {
        QPointF p, c2, end;
        if (!read(i, &p))
            return false;
        const QJsonArray element = a[i].toArray();   // const: only then does reading past a short element stay safe
        switch (element[0].toInt(-1)) {
        case QPainterPath::MoveToElement: path->moveTo(p); break;
        case QPainterPath::LineToElement: path->lineTo(p); break;
        case QPainterPath::CurveToElement:
            if (i + 2 >= a.size() || !read(i + 1, &c2) || !read(i + 2, &end))
                return false;
            path->cubicTo(p, c2, end);
            i += 2;
            break;
        default: return false;
        }
    }
    return true;
}

QJsonArray pointToJson(QPointF p) { return {kept(p.x()), kept(p.y())}; }

bool pointFromJson(const QJsonValue &value, QPointF *p)
{
    const QJsonArray a = value.toArray();
    *p = QPointF(a[0].toDouble(NAN), a[1].toDouble(NAN));
    return a.size() == 2 && sane(p->x()) && sane(p->y());
}

QJsonArray matrixToJson(const QTransform &t)
{
    return {kept(t.m11()), kept(t.m12()), kept(t.m21()), kept(t.m22()), kept(t.dx()), kept(t.dy())};
}

bool matrixFromJson(const QJsonValue &value, QTransform *t)
{
    *t = QTransform();
    if (value.isUndefined())
        return true;
    const QJsonArray a = value.toArray();
    double m[6];
    if (a.size() != 6)
        return false;
    for (int i = 0; i < 6; ++i) {
        m[i] = a[i].toDouble(NAN);
        if (!sane(m[i]))
            return false;
    }
    *t = QTransform(m[0], m[1], m[2], m[3], m[4], m[5]);
    return true;
}

// Pictures are stored once in the file, however many shapes and frames use them.
struct Pictures {
    QVector<QImage> images;
    QHash<qint64, int> index;
    int add(const QImage &image)
    {
        const auto it = index.constFind(image.cacheKey());
        if (it != index.constEnd())
            return *it;
        QImage stored = image;
        if (stored.width() > MaxPictureSide || stored.height() > MaxPictureSide)
            stored = stored.scaled(MaxPictureSide, MaxPictureSide, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        if (stored.depth() > 32)     // 16 bits a channel can be too much for the reader to take back
            stored = stored.convertToFormat(QImage::Format_ARGB32);
        images.append(stored);
        index.insert(image.cacheKey(), images.size() - 1);
        return images.size() - 1;
    }
};

QJsonValue brushToJson(const QBrush &brush, Pictures *pictures)
{
    QJsonObject o;
    QTransform matrix = brush.transform();
    if (brush.style() == Qt::TexturePattern) {
        const QImage image = brush.textureImage();
        if (image.isNull())
            return QJsonValue(QJsonValue::Undefined);
        o["type"] = "image";
        const int i = pictures->add(image);
        o["image"] = i;
        const QSize stored = pictures->images[i].size();
        if (stored != image.size())      // a shrunk picture still covers the same ground
            matrix = QTransform::fromScale(double(image.width()) / stored.width(),
                                           double(image.height()) / stored.height()) * matrix;
    } else if (const QGradient *g = brush.gradient()) {
        if (g->type() == QGradient::LinearGradient) {
            const auto *linear = static_cast<const QLinearGradient *>(g);
            o["type"] = "linear";
            o["from"] = pointToJson(linear->start());
            o["to"] = pointToJson(linear->finalStop());
        } else if (g->type() == QGradient::RadialGradient) {
            const auto *radial = static_cast<const QRadialGradient *>(g);
            o["type"] = "radial";
            o["center"] = pointToJson(radial->center());
            o["radius"] = qBound(1e-6, kept(radial->radius()), 1e7);
            o["focus"] = pointToJson(radial->focalPoint());
        } else {
            return QJsonValue(QJsonValue::Undefined);
        }
        o["spread"] = int(g->spread());
        QJsonArray stops;
        const QGradientStops all = g->stops();
        const int count = qMin(int(all.size()), 256);
        for (int i = 0; i < count; ++i) {          // too many are thinned evenly, keeping both ends
            const QGradientStop &s = all[count < all.size() ? i * (all.size() - 1) / (count - 1) : i];
            stops.append(QJsonArray{s.first, s.second.name(QColor::HexArgb)});
        }
        o["stops"] = stops;
    } else {
        return QJsonValue(QJsonValue::Undefined);
    }
    if (!matrix.isIdentity())
        o["matrix"] = matrixToJson(matrix);
    return o;
}

bool brushFromJson(const QJsonValue &value, const QVector<QImage> &pictures, QBrush *brush)
{
    *brush = QBrush();
    if (value.isUndefined() || value.isNull())
        return true;
    const QJsonObject o = value.toObject();
    const QString type = o["type"].toString();
    QBrush made;
    if (type == "image") {
        const int i = o["image"].toInt(-1);
        if (i < 0 || i >= pictures.size())
            return false;
        made = QBrush(pictures[i]);
    } else if (type == "linear" || type == "radial") {
        QGradientStops stops;
        const QJsonArray list = o["stops"].toArray();
        if (list.isEmpty() || list.size() > 256)
            return false;
        for (const QJsonValue &sv : list) {
            const QJsonArray s = sv.toArray();
            const double at = s[0].toDouble(NAN);
            const QColor c(s[1].toString());
            if (!(at >= 0 && at <= 1) || !c.isValid())
                return false;
            stops.append({at, c});
        }
        const int spread = o["spread"].toInt(0);
        if (spread < 0 || spread > 2)
            return false;
        if (type == "linear") {
            QPointF from, to;
            if (!pointFromJson(o["from"], &from) || !pointFromJson(o["to"], &to))
                return false;
            QLinearGradient g(from, to);
            g.setStops(stops);
            g.setSpread(QGradient::Spread(spread));
            made = QBrush(g);
        } else {
            QPointF center, focus;
            const double radius = o["radius"].toDouble(NAN);
            if (!pointFromJson(o["center"], &center) || !pointFromJson(o["focus"], &focus) || !sane(radius)
                || !(radius > 0))
                return false;
            QRadialGradient g(center, radius);
            g.setFocalPoint(focus);   // set afterwards so it comes back exactly as stored, even outside the circle
            g.setStops(stops);
            g.setSpread(QGradient::Spread(spread));
            made = QBrush(g);
        }
    } else {
        return false;
    }
    QTransform t;
    if (!matrixFromJson(o["matrix"], &t))
        return false;
    made.setTransform(t);
    *brush = made;
    return true;
}

QJsonObject wordsToJson(const EditableText &w)
{
    return {{"text", w.text.left(MaxTextLength)}, {"family", w.family.left(MaxFamilyLength)},
            {"size", qBound(0.01, kept(w.size), 10000.0)},
            {"color", (w.color.isValid() ? w.color : QColor(Qt::black)).name(QColor::HexArgb)},
            {"bold", w.bold}, {"italic", w.italic}, {"place", matrixToJson(w.place)}};
}

bool wordsFromJson(const QJsonValue &value, QSharedPointer<const EditableText> *words)
{
    if (value.isUndefined())
        return true;
    const QJsonObject o = value.toObject();
    EditableText w;
    w.text = o["text"].toString().left(MaxTextLength);
    w.family = o["family"].toString().left(MaxFamilyLength);
    w.size = o["size"].toDouble(NAN);
    w.color = QColor(o["color"].toString());
    w.bold = o["bold"].toBool();
    w.italic = o["italic"].toBool();
    if (!(w.size > 0 && w.size <= 10000) || !w.color.isValid() || !matrixFromJson(o["place"], &w.place))
        return false;
    *words = QSharedPointer<const EditableText>::create(w);
    return true;
}

QJsonArray frameToJson(const Frame &frame, Pictures *pictures, const QSet<int> &symbols)
{
    QJsonArray list;
    for (const Stroke &s : frame) {
        if (s.use && !symbols.contains(s.use->symbol))
            continue;                   // a copy of a symbol that is not there shows nothing and is not kept
        QJsonObject o{{"color", s.color.name(QColor::HexArgb)}, {"width", keptWidth(s.width, s.fill)}};
        if (s.use) {                    // its box is worked out again from the symbol when the file is opened
            o["symbol"] = s.use->symbol;
            o["place"] = matrixToJson(s.use->place);
        } else {
            o["path"] = pathToJson(s.path);
        }
        if (s.cap == Qt::FlatCap || s.cap == Qt::SquareCap)
            o["cap"] = s.cap == Qt::FlatCap ? "flat" : "square";
        if (s.join == Qt::MiterJoin || s.join == Qt::BevelJoin)
            o["join"] = s.join == Qt::MiterJoin ? "miter" : "bevel";
        if (s.words)
            o["words"] = wordsToJson(*s.words);
        if (s.fill)
            o["fill"] = true;
        if (s.path.fillRule() == Qt::WindingFill)   // kept for lines too: a line can be turned into a fill later
            o["winding"] = true;
        const QJsonValue brush = brushToJson(s.brush, pictures);
        if (!brush.isUndefined())
            o["brush"] = brush;
        list.append(o);
    }
    return list;
}

bool frameFromJson(const QJsonValue &value, const QVector<QImage> &pictures, Frame *frame)
{
    for (const QJsonValue &v : value.toArray()) {
        const QJsonObject o = v.toObject();
        Stroke s;
        s.color = QColor(o["color"].toString());
        s.width = o["width"].toDouble();
        s.fill = o["fill"].toBool();
        const QString cap = o["cap"].toString(), join = o["join"].toString();
        s.cap = cap == "flat" ? Qt::FlatCap : cap == "square" ? Qt::SquareCap : Qt::RoundCap;
        s.join = join == "miter" ? Qt::MiterJoin : join == "bevel" ? Qt::BevelJoin : Qt::RoundJoin;
        if (o.contains("symbol")) {
            SymbolUse use;
            use.symbol = o["symbol"].toInt();
            if (use.symbol <= 0 || !matrixFromJson(o["place"], &use.place))
                return false;
            s.use = QSharedPointer<const SymbolUse>::create(use);
            s.fill = true;
        }
        if (!wordsFromJson(o["words"], &s.words))
            return false;
        if ((!s.use && !pathFromJson(o["path"], &s.path)) || !s.color.isValid()
            || !((s.fill || s.width > 0) && s.width >= 0 && s.width < 10000)
            || !brushFromJson(o["brush"], pictures, &s.brush))
            return false;
        if (o["winding"].toBool())
            s.path.setFillRule(Qt::WindingFill);
        frame->append(s);
    }
    return true;
}

// Reads every picture's size before opening any, so a file that claims enormous or endless pictures is turned
// away without the memory for them ever being asked for.
bool picturesFromJson(const QJsonValue &value, QVector<QImage> *pictures)
{
    const QJsonArray list = value.toArray();
    if (list.size() > MaxPictures)
        return false;
    QVector<QByteArray> files;
    qint64 pixels = 0;
    for (const QJsonValue &v : list) {
        files.append(QByteArray::fromBase64(v.toString().toLatin1()));
        QBuffer buffer(&files.last());
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer, "png");
        reader.setAutoDetectImageFormat(false);   // nothing but PNG is ever written
        const QSize size = reader.size();
        if (size.isEmpty() || size.width() > MaxPictureSide || size.height() > MaxPictureSide)
            return false;
        const bool deep = QImage::toPixelFormat(reader.imageFormat()).bitsPerPixel() > 32;
        pixels += qint64(size.width()) * size.height() * (deep ? 2 : 1);
        if (pixels > MaxPicturePixels)
            return false;
    }
    QHash<QByteArray, QImage> opened;     // a picture stored twice (by an older Driftline) is opened once
    for (const QByteArray &png : std::as_const(files)) {
        QImage &image = opened[png];
        if (image.isNull())
            image = QImage::fromData(png, "PNG");
        if (image.depth() > 32)
            image = image.convertToFormat(QImage::Format_ARGB32);
        if (image.isNull())
            return false;
        pictures->append(image);
    }
    return true;
}

} // namespace

Stroke transformed(const Stroke &stroke, const QTransform &matrix)
{
    Stroke out = stroke;
    out.path = matrix.map(stroke.path);
    out.path.setFillRule(stroke.path.fillRule());
    if (stroke.words) {
        EditableText words = *stroke.words;
        words.place = words.place * matrix;
        out.words = QSharedPointer<const EditableText>::create(words);
    }
    if (stroke.use)
        out.use = QSharedPointer<const SymbolUse>::create(SymbolUse{stroke.use->symbol, stroke.use->place * matrix});
    if (!stroke.fill)
        out.width = stroke.width * std::sqrt(std::abs(matrix.determinant()));
    if (stroke.brush.style() != Qt::NoBrush)
        out.brush.setTransform(stroke.brush.transform() * matrix);
    return out;
}

bool sameStroke(const Stroke &a, const Stroke &b)
{
    const bool words = a.words == b.words || (a.words && b.words && *a.words == *b.words);
    const bool use = a.use == b.use
                     || (a.use && b.use && a.use->symbol == b.use->symbol && a.use->place == b.use->place);
    return a.fill == b.fill && a.color == b.color && a.width == b.width && a.cap == b.cap && a.join == b.join
           && words && use && a.brush == b.brush && a.path == b.path;
}

bool operator==(const EditableText &a, const EditableText &b)
{
    return a.text == b.text && a.family == b.family && a.size == b.size && a.color == b.color && a.bold == b.bold
           && a.italic == b.italic && a.place == b.place;
}

bool sameFrame(const Frame &a, const Frame &b)
{
    if (a.size() != b.size())
        return false;
    for (int i = 0; i < a.size(); ++i)
        if (!sameStroke(a[i], b[i]))
            return false;
    return true;
}

Document::Document(QObject *parent) : QObject(parent), m_layers{blankLayer("Layer 1", 1)}, m_holds{1} {}

// ---------- frames ----------

void Document::setCurrent(int index)
{
    index = qBound(0, index, frameCount() - 1);
    if (index == m_current)
        return;
    m_current = index;
    emit changed();
}

void Document::setFps(int fps)
{
    fps = qBound(1, fps, 60);
    if (fps == m_fps)
        return;
    m_fps = fps;
    emit changed();
}

void Document::setPage(QSizeF size, const QColor &color)
{
    size = QSizeF(qBound(1.0, size.width(), 10000.0), qBound(1.0, size.height(), 10000.0));
    if (!color.isValid() || (size == page && color == background))
        return;
    checkpoint();
    page = size;
    background = color;
    commit();
}

void Document::addFrame(bool copy)
{
    if (frameCount() >= MaxFrames)
        return;
    checkpoint();
    // A copy of a gliding frame is the next pose along the way, so it gets the same time to glide in.
    bool gliding = false;
    for (const Layer &l : std::as_const(m_layers))
        gliding = gliding || (copy && !l.still && l.tweens[m_current].on);
    const int ticks = gliding ? m_holds[m_current] : 1;
    for (Layer &l : m_layers) {
        if (l.still)
            continue;
        l.frames.insert(m_current + 1, copy ? Frame(l.frames[m_current]) : Frame());
        l.tweens.insert(m_current + 1, copy ? Tween(l.tweens[m_current]) : Tween());
    }
    for (int i = 0; i < m_sounds.size(); ++i)     // sounds stay with the frame they start on
        if (std::as_const(m_sounds)[i].start > m_current && m_sounds[i].start < MaxFrames - 1)
            ++m_sounds[i].start;
    m_holds.insert(m_current + 1, ticks);
    ++m_current;
    commit();
}

void Document::removeFrame()
{
    if (frameCount() == 1) {
        bool any = false;
        for (const Layer &l : std::as_const(m_layers))
            any = any || (!l.still && (!l.frames[0].isEmpty() || l.tweens[0].on));
        if (!any)
            return;
        checkpoint();
        for (Layer &l : m_layers) {
            if (!l.still) {
                l.frames[0].clear();
                l.tweens[0] = Tween();
            }
        }
        m_holds[0] = 1;
    } else {
        checkpoint();
        for (Layer &l : m_layers) {
            if (!l.still) {
                l.frames.removeAt(m_current);
                l.tweens.removeAt(m_current);
            }
        }
        const bool last = m_current == frameCount() - 1;
        if (last)
            for (Layer &l : m_layers)
                if (!l.still && !l.tweens.isEmpty())
                    l.tweens.last().on = false;
        for (int i = 0; i < m_sounds.size(); ++i) {
            const int at = std::as_const(m_sounds)[i].start;
            if (at > m_current || (last && at == m_current))
                --m_sounds[i].start;
        }
        m_holds.removeAt(m_current);
        m_current = qMin(m_current, frameCount() - 1);
    }
    commit();
}

void Document::moveFrame(int from, int to)
{
    if (from < 0 || to < 0 || from >= frameCount() || to >= frameCount() || from == to)
        return;
    checkpoint();
    for (Layer &l : m_layers) {
        if (!l.still) {
            l.frames.move(from, to);
            l.tweens.move(from, to);
        }
    }
    for (int i = 0; i < m_sounds.size(); ++i) {
        const int at = std::as_const(m_sounds)[i].start;
        const int now = at == from                    ? to
                        : from < at && to >= at       ? at - 1
                        : from > at && to <= at       ? at + 1
                                                      : at;
        if (now != at)
            m_sounds[i].start = now;
    }
    m_holds.move(from, to);
    if (m_current == from)
        m_current = to;
    else if (from < m_current && to >= m_current)
        --m_current;
    else if (from > m_current && to <= m_current)
        ++m_current;
    commit();
}

void Document::setHold(int frame, int ticks)
{
    ticks = qBound(1, ticks, int(MaxHold));
    if (frame < 0 || frame >= frameCount() || m_holds[frame] == ticks)
        return;
    checkpoint();
    m_holds[frame] = ticks;
    if (ticks < 2)
        for (Layer &l : m_layers)
            if (!l.still && std::as_const(l).tweens[frame].on)
                l.tweens[frame].on = false;
    commit();
}

int Document::totalTicks() const
{
    int total = 0;
    for (int h : m_holds)
        total += h;
    return total;
}

// ---------- layers ----------

void Document::setCurrentLayer(int index)
{
    index = qBound(0, index, layerCount() - 1);
    if (index == m_layer)
        return;
    m_layer = index;
    emit changed();
}

void Document::addLayer(const QString &name)
{
    if (layerCount() >= MaxLayers)
        return;
    QString unique = name.trimmed().left(MaxNameLength);
    for (int k = layerCount() + 1; unique.isEmpty(); ++k) {
        unique = QString("Layer %1").arg(k);
        for (const Layer &l : std::as_const(m_layers))
            if (l.name == unique)
                unique.clear();
    }
    checkpoint();
    m_layers.insert(m_layer + 1, blankLayer(unique, frameCount()));
    ++m_layer;
    commit();
}

void Document::removeLayer(int index)
{
    if (index < 0 || index >= layerCount())
        return;
    if (layerCount() == 1) {
        bool any = false;
        for (const Frame &f : std::as_const(m_layers[0].frames))
            any = any || !f.isEmpty();
        if (!any)
            return;
        checkpoint();
        for (Frame &f : m_layers[0].frames)
            f.clear();
        m_layers[0].tweens = QVector<Tween>(m_layers[0].frames.size());
    } else {
        checkpoint();
        m_layers.removeAt(index);
        if (m_layer > index || m_layer == layerCount())
            --m_layer;
    }
    commit();
}

void Document::moveLayer(int from, int to)
{
    if (from < 0 || to < 0 || from >= layerCount() || to >= layerCount() || from == to)
        return;
    checkpoint();
    m_layers.move(from, to);
    if (m_layer == from)
        m_layer = to;
    else if (from < m_layer && to >= m_layer)
        --m_layer;
    else if (from > m_layer && to <= m_layer)
        ++m_layer;
    commit();
}

void Document::renameLayer(int index, const QString &name)
{
    const QString tidy = name.trimmed().left(MaxNameLength);
    if (index < 0 || index >= layerCount() || tidy.isEmpty() || tidy == m_layers[index].name)
        return;
    checkpoint();
    m_layers[index].name = tidy;
    commit();
}

void Document::setLayerVisible(int index, bool on)
{
    if (index < 0 || index >= layerCount() || m_layers[index].visible == on)
        return;
    m_layers[index].visible = on;
    touch();
    emit changed();
}

void Document::setLayerLocked(int index, bool on)
{
    if (index < 0 || index >= layerCount() || m_layers[index].locked == on)
        return;
    m_layers[index].locked = on;
    touch();
    emit changed();
}

void Document::setLayerStill(int index, bool on)
{
    if (index < 0 || index >= layerCount() || m_layers[index].still == on)
        return;
    checkpoint();
    Layer &l = m_layers[index];
    const Frame shown = l.frames[l.still ? 0 : m_current];
    if (on)
        l.frames = QVector<Frame>(1, shown);
    else
        l.frames = QVector<Frame>(frameCount(), shown);
    l.tweens = QVector<Tween>(l.frames.size());
    l.still = on;
    commit();
}

bool Document::canDraw() const
{
    const Layer &l = m_layers[m_layer];
    return l.visible && !l.locked;
}

// ---------- drawings ----------

Frame &Document::strokes()
{
    Layer &l = m_layers[m_layer];
    return l.frames[l.still ? 0 : m_current];
}

const Frame &Document::strokes() const { return drawing(m_layer, m_current); }

const Frame &Document::drawing(int layer, int frame) const
{
    const Layer &l = m_layers[layer];
    return l.frames[l.still ? 0 : frame];
}

Frame Document::flattened(int frame, bool visibleOnly) const
{
    Frame all;
    for (int i = 0; i < m_layers.size(); ++i)
        if (m_layers[i].visible || !visibleOnly)
            all += drawing(i, frame);
    return all;
}

bool Document::isBlank() const
{
    if (frameCount() != 1)
        return false;
    for (const Layer &l : m_layers)
        if (!l.frames[0].isEmpty())
            return false;
    return true;
}

// ---------- tweens ----------

Tween Document::tween(int layer, int frame) const
{
    if (layer < 0 || layer >= layerCount() || m_layers[layer].still || frame < 0 || frame >= frameCount())
        return Tween();
    return m_layers[layer].tweens[frame];
}

void Document::setTween(int layer, int frame, bool on, int ease, int atLeast)
{
    if (layer < 0 || layer >= layerCount() || m_layers[layer].still || frame < 0 || frame >= frameCount())
        return;
    ease = qBound(-100, ease, 100);
    const Tween now = tween(layer, frame);
    atLeast = qBound(1, atLeast, int(MaxHold));
    if (now.on == on && now.ease == ease && m_holds[frame] >= atLeast)
        return;
    checkpoint();
    m_layers[layer].tweens[frame] = Tween{on, ease};
    m_holds[frame] = qMax(m_holds[frame], atLeast);
    commit();
}

// ---------- symbols ----------

int Document::symbolIndex(int id) const { return indexOfSymbol(m_symbols, id); }

const Symbol *Document::symbol(int id) const
{
    const int i = symbolIndex(id);
    return i < 0 ? nullptr : &m_symbols[i];
}

void Document::refreshInstances() { refreshAll(m_symbols, m_layers); }

static int newSymbolId(const QVector<Symbol> &symbols)
{
    // Random, so that a copy left on the clipboard never turns into some other drawing's symbol.
    int id = 0;
    while (id <= 0 || indexOfSymbol(symbols, id) >= 0)
        id = int(QRandomGenerator::global()->generate() & 0x7fffffff);
    return id;
}

// A name left empty is numbered, skipping numbers in use (deleting a symbol leaves a gap behind).
static QString symbolName(const QString &name, const QVector<Symbol> &symbols)
{
    QString tidy = name.trimmed().left(MaxNameLength);
    for (int number = symbols.size() + 1; tidy.isEmpty(); ++number) {
        tidy = QString("Symbol %1").arg(number);
        for (const Symbol &s : symbols)
            if (s.name == tidy)
                tidy.clear();
    }
    return tidy;
}

int Document::addSymbol(const QString &name, const Frame &shapes)
{
    QHash<int, int> known;
    if (m_symbols.size() >= MaxSymbols || depthOf(shapes, m_symbols, 0, known, 0) < 0)
        return 0;
    const int id = newSymbolId(m_symbols);
    checkpoint();
    m_symbols.append(Symbol{id, symbolName(name, m_symbols), shapes});
    refreshInstances();
    commit();
    return id;
}

bool Document::setSymbolShapes(int id, const Frame &shapes, const QVector<Symbol> &brought)
{
    const int i = symbolIndex(id);
    if (i < 0)
        return false;
    // Copies pasted while editing may be of symbols only the editor knows: find those, however deep.
    QVector<Symbol> library = m_symbols;
    QVector<Frame> look{shapes};
    while (!look.isEmpty()) {
        const Frame frame = look.takeLast();
        for (const Stroke &s : frame) {
            if (!s.use || indexOfSymbol(library, s.use->symbol) >= 0)
                continue;
            const int found = indexOfSymbol(brought, s.use->symbol);
            if (found >= 0) {
                library.append(brought[found]);
                look.append(brought[found].shapes);
            }
        }
    }
    QHash<int, int> known;
    if (library.size() > MaxSymbols || depthOf(shapes, library, id, known, 0) < 0)
        return false;
    checkpoint();
    m_symbols = library;
    m_symbols[i].shapes = shapes;
    // The symbols around this one must not end up too deep either.
    for (const Symbol &s : std::as_const(m_symbols)) {
        QHash<int, int> depths;
        if (depthOf(s.shapes, m_symbols, s.id, depths, 0) < 0) {
            restoreCheckpoint();
            dropCheckpoint();
            return false;
        }
    }
    refreshInstances();
    commit();
    return true;
}

bool Document::renameSymbol(int id, const QString &name)
{
    const int i = symbolIndex(id);
    const QString tidy = name.trimmed().left(MaxNameLength);
    if (i < 0 || tidy.isEmpty() || tidy == m_symbols[i].name)
        return false;
    checkpoint();
    m_symbols[i].name = tidy;
    commit();
    return true;
}

bool Document::removeSymbol(int id)
{
    const int gone = symbolIndex(id);
    if (gone < 0)
        return false;
    qint64 copies = 0;
    const auto tally = [&copies, id](const Frame &frame) {
        for (const Stroke &s : frame)
            copies += s.use && s.use->symbol == id;
    };
    for (const Layer &l : std::as_const(m_layers))
        for (const Frame &frame : l.frames)
            tally(frame);
    for (const Symbol &s : std::as_const(m_symbols))
        tally(s.shapes);
    if (copies * m_symbols[gone].shapes.size() > 10 * qint64(MaxExpanded))
        return false;
    checkpoint();
    const QVector<Symbol> library = m_symbols;
    auto breakUp = [&](const Frame &frame, Frame *out) {
        bool found = false;
        for (const Stroke &s : frame)
            found = found || (s.use && s.use->symbol == id);
        if (!found)
            return false;
        for (const Stroke &s : frame) {
            if (!s.use || s.use->symbol != id) {
                out->append(s);
                continue;
            }
            for (const Stroke &part : library[gone].shapes)     // copies inside it stay copies
                out->append(transformed(part, s.use->place));
        }
        return true;
    };
    for (int l = 0; l < m_layers.size(); ++l) {
        for (int f = 0; f < std::as_const(m_layers)[l].frames.size(); ++f) {
            Frame out;
            if (breakUp(std::as_const(m_layers)[l].frames[f], &out))
                m_layers[l].frames[f] = out;
        }
    }
    for (int i = 0; i < m_symbols.size(); ++i) {
        Frame out;
        if (i != gone && breakUp(library[i].shapes, &out))
            m_symbols[i].shapes = out;
    }
    m_symbols.removeAt(gone);
    refreshInstances();
    commit();
    return true;
}

Stroke Document::instance(int id, const QTransform &place) const
{
    Stroke s;
    const Symbol *found = symbol(id);
    if (!found)
        return s;
    s.use = QSharedPointer<const SymbolUse>::create(SymbolUse{id, place});
    s.path = outlineOf(boxOf(found->shapes), place);
    s.fill = true;
    s.color = QColor(0, 0, 0, 0);
    return s;
}

int Document::convertToSymbol(const QVector<int> &which, const QString &name)
{
    const Frame drawing = std::as_const(*this).strokes();
    QVector<bool> picked(drawing.size(), false);
    for (int i : which)
        if (i >= 0 && i < drawing.size())
            picked[i] = true;
    Frame inside, rest;
    int at = 0;
    for (int i = 0; i < drawing.size(); ++i) {
        if (picked[i]) {
            inside.append(drawing[i]);
            at = rest.size();
        } else {
            rest.append(drawing[i]);
        }
    }
    QHash<int, int> known;
    const int depth = depthOf(inside, m_symbols, 0, known, 0);
    if (inside.isEmpty() || m_symbols.size() >= MaxSymbols || depth < 0 || depth >= MaxSymbolDepth)
        return 0;
    // The symbol's own middle is (0, 0), so turning or sizing a copy happens about its middle.
    const QPointF middle = boxOf(inside).center();
    for (Stroke &s : inside)
        s = transformed(s, QTransform::fromTranslate(-middle.x(), -middle.y()));
    const int id = newSymbolId(m_symbols);
    checkpoint();
    m_symbols.append(Symbol{id, symbolName(name, m_symbols), inside});
    rest.insert(at, instance(id, QTransform::fromTranslate(middle.x(), middle.y())));
    strokes() = rest;
    refreshInstances();
    commit();
    return id;
}

bool Document::breakApart(int index)
{
    const Frame drawing = std::as_const(*this).strokes();
    if (index < 0 || index >= drawing.size() || !drawing[index].use)
        return false;
    const int i = symbolIndex(drawing[index].use->symbol);
    if (i < 0)
        return false;
    Frame out = drawing.mid(0, index);
    for (const Stroke &part : m_symbols[i].shapes)
        out.append(transformed(part, drawing[index].use->place));
    out += drawing.mid(index + 1);
    checkpoint();
    strokes() = out;
    commit();
    return true;
}

Frame Document::expanded(const Frame &frame) const
{
    if (!hasCopies(frame))
        return frame;
    Frame out;
    int budget = MaxExpanded;
    expandInto(&out, frame, m_symbols, nullptr, 0, &budget);
    return out;
}

// ---------- sounds ----------

bool Document::addSound(const SoundClip &clip)
{
    qint64 bytes = clip.data.size();
    for (const SoundClip &c : std::as_const(m_sounds))
        bytes += c.data.size();
    if (!usableSound(clip) || m_sounds.size() >= MaxSounds || bytes > MaxSoundBytes)
        return false;
    checkpoint();
    m_sounds.append(tidySound(clip));
    commit();
    return true;
}

bool Document::setSound(int index, const SoundClip &clip)
{
    if (index < 0 || index >= m_sounds.size() || !usableSound(clip))
        return false;
    qint64 bytes = clip.data.size();
    for (int i = 0; i < m_sounds.size(); ++i)
        if (i != index)
            bytes += std::as_const(m_sounds)[i].data.size();
    if (bytes > MaxSoundBytes)
        return false;
    const SoundClip tidy = tidySound(clip);
    const SoundClip &old = std::as_const(m_sounds)[index];
    if (tidy.name == old.name && tidy.data == old.data && tidy.start == old.start && tidy.volume == old.volume)
        return true;
    checkpoint();
    m_sounds[index] = tidy;
    commit();
    return true;
}

void Document::removeSound(int index)
{
    if (index < 0 || index >= m_sounds.size())
        return;
    checkpoint();
    m_sounds.removeAt(index);
    commit();
}

// ---------- undo ----------

void Document::restore(const State &s)
{
    m_layers = s.layers;
    m_holds = s.holds;
    m_current = s.current;
    m_layer = s.layer;
    page = s.page;
    background = s.background;
    m_revision = s.revision;
    m_symbols = s.symbols;
    m_sounds = s.sounds;
}

// Both histories forget their oldest step when full, so neither can grow without end.
void Document::trim(QVector<State> &history, int spare) const
{
    if (history.isEmpty())
        return;
    // Adding or removing a frame in an enormous drawing copies a list of every drawing in it: keep fewer steps
    // then, so that the history stays within a few hundred megabytes.
    const int drawings = qMax(1, int(history.last().layers.size() * history.last().holds.size()));
    const int steps = qBound(30, 10000000 / drawings, int(MaxHistory));
    while (history.size() > steps + spare)
        history.removeFirst();
}

// Not trimmed until the change is kept: a click that changes nothing must not push the oldest step out.
void Document::checkpoint()
{
    m_undo.append(state());
    trim(m_undo, 1);
}

// A tool may have pasted a copy made before its symbol changed, or pulled a box out of shape.
void Document::refreshShown()
{
    const Frame shown = std::as_const(*this).strokes();
    if (!hasCopies(shown))
        return;
    QHash<int, QRectF> boxes;
    for (const Stroke &s : shown)
        if (const Symbol *found = s.use ? symbol(s.use->symbol) : nullptr)
            boxes.insert(found->id, boxOf(found->shapes));
    Frame tidy = shown;
    refreshFrame(tidy, boxes);
    if (tidy.constData() != shown.constData())
        strokes() = tidy;
}

void Document::commit()
{
    refreshShown();
    if (!m_undo.isEmpty()) {
        trim(m_undo);
    }
    m_redo.clear();
    touch();
    emit changed();
}

void Document::dropCheckpoint()
{
    if (!m_undo.isEmpty())
        m_undo.removeLast();
}

void Document::restoreCheckpoint()
{
    if (!m_undo.isEmpty())
        restore(m_undo.last());
}

bool Document::undo()
{
    if (m_undo.isEmpty())
        return false;
    // Show the frame and layer the undone change was made on, so the effect is visible.
    m_redo.append(state());
    trim(m_redo);
    restore(m_undo.takeLast());
    emit changed();
    return true;
}

bool Document::redo()
{
    if (m_redo.isEmpty())
        return false;
    m_undo.append(state());
    trim(m_undo);
    restore(m_redo.takeLast());
    emit changed();
    return true;
}

// ---------- files ----------

void Document::clear()
{
    m_layers = {blankLayer("Layer 1", 1)};
    m_holds = {1};
    m_symbols.clear();
    m_sounds.clear();
    m_copied.clear();
    m_current = 0;
    m_layer = 0;
    m_fps = 12;
    page = QSizeF(800, 600);
    background = Qt::white;
    m_undo.clear();
    m_redo.clear();
    touch();
    m_savedRevision = m_revision;
    m_savedFps = m_fps;
    emit changed();
}

void Document::adopt(const QVector<Layer> &layers, const QVector<int> &holds, QSizeF size, const QColor &color, int fps,
                     const QVector<Symbol> &symbols, const QVector<SoundClip> &sounds)
{
    clear();
    m_layers = layers;
    m_holds = holds;
    normalise(m_layers, m_holds);
    m_symbols = symbols;
    normaliseSymbols(m_symbols);
    refreshInstances();
    m_sounds = sounds;
    normaliseSounds(m_sounds);
    page = QSizeF(qBound(1.0, size.width(), 10000.0), qBound(1.0, size.height(), 10000.0));
    background = color.isValid() ? color : QColor(Qt::white);
    m_fps = qBound(1, fps, 60);
    m_layer = m_layers.size() - 1;
    touch();   // nothing like it is in any file yet
    emit changed();
}

void Document::adopt(const QVector<Frame> &frames, QSizeF size, const QColor &color, int fps)
{
    Layer layer = blankLayer("Layer 1", 0);
    layer.frames = frames.mid(0, MaxFrames);
    adopt(QVector<Layer>{layer}, QVector<int>(), size, color, fps);
}

bool Document::save(const QString &file, QString *error)
{
    if (!saveCopy(file, error))
        return false;
    m_savedRevision = m_revision;
    m_savedFps = m_fps;
    emit statusChanged();
    return true;
}

bool Document::saveCopy(const QString &file, QString *error) const
{
    Pictures pictures;
    QSet<int> ids;
    for (const Symbol &s : m_symbols)
        ids.insert(s.id);
    QJsonArray symbols;
    for (const Symbol &s : m_symbols)
        symbols.append(QJsonObject{{"id", s.id}, {"name", s.name}, {"shapes", frameToJson(s.shapes, &pictures, ids)}});
    QJsonArray sounds;
    for (const SoundClip &s : m_sounds)
        sounds.append(QJsonObject{{"name", s.name}, {"start", s.start}, {"volume", s.volume},
                                  {"data", QString::fromLatin1(s.data.toBase64())}});
    QJsonArray layers;
    QHash<const Stroke *, int> written;      // drawings shared between frames are written once, then by number
    int distinct = 0;
    bool repeats = false;
    for (const Layer &l : std::as_const(m_layers)) {
        QJsonArray frames;
        for (const Frame &frame : l.frames) {
            const auto before = frame.isEmpty() ? written.constEnd() : written.constFind(frame.constData());
            if (before != written.constEnd()) {
                frames.append(before.value());
                repeats = true;
                continue;
            }
            const QJsonArray drawn = frameToJson(frame, &pictures, ids);
            if (!drawn.isEmpty()) {
                if (!frame.isEmpty())
                    written.insert(frame.constData(), distinct);
                ++distinct;
            }
            frames.append(drawn);
        }
        QJsonObject o{{"name", l.name}, {"visible", l.visible}, {"locked", l.locked},
                      {"still", l.still}, {"frames", frames}};
        QJsonArray tweens;             // only the frames that have something to say: [frame, on, ease]
        for (int f = 0; f < l.tweens.size() && !l.still; ++f)
            if (l.tweens[f].on || l.tweens[f].ease)
                tweens.append(QJsonArray{f, l.tweens[f].on, l.tweens[f].ease});
        if (!tweens.isEmpty())
            o["tweens"] = tweens;
        layers.append(o);
    }
    QJsonArray holds;
    for (int h : std::as_const(m_holds))
        holds.append(h);
    qint64 pixels = 0;
    for (const QImage &image : std::as_const(pictures.images))
        pixels += qint64(image.width()) * image.height();
    if (pictures.images.size() > MaxPictures || pixels > MaxPicturePixels) {
        *error = "The drawing holds more pictures than can be opened again. Remove some and save again.";
        return false;
    }
    QJsonArray images;
    for (const QImage &image : std::as_const(pictures.images)) {
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        if (!image.save(&buffer, "PNG")) {   // better no file than one that cannot be opened again
            *error = "A picture in the drawing could not be stored.";
            return false;
        }
        images.append(QString::fromLatin1(png.toBase64()));
    }
    QJsonObject root{{"format", "driftline"}, {"version", repeats ? 4 : 3}, {"fps", m_fps},
                     {"page", QJsonArray{page.width(), page.height()}},
                     {"background", background.name(QColor::HexArgb)}, {"holds", holds}, {"layers", layers}};
    if (!images.isEmpty())
        root["images"] = images;
    if (!symbols.isEmpty())
        root["symbols"] = symbols;
    if (!sounds.isEmpty())
        root["sounds"] = sounds;
    const QByteArray data = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (data.size() > MaxFileBytes) {
        *error = "The drawing is too large to be opened again. Remove some frames, pictures or sounds and save again.";
        return false;
    }
    QSaveFile f(file);
    if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit()) {
        *error = f.errorString();
        return false;
    }
    return true;
}

bool Document::load(const QString &file, QString *error)
{
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly)) {
        *error = f.errorString();
        return false;
    }
    if (f.size() > MaxFileBytes) {
        *error = "The file is too large.";
        return false;
    }
    // Not readAll(): on something endless (a device, a pipe) that would never stop.
    const QByteArray data = f.read(f.size());
    const QJsonDocument json = QJsonDocument::fromJson(data);
    const QJsonObject root = json.object();
    const int version = root["version"].toInt();
    if (root["format"].toString() != "driftline" || version < 1) {
        // Someone's own drawing, cut short or garbled, should not be called somebody else's kind of file.
        *error = json.isNull() && data.contains("\"format\":\"driftline\"") ? "The drawing is damaged."
                                                                           : "This is not a Driftline drawing.";
        return false;
    }
    if (version > 4) {
        *error = "This drawing was made with a newer Driftline.";
        return false;
    }
    const QString damaged = "The drawing is damaged.";

    QVector<QImage> pictures;
    if (!picturesFromJson(root["images"], &pictures)) {
        *error = damaged;
        return false;
    }

    QVector<Layer> layers;
    QVector<int> holds;
    if (version == 1) {
        // The first format: one layer, one array of frames.
        const QJsonArray frames = root["frames"].toArray();
        if (frames.isEmpty() || frames.size() > MaxFrames) {   // checked first: no work for a file of endless frames
            *error = damaged;
            return false;
        }
        Layer layer = blankLayer("Layer 1", 0);
        for (const QJsonValue &fv : frames) {
            Frame frame;
            if (!frameFromJson(fv, pictures, &frame)) {
                *error = damaged;
                return false;
            }
            layer.frames.append(frame);
        }
        layers.append(layer);
    } else {
        for (const QJsonValue &v : root["holds"].toArray())
            holds.append(v.toInt(1));
        const QJsonArray list = root["layers"].toArray();
        if (holds.isEmpty() || holds.size() > MaxFrames || list.isEmpty() || list.size() > MaxLayers) {
            *error = damaged;
            return false;
        }
        QVector<Frame> drawn;       // every drawing read so far, for frames that give one by its number
        for (const QJsonValue &lv : list) {
            const QJsonObject o = lv.toObject();
            Layer layer;
            layer.name = o["name"].toString().left(MaxNameLength);
            layer.visible = o["visible"].toBool(true);
            layer.locked = o["locked"].toBool(false);
            layer.still = o["still"].toBool(false);
            const QJsonArray frames = o["frames"].toArray();
            if (frames.size() != (layer.still ? 1 : holds.size())) {
                *error = damaged;
                return false;
            }
            for (const QJsonValue &fv : frames) {
                Frame frame;
                if (fv.isDouble() && version >= 4) {
                    const int n = fv.toInt(-1);
                    if (n < 0 || n >= drawn.size()) {
                        *error = damaged;
                        return false;
                    }
                    frame = drawn[n];
                } else if (!frameFromJson(fv, pictures, &frame)) {
                    *error = damaged;
                    return false;
                } else if (!fv.toArray().isEmpty()) {
                    drawn.append(frame);
                }
                layer.frames.append(frame);
            }
            layer.tweens.resize(layer.frames.size());
            for (const QJsonValue &tv : o["tweens"].toArray()) {
                const QJsonArray t = tv.toArray();
                const int at = t[0].toInt(-1);
                if (at >= 0 && at < layer.tweens.size())
                    layer.tweens[at] = Tween{t[1].toBool(), qBound(-100, t[2].toInt(), 100)};
            }
            layers.append(layer);
        }
    }

    QVector<Symbol> symbols;
    const QJsonArray library = root["symbols"].toArray();
    if (library.size() > MaxSymbols) {
        *error = damaged;
        return false;
    }
    for (const QJsonValue &sv : library) {
        const QJsonObject o = sv.toObject();
        Symbol s;
        s.id = o["id"].toInt();
        s.name = o["name"].toString();
        if (s.id <= 0 || !frameFromJson(o["shapes"], pictures, &s.shapes)) {
            *error = damaged;
            return false;
        }
        symbols.append(s);
    }
    QVector<SoundClip> sounds;
    const QJsonArray clips = root["sounds"].toArray();
    if (clips.size() > MaxSounds) {
        *error = damaged;
        return false;
    }
    for (const QJsonValue &cv : clips) {
        const QJsonObject o = cv.toObject();
        SoundClip clip;
        clip.name = o["name"].toString();
        clip.start = o["start"].toInt();
        clip.volume = o["volume"].toDouble(1);
        clip.data = QByteArray::fromBase64(o["data"].toString().toLatin1());
        if (!usableSound(clip)) {
            *error = damaged;
            return false;
        }
        sounds.append(clip);
    }

    clear();
    m_layers = layers;
    m_holds = holds;
    normalise(m_layers, m_holds);
    m_symbols = symbols;
    normaliseSymbols(m_symbols);
    refreshInstances();
    m_sounds = sounds;
    normaliseSounds(m_sounds);
    const QJsonArray size = root["page"].toArray();
    if (size.size() == 2)
        page = QSizeF(qBound(1.0, size[0].toDouble(), 10000.0), qBound(1.0, size[1].toDouble(), 10000.0));
    const QColor back(root["background"].toString());
    if (back.isValid())
        background = back;
    m_fps = qBound(1, root["fps"].toInt(12), 60);
    m_savedFps = m_fps;
    m_layer = m_layers.size() - 1;
    emit changed();
    return true;
}

// ---------- clipboard ----------

void Document::sharePictures(Frame *shapes) const
{
    QHash<qint64, QImage> coming, held;
    collectPictures(*shapes, &coming);
    if (coming.isEmpty())
        return;
    for (const Layer &l : m_layers)
        for (const Frame &f : l.frames)
            collectPictures(f, &held);
    for (const Symbol &s : m_symbols)
        collectPictures(s.shapes, &held);
    for (const QImage &image : std::as_const(m_copied))
        held.insert(image.cacheKey(), image);
    QHash<qint64, QImage> same;
    for (const QImage &image : std::as_const(coming)) {
        if (held.contains(image.cacheKey()))
            continue;
        for (const QImage &mine : std::as_const(held)) {
            // Going through PNG may change how the pixels are laid out, though not what they are.
            if (mine.size() != image.size() || (mine.format() != image.format() && image.depth() < 24))
                continue;
            if (mine.convertToFormat(image.format()) == image) {
                same.insert(image.cacheKey(), mine);
                break;
            }
        }
    }
    for (int i = 0; i < shapes->size() && !same.isEmpty(); ++i) {
        const QBrush &brush = std::as_const(*shapes)[i].brush;
        if (brush.style() != Qt::TexturePattern)
            continue;
        const auto found = same.constFind(brush.textureImage().cacheKey());
        if (found != same.constEnd())
            (*shapes)[i].brush.setTextureImage(*found);
    }
}

QByteArray Document::pack(const Frame &shapes) const
{
    // Only the symbols these shapes show, the ones inside those included.
    QSet<int> ids;
    QVector<int> used;
    Frame looking = shapes;
    for (int i = 0; i < looking.size(); ++i) {
        const Stroke s = looking[i];
        const Symbol *found = s.use ? symbol(s.use->symbol) : nullptr;
        if (found && !ids.contains(found->id)) {
            ids.insert(found->id);
            used.append(found->id);
            looking += found->shapes;
        }
    }
    Pictures pictures;
    QJsonArray symbols;
    for (int id : std::as_const(used)) {
        const Symbol *s = symbol(id);
        symbols.append(QJsonObject{{"id", s->id}, {"name", s->name}, {"shapes", frameToJson(s->shapes, &pictures, ids)}});
    }
    QJsonObject root{{"format", "driftline-shapes"}, {"version", 1},
                     {"shapes", frameToJson(shapes, &pictures, ids)}, {"symbols", symbols}};
    m_copied = pictures.images;
    QJsonArray images;
    for (const QImage &image : std::as_const(pictures.images)) {
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        if (!image.save(&buffer, "PNG"))
            return {};
        images.append(QString::fromLatin1(png.toBase64()));
    }
    root["images"] = images;
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

bool Document::unpack(const QByteArray &data, Frame *shapes, QVector<Symbol> *symbols)
{
    if (data.size() > MaxFileBytes)
        return false;
    const QJsonObject root = QJsonDocument::fromJson(data).object();
    QVector<QImage> pictures;
    if (root["format"].toString() != "driftline-shapes" || root["version"].toInt() != 1
        || !picturesFromJson(root["images"], &pictures))
        return false;
    Frame read;
    QVector<Symbol> library;
    const QJsonArray list = root["symbols"].toArray();
    if (list.size() > MaxSymbols || !frameFromJson(root["shapes"], pictures, &read))
        return false;
    for (const QJsonValue &v : list) {
        const QJsonObject o = v.toObject();
        Symbol s{o["id"].toInt(), o["name"].toString(), {}};
        if (!frameFromJson(o["shapes"], pictures, &s.shapes))
            return false;
        library.append(s);
    }
    normaliseSymbols(library);
    *shapes = read;
    *symbols = library;
    return true;
}

int Document::pasteShapes(const Frame &shapes, const QVector<Symbol> &symbols)
{
    // Every picture that comes off the clipboard is a fresh copy of its pixels. Where the drawing already has
    // that picture it is used again, so pasting over and over does not make the file grow with each paste.
    QVector<QImage> known;
    QSet<qint64> keys;
    const auto remember = [&known, &keys](const Frame &frame) {
        for (const Stroke &s : frame) {
            if (s.brush.style() != Qt::TexturePattern)
                continue;
            const QImage image = s.brush.textureImage();
            if (!keys.contains(image.cacheKey())) {
                keys.insert(image.cacheKey());
                known.append(image);
            }
        }
    };
    for (const Layer &l : std::as_const(m_layers))
        for (const Frame &frame : l.frames)
            remember(frame);
    for (const Symbol &s : std::as_const(m_symbols))
        remember(s.shapes);
    const auto share = [&known, &keys](Frame &frame) {
        for (int i = 0; i < frame.size(); ++i) {
            if (std::as_const(frame)[i].brush.style() != Qt::TexturePattern)
                continue;
            const QImage image = std::as_const(frame)[i].brush.textureImage();
            if (keys.contains(image.cacheKey()))
                continue;
            const QImage *same = nullptr;
            for (const QImage &other : std::as_const(known))
                if (other.size() == image.size()
                    && other.convertToFormat(QImage::Format_ARGB32) == image.convertToFormat(QImage::Format_ARGB32)) {
                    same = &other;
                    break;
                }
            if (same) {
                frame[i].brush.setTextureImage(*same);
            } else {
                keys.insert(image.cacheKey());
                known.append(image);
            }
        }
    };

    // A symbol already here under the same number, looking the same, is the same one; so is one with the same
    // name and look (it came in with an earlier paste). A different one that happens to share the number comes
    // in under a new number.
    const auto alike = [](const Frame &a, const Frame &b) {
        if (a.size() != b.size())
            return false;
        for (int i = 0; i < a.size(); ++i) {
            const Stroke &x = a[i];
            Stroke y = b[i];
            if (x.use && y.use) {       // the box around a placed copy is worked out later
                if (x.use->symbol != y.use->symbol || x.use->place != y.use->place)
                    return false;
                continue;
            }
            if (x.fill && y.fill) {     // a fill has no line to compare
                y.width = x.width;
                y.cap = x.cap;
                y.join = x.join;
            }
            if (!sameStroke(x, y))
                return false;
        }
        return true;
    };
    QHash<int, int> renumber;
    QVector<Symbol> incoming;
    const auto point = [&renumber](Frame &frame) {
        for (int i = 0; i < frame.size(); ++i) {
            const Stroke &s = std::as_const(frame)[i];
            if (s.use && renumber.contains(s.use->symbol))
                frame[i].use = QSharedPointer<const SymbolUse>::create(
                    SymbolUse{renumber.value(s.use->symbol), s.use->place});
        }
    };
    // The symbols inside a symbol are settled first, so that it is compared by the numbers they end up with.
    QSet<int> visited;
    const std::function<void(int)> bring = [&](int index) {
        Symbol added = symbols[index];
        if (visited.contains(added.id))
            return;
        visited.insert(added.id);
        for (const Stroke &s : std::as_const(added.shapes))
            if (s.use && indexOfSymbol(symbols, s.use->symbol) >= 0)
                bring(indexOfSymbol(symbols, s.use->symbol));
        point(added.shapes);
        share(added.shapes);
        const Symbol *mine = symbol(added.id);
        if (mine && alike(mine->shapes, added.shapes))
            return;
        for (const Symbol &other : std::as_const(m_symbols))
            if (other.name == added.name && alike(other.shapes, added.shapes)) {
                renumber.insert(added.id, other.id);
                return;
            }
        if (mine) {
            const int id = newSymbolId(m_symbols + symbols + incoming);
            renumber.insert(added.id, id);
            added.id = id;
        }
        incoming.append(added);
    };
    for (int i = 0; i < symbols.size(); ++i)
        bring(i);
    QVector<Symbol> library = m_symbols + incoming;
    normaliseSymbols(library);
    Frame added = shapes;
    point(added);
    share(added);
    for (int i = added.size() - 1; i >= 0; --i)     // a copy of a symbol that did not come along shows nothing
        if (added[i].use && indexOfSymbol(library, added[i].use->symbol) < 0)
            added.removeAt(i);
    if (added.isEmpty())
        return 0;
    sharePictures(&added);
    checkpoint();
    m_symbols = library;
    strokes() += added;
    refreshInstances();
    commit();
    return added.size();
}
