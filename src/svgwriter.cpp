#include "svgwriter.h"

#include "tween.h"

#include <QBuffer>
#include <QSaveFile>
#include <QXmlStreamWriter>

namespace {

// Short numbers keep the file small; a thousandth of a page unit is finer than anyone can see.
QString num(double value)
{
    QString text = QString::number(value, 'f', 3);
    while (text.endsWith('0'))
        text.chop(1);
    if (text.endsWith('.'))
        text.chop(1);
    return text == "-0" ? "0" : text;
}

QString matrix(const QTransform &t)
{
    return QString("matrix(%1 %2 %3 %4 %5 %6)")
        .arg(QString::number(t.m11(), 'g', 8), QString::number(t.m12(), 'g', 8), QString::number(t.m21(), 'g', 8),
             QString::number(t.m22(), 'g', 8), num(t.dx()), num(t.dy()));
}

QString pathData(const QPainterPath &path)
{
    QStringList parts;
    QPointF start;
    for (int i = 0; i < path.elementCount(); ++i) {
        const QPainterPath::Element e = path.elementAt(i);
        const QString point = num(e.x) + ' ' + num(e.y);
        if (e.isMoveTo()) {
            start = e;
            parts.append('M' + point);
        } else if (e.isLineTo()) {
            parts.append('L' + point);
        } else {
            // A curve is three points in a row: two handles, then where it ends.
            const QPainterPath::Element h2 = path.elementAt(i + 1), end = path.elementAt(i + 2);
            parts.append('C' + point + ' ' + num(h2.x) + ' ' + num(h2.y) + ' ' + num(end.x) + ' ' + num(end.y));
            i += 2;
        }
        // A part that ends where it began is closed, so its ends join smoothly instead of overlapping.
        const bool last = i + 1 == path.elementCount() || path.elementAt(i + 1).isMoveTo();
        if (last && !e.isMoveTo() && QPointF(path.elementAt(i)) == start)
            parts.append("Z");
    }
    return parts.join(' ');
}

// Writes a colour as SVG's separate colour and opacity attributes: `what` is fill, stroke or stop.
void colorAttributes(QXmlStreamWriter &xml, const QString &what, const QColor &color)
{
    xml.writeAttribute(what == "stop" ? "stop-color" : what, color.name(QColor::HexRgb));
    if (color.alpha() < 255)
        xml.writeAttribute(what + "-opacity", num(color.alphaF()));
}

// The app blends a gradient's colours each weighted by how solid it is, so a colour fading away keeps its hue. SVG
// blends colour and see-throughness separately, so where those would differ extra stops spell out the blend.
QGradientStops svgStops(const QGradientStops &stops)
{
    QGradientStops out;
    const auto add = [&out](double at, const QColor &color) {
        if (out.isEmpty() || out.last().first != at || out.last().second != color)
            out.append({at, color});
    };
    for (int i = 0; i + 1 < stops.size(); ++i) {
        const double from = stops[i].first, to = stops[i + 1].first;
        QColor a = stops[i].second, b = stops[i + 1].second;
        const int solidA = a.alpha(), solidB = b.alpha();
        const bool differs = solidA != solidB && a.rgb() != b.rgb();
        // A colour that cannot be seen takes its partner's hue, and then the two blends agree.
        if (differs && solidA == 0)
            a = QColor(b.red(), b.green(), b.blue(), 0);
        if (differs && solidB == 0)
            b = QColor(a.red(), a.green(), a.blue(), 0);
        add(from, a);
        if (differs && solidA && solidB) {
            for (int k = 1; k < 16; ++k) {
                const double t = k / 16.0, wa = (1 - t) * solidA, wb = t * solidB, sum = wa + wb;
                add(from + (to - from) * t,
                    QColor(qRound((a.red() * wa + b.red() * wb) / sum), qRound((a.green() * wa + b.green() * wb) / sum),
                           qRound((a.blue() * wa + b.blue() * wb) / sum), qRound(sum)));
            }
        }
        add(to, b);
    }
    return out.isEmpty() ? stops : out;
}

class SvgWriter {
public:
    SvgWriter(QByteArray *out) : m_buffer(out), m_xml(&m_buffer) { m_buffer.open(QIODevice::WriteOnly); }
    void write(const Document &doc, int frame, bool background);
    bool writeAnimation(const Document &doc, bool background, const ExportProgress &progress);
    void writeShapes(const Document &doc, const Frame &frame, const QRectF &box);

private:
    void start(const Document &doc, bool background);
    void appearing(double from, double to, double length);
    QString define(const Stroke &shape);
    void gradient(const QGradient *g, const QTransform &transform, const QString &id);
    void picture(const QBrush &brush, const QString &id);
    void pictureData(const QByteArray &png, QSize size);
    QString sharedPicture(const QImage &image);
    void shape(const Stroke &shape, const QString &paint);
    void shapes(const Frame &frame, const Document &doc, int level);

    QBuffer m_buffer;
    QXmlStreamWriter m_xml;
    int m_paints = 0;
    // In an animation each picture is stored once, however many moments show it.
    bool m_share = false;
    QHash<qint64, QString> m_byImage;       // QImage::cacheKey to the name it was stored under
    QHash<QByteArray, QString> m_byBytes;   // PNG bytes to the same
    QVector<QPair<QByteArray, QSize>> m_stored;
    int m_budget = 200000;     // symbols within symbols multiply quickly
};

void SvgWriter::start(const Document &doc, bool background)
{
    m_xml.setAutoFormatting(true);
    m_xml.setAutoFormattingIndent(1);
    m_xml.writeStartDocument();
    m_xml.writeStartElement("svg");
    m_xml.writeDefaultNamespace("http://www.w3.org/2000/svg");
    m_xml.writeNamespace("http://www.w3.org/1999/xlink", "xlink");
    m_xml.writeAttribute("width", num(doc.page.width()));
    m_xml.writeAttribute("height", num(doc.page.height()));
    m_xml.writeAttribute("viewBox", QString("0 0 %1 %2").arg(num(doc.page.width()), num(doc.page.height())));
    if (background) {
        m_xml.writeEmptyElement("rect");
        m_xml.writeAttribute("width", "100%");
        m_xml.writeAttribute("height", "100%");
        colorAttributes(m_xml, "fill", doc.background);
    }
}

void SvgWriter::write(const Document &doc, int frame, bool background)
{
    start(doc, background);
    for (int l = 0; l < doc.layerCount(); ++l) {
        const Layer &layer = doc.layers()[l];
        if (!layer.visible)
            continue;
        m_xml.writeStartElement("g");
        m_xml.writeAttribute("id", QString("layer%1").arg(l + 1));
        m_xml.writeTextElement("title", layer.name);
        shapes(doc.drawing(l, frame), doc, 0);
        m_xml.writeEndElement();
    }
    m_xml.writeEndDocument();
}

// Each layer is a stack of groups, one for every run of pictures that look the same, each shown only in its turn.
bool SvgWriter::writeAnimation(const Document &doc, bool background, const ExportProgress &progress)
{
    start(doc, background);
    m_share = true;
    const int total = doc.totalTicks();
    const double length = double(total) / doc.fps();
    for (int l = 0; l < doc.layerCount(); ++l) {
        const Layer &layer = doc.layers()[l];
        if (!layer.visible)
            continue;
        m_xml.writeStartElement("g");
        m_xml.writeAttribute("id", QString("layer%1").arg(l + 1));
        m_xml.writeTextElement("title", layer.name);
        // Writes what the layer shows from tick `from` up to tick `to`.
        const auto run = [&](const Frame &drawing, int from, int to) {
            if (drawing.isEmpty())
                return;
            m_budget = 200000;
            const bool always = from == 0 && to == total;
            if (!always) {
                m_xml.writeStartElement("g");
                // A viewer that does not animate then shows the first frame.
                if (from > 0)
                    m_xml.writeAttribute("display", "none");
                appearing(double(from) / total, double(to) / total, length);
            }
            shapes(drawing, doc, 0);
            if (!always)
                m_xml.writeEndElement();
        };
        Frame shown;
        int since = 0;
        for (int f = 0, at = 0; f < doc.frameCount(); at += doc.hold(f), ++f) {
            if (progress && !progress(l * doc.frameCount() + f, doc.layerCount() * doc.frameCount()))
                return false;
            // A gliding layer looks different at every tick of the frame; any other stays as it is.
            const int steps = glides(doc, l, f) ? doc.hold(f) : 1;
            for (int tick = 0; tick < steps; ++tick) {
                const Frame drawing = drawingAt(doc, l, f, tick);
                if (at + tick == 0) {
                    shown = drawing;
                } else if (!sameFrame(drawing, shown)) {
                    run(shown, since, at + tick);
                    shown = drawing;
                    since = at + tick;
                }
            }
        }
        run(shown, since, total);
        m_xml.writeEndElement();
    }
    if (!m_stored.isEmpty()) {
        m_xml.writeStartElement("defs");
        for (int i = 0; i < m_stored.size(); ++i) {
            m_xml.writeEmptyElement("image");
            m_xml.writeAttribute("id", QString("image%1").arg(i + 1));
            pictureData(m_stored[i].first, m_stored[i].second);
        }
        m_xml.writeEndElement();
    }
    m_xml.writeEndDocument();
    return true;
}

// Shows the group being written from `from` to `to` (parts of the whole `length`, in seconds), again and again.
void SvgWriter::appearing(double from, double to, double length)
{
    const auto part = [](double value) { return QString::number(value, 'g', 9); };
    QString values = "inline", times = "0";
    if (from > 0) {
        values = "none;inline";
        times += ';' + part(from);
    }
    if (to < 1) {
        values += ";none";
        times += ';' + part(to);
    }
    m_xml.writeEmptyElement("animate");
    m_xml.writeAttribute("attributeName", "display");
    m_xml.writeAttribute("values", values);
    m_xml.writeAttribute("keyTimes", times);
    m_xml.writeAttribute("calcMode", "discrete");
    m_xml.writeAttribute("dur", part(length) + 's');
    m_xml.writeAttribute("repeatCount", "indefinite");
}

void SvgWriter::writeShapes(const Document &doc, const Frame &frame, const QRectF &box)
{
    m_xml.writeStartDocument();
    m_xml.writeStartElement("svg");
    m_xml.writeDefaultNamespace("http://www.w3.org/2000/svg");
    m_xml.writeNamespace("http://www.w3.org/1999/xlink", "xlink");
    m_xml.writeAttribute("width", num(box.width()));
    m_xml.writeAttribute("height", num(box.height()));
    m_xml.writeAttribute("viewBox", QString("%1 %2 %3 %4").arg(num(box.x()), num(box.y()), num(box.width()),
                                                                num(box.height())));
    shapes(frame, doc, 0);
    m_xml.writeEndDocument();
}

// A placed symbol becomes a group with its transform, so it looks exactly as on the page.
void SvgWriter::shapes(const Frame &frame, const Document &doc, int level)
{
    for (const Stroke &s : frame) {
        if (level > 0 && --m_budget < 0)
            return;
        if (!s.use) {
            shape(s, define(s));
            continue;
        }
        const Symbol *found = doc.symbol(s.use->symbol);
        if (!found || level > Document::MaxSymbolDepth)
            continue;
        m_xml.writeStartElement("g");
        m_xml.writeAttribute("transform", matrix(s.use->place));
        shapes(found->shapes, doc, level + 1);
        m_xml.writeEndElement();
    }
}

// Gradients and pictures are described once, just before the shape that is filled with them.
// Returns the name to fill with, or nothing for a plain colour.
QString SvgWriter::define(const Stroke &shape)
{
    const QBrush &brush = shape.brush;
    const QGradient *g = brush.gradient();
    const bool drawable = g && (g->type() == QGradient::LinearGradient || g->type() == QGradient::RadialGradient);
    if (!drawable && brush.style() != Qt::TexturePattern)
        return QString();
    const QString id = QString("paint%1").arg(++m_paints);
    m_xml.writeStartElement("defs");
    if (drawable)
        gradient(g, brush.transform(), id);
    else
        picture(brush, id);
    m_xml.writeEndElement();
    return id;
}

void SvgWriter::gradient(const QGradient *g, const QTransform &transform, const QString &id)
{
    if (g->type() == QGradient::LinearGradient) {
        const auto *linear = static_cast<const QLinearGradient *>(g);
        m_xml.writeStartElement("linearGradient");
        m_xml.writeAttribute("x1", num(linear->start().x()));
        m_xml.writeAttribute("y1", num(linear->start().y()));
        m_xml.writeAttribute("x2", num(linear->finalStop().x()));
        m_xml.writeAttribute("y2", num(linear->finalStop().y()));
    } else {
        const auto *radial = static_cast<const QRadialGradient *>(g);
        m_xml.writeStartElement("radialGradient");
        m_xml.writeAttribute("cx", num(radial->center().x()));
        m_xml.writeAttribute("cy", num(radial->center().y()));
        m_xml.writeAttribute("r", num(radial->radius()));
        m_xml.writeAttribute("fx", num(radial->focalPoint().x()));
        m_xml.writeAttribute("fy", num(radial->focalPoint().y()));
    }
    m_xml.writeAttribute("id", id);
    // Gradients are placed on the page unless they were made to stretch over whatever shape they fill.
    m_xml.writeAttribute("gradientUnits",
                         g->coordinateMode() == QGradient::LogicalMode ? "userSpaceOnUse" : "objectBoundingBox");
    if (!transform.isIdentity())
        m_xml.writeAttribute("gradientTransform", matrix(transform));
    if (g->spread() != QGradient::PadSpread)
        m_xml.writeAttribute("spreadMethod", g->spread() == QGradient::RepeatSpread ? "repeat" : "reflect");
    for (const QGradientStop &stop : svgStops(g->stops())) {
        m_xml.writeEmptyElement("stop");
        m_xml.writeAttribute("offset", num(stop.first));
        colorAttributes(m_xml, "stop", stop.second);
    }
    m_xml.writeEndElement();
}

// A picture fill becomes a repeating pattern with the picture stored inside the file as a PNG.
void SvgWriter::picture(const QBrush &brush, const QString &id)
{
    const QImage image = brush.textureImage();
    const QString shared = m_share ? sharedPicture(image) : QString();
    m_xml.writeStartElement("pattern");
    m_xml.writeAttribute("id", id);
    m_xml.writeAttribute("patternUnits", "userSpaceOnUse");
    m_xml.writeAttribute("width", QString::number(image.width()));
    m_xml.writeAttribute("height", QString::number(image.height()));
    if (!brush.transform().isIdentity())
        m_xml.writeAttribute("patternTransform", matrix(brush.transform()));
    if (m_share) {
        m_xml.writeEmptyElement("use");
        m_xml.writeAttribute("http://www.w3.org/1999/xlink", "href", '#' + shared);
    } else {
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "PNG");
        m_xml.writeEmptyElement("image");
        pictureData(png, image.size());
    }
    m_xml.writeEndElement();
}

// The size and contents of the image element just started.
void SvgWriter::pictureData(const QByteArray &png, QSize size)
{
    m_xml.writeAttribute("width", QString::number(size.width()));
    m_xml.writeAttribute("height", QString::number(size.height()));
    m_xml.writeAttribute("http://www.w3.org/1999/xlink", "href",
                         "data:image/png;base64," + QString::fromLatin1(png.toBase64()));
}

// The name this picture is stored under, keeping it for the end of the file the first time it is seen.
QString SvgWriter::sharedPicture(const QImage &image)
{
    QString &name = m_byImage[image.cacheKey()];
    if (name.isEmpty()) {
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "PNG");
        QString &same = m_byBytes[png];
        if (same.isEmpty()) {
            m_stored.append({png, image.size()});
            same = QString("image%1").arg(m_stored.size());
        }
        name = same;
    }
    return name;
}

void SvgWriter::shape(const Stroke &shape, const QString &paint)
{
    m_xml.writeEmptyElement("path");
    m_xml.writeAttribute("d", pathData(shape.path));
    if (shape.fill) {
        if (paint.isEmpty())
            colorAttributes(m_xml, "fill", shape.color);
        else
            m_xml.writeAttribute("fill", QString("url(#%1)").arg(paint));
        m_xml.writeAttribute("fill-rule", shape.path.fillRule() == Qt::OddEvenFill ? "evenodd" : "nonzero");
    } else {
        m_xml.writeAttribute("fill", "none");
        if (paint.isEmpty())
            colorAttributes(m_xml, "stroke", shape.color);
        else
            m_xml.writeAttribute("stroke", QString("url(#%1)").arg(paint));
        m_xml.writeAttribute("stroke-width", num(shape.width));
        m_xml.writeAttribute("stroke-linecap", shape.cap == Qt::FlatCap     ? "butt"
                                               : shape.cap == Qt::SquareCap ? "square"
                                                                            : "round");
        m_xml.writeAttribute("stroke-linejoin", shape.join == Qt::MiterJoin   ? "miter"
                                                : shape.join == Qt::BevelJoin ? "bevel"
                                                                              : "round");
    }
}

} // namespace

QByteArray svgOfFrame(const Document &doc, int frame, bool background)
{
    QByteArray svg;
    SvgWriter(&svg).write(doc, frame, background);
    return svg;
}

QByteArray svgOfShapes(const Document &doc, const Frame &shapes, const QRectF &box)
{
    QByteArray svg;
    SvgWriter(&svg).writeShapes(doc, shapes, box);
    return svg;
}

bool exportSvg(const Document &doc, int frame, const QString &path, const ExportOptions &options, QString *error)
{
    QSaveFile file(path);
    if (file.open(QIODevice::WriteOnly) && file.write(svgOfFrame(doc, frame, !options.transparent)) >= 0
        && file.commit())
        return true;
    *error = QString("Couldn't save %1. Check that the folder still exists and has room.").arg(path);
    return false;
}

QByteArray svgOfAnimation(const Document &doc, bool background)
{
    QByteArray svg;
    SvgWriter(&svg).writeAnimation(doc, background, {});
    return svg;
}

bool exportAnimatedSvg(const Document &doc, const QString &path, const ExportOptions &options, QString *error,
                       const ExportProgress &progress)
{
    QSaveFile file(path);
    if (file.open(QIODevice::WriteOnly)) {
        QByteArray svg;
        if (!SvgWriter(&svg).writeAnimation(doc, !options.transparent, progress)) {
            error->clear();
            return false;
        }
        if (file.write(svg) == svg.size() && file.commit())
            return true;
    }
    *error = QString("Couldn't save %1. Check that the folder still exists and has room.").arg(path);
    return false;
}
