#include "swfimport.h"

#include "swfinflate.h"
#include "swflzma.h"

#include <QBuffer>
#include <QFont>
#include <QFontMetricsF>
#include <QHash>
#include <QImage>
#include <QImageReader>
#include <QMap>
#include <QPoint>
#include <QRegularExpression>
#include <QSet>
#include <QTransform>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace {

constexpr int MaxBytes = 64 * 1024 * 1024;
constexpr int SoundRates[] = {5512, 11025, 22050, 44100};
// Limits that keep a damaged or hostile file from taking all the memory or all day.
constexpr int MaxShapesInMovie = 400000;        // kept, across all frames
constexpr int MaxShapesDrawn = 4000000;         // drawn while looking for pauses, kept or not
constexpr qint64 MaxPointsInMovie = 8 * 1000 * 1000;    // outline points kept, across all frames
constexpr qint64 MaxPointsDrawn = 60 * 1000 * 1000;
constexpr int MaxNesting = 16;
constexpr int MaxTimeline = 20000;              // frames read from one timeline
constexpr int MaxPlacings = 2 * 1000 * 1000;    // items on all the timelines' frames together
constexpr int MaxEdges = 200000;                // in one shape
constexpr int MaxRecordsRead = 10 * 1000 * 1000;    // across the file, however often its bytes are pointed at
constexpr int MaxTweenSteps = 4 * 1000 * 1000;
constexpr int MaxTextElements = 3 * 1000 * 1000;
constexpr qint64 MaxPixels = 32 * 1024 * 1024;  // across all pictures
constexpr qint64 MaxMaskStep = 1000 * 1000;     // one shape against one mask
constexpr qint64 MaxMaskWork = 30 * 1000 * 1000;
constexpr int MaxMasks = 256;                    // at work at once
constexpr qint64 MaxJpegBytes = 256 * 1024 * 1024;   // shared tables are read again for every picture
constexpr double GradientHalf = 16384 / 20.0;   // gradients are described on a square this far each way
const char Damaged[] = "This Flash movie is damaged or uses something Driftline can't read.";

// Reads a SWF's mix of whole bytes and packed bits. Running off the end gives zeros and sets bad.
struct Reader {
    const uchar *data;
    qsizetype size;
    qsizetype pos = 0;
    int bit = 0;
    bool bad = false;

    Reader(const uchar *d, qsizetype n) : data(d), size(n) {}

    void align()
    {
        if (bit) {
            bit = 0;
            ++pos;
        }
    }
    bool atEnd() const { return pos >= size; }
    qsizetype left() const { return std::max<qsizetype>(0, size - pos); }
    quint32 ub(int n)
    {
        quint32 v = 0;
        for (int i = 0; i < n; ++i) {
            if (pos >= size) {
                bad = true;
                return 0;
            }
            v = (v << 1) | ((data[pos] >> (7 - bit)) & 1);
            if (++bit == 8) {
                bit = 0;
                ++pos;
            }
        }
        return v;
    }
    qint32 sb(int n)
    {
        if (n == 0)
            return 0;
        quint32 v = ub(n);
        if (n < 32 && (v & (1u << (n - 1))))
            v |= ~0u << n;
        return qint32(v);
    }
    quint8 u8()
    {
        align();
        if (pos >= size) {
            bad = true;
            return 0;
        }
        return data[pos++];
    }
    quint16 u16()
    {
        const quint16 a = u8();
        return quint16(a | (u8() << 8));
    }
    qint16 s16() { return qint16(u16()); }
    quint32 u32()
    {
        const quint32 a = u16();
        return a | (quint32(u16()) << 16);
    }
    QByteArray string()
    {
        QByteArray s;
        for (char c = char(u8()); c != 0 && !bad; c = char(u8()))
            s.append(c);
        return s;
    }
    QRectF rect()   // in pixels; SWF measures in twentieths
    {
        align();
        const int n = ub(5);
        const int x0 = sb(n), x1 = sb(n), y0 = sb(n), y1 = sb(n);
        align();
        return QRectF(x0 / 20.0, y0 / 20.0, (double(x1) - x0) / 20.0, (double(y1) - y0) / 20.0);
    }
    QTransform matrix()
    {
        align();
        double sx = 1, sy = 1, r0 = 0, r1 = 0;
        if (ub(1)) {
            const int n = ub(5);
            sx = sb(n) / 65536.0;
            sy = sb(n) / 65536.0;
        }
        if (ub(1)) {
            const int n = ub(5);
            r0 = sb(n) / 65536.0;
            r1 = sb(n) / 65536.0;
        }
        const int n = ub(5);
        const int tx = sb(n), ty = sb(n);
        align();
        return QTransform(sx, r0, r1, sy, tx / 20.0, ty / 20.0);
    }
};

// Four rows (red, green, blue, alpha) of four multipliers and one amount to add.
using ColorMatrix = std::array<float, 20>;

// Colour adjustment on a placed item (used for fades, tints, brightness and colour filters). The plain
// multiply-and-add comes first, then any colour matrices in order.
struct ColorChange {
    double mul[4] = {1, 1, 1, 1};
    double add[4] = {0, 0, 0, 0};
    QVector<ColorMatrix> matrices;

    bool none() const { return onlyFades() && mul[3] == 1; }
    // Nothing but see-through-ness changes.
    bool onlyFades() const
    {
        for (int i = 0; i < 4; ++i)
            if ((i < 3 && mul[i] != 1) || add[i] != 0)
                return false;
        return matrices.isEmpty();
    }
    QColor apply(const QColor &c) const
    {
        double v[4] = {double(c.red()), double(c.green()), double(c.blue()), double(c.alpha())};
        for (int i = 0; i < 4; ++i)
            v[i] = qBound(0.0, v[i] * mul[i] + add[i], 255.0);
        for (const ColorMatrix &m : matrices) {
            double w[4];
            for (int i = 0; i < 4; ++i)
                w[i] = qBound(0.0, m[5 * i] * v[0] + m[5 * i + 1] * v[1] + m[5 * i + 2] * v[2] + m[5 * i + 3] * v[3]
                                       + m[5 * i + 4], 255.0);
            std::copy(w, w + 4, v);
        }
        return QColor(int(std::lround(v[0])), int(std::lround(v[1])), int(std::lround(v[2])), int(std::lround(v[3])));
    }
    ColorChange within(const ColorChange &outer) const
    {
        ColorChange r = *this;
        if (matrices.isEmpty()) {
            for (int i = 0; i < 4; ++i) {
                r.mul[i] = mul[i] * outer.mul[i];
                r.add[i] = add[i] * outer.mul[i] + outer.add[i];
            }
        } else {    // the outer multiply-and-add has to come after our matrices, so it becomes one too
            ColorMatrix m{};
            bool changes = false;
            for (int i = 0; i < 4; ++i) {
                m[6 * i] = float(outer.mul[i]);
                m[5 * i + 4] = float(outer.add[i]);
                changes = changes || outer.mul[i] != 1 || outer.add[i] != 0;
            }
            if (changes)
                r.matrices.append(m);
        }
        r.matrices += outer.matrices;
        if (r.matrices.size() > 16)
            r.matrices.resize(16);
        return r;
    }
};

ColorChange readColorChange(Reader &r, bool alpha)
{
    r.align();
    ColorChange c;
    const bool hasAdd = r.ub(1), hasMul = r.ub(1);
    const int n = r.ub(4);
    const int channels = alpha ? 4 : 3;
    if (hasMul)
        for (int i = 0; i < channels; ++i)
            c.mul[i] = r.sb(n) / 256.0;
    if (hasAdd)
        for (int i = 0; i < channels; ++i)
            c.add[i] = r.sb(n);
    r.align();
    return c;
}

// A drop shadow or an outer glow, approximated by a see-through copy of the shapes underneath them.
struct Halo {
    bool glow = false;
    QColor color;
    double dx = 0, dy = 0, blur = 0, strength = 1;
};

struct Effects {
    QVector<Halo> halos;
    QVector<ColorMatrix> matrices;
};

double blend(double a, double b, double t)
{
    return a + (b - a) * t;
}

QColor blend(const QColor &a, const QColor &b, double t)
{
    return QColor(int(std::lround(blend(a.red(), b.red(), t))), int(std::lround(blend(a.green(), b.green(), t))),
                  int(std::lround(blend(a.blue(), b.blue(), t))), int(std::lround(blend(a.alpha(), b.alpha(), t))));
}

QPoint blend(QPoint a, QPoint b, double t)
{
    return QPoint(int(std::lround(blend(a.x(), b.x(), t))), int(std::lround(blend(a.y(), b.y(), t))));
}

QTransform blend(const QTransform &a, const QTransform &b, double t)
{
    return QTransform(blend(a.m11(), b.m11(), t), blend(a.m12(), b.m12(), t), blend(a.m21(), b.m21(), t),
                      blend(a.m22(), b.m22(), t), blend(a.dx(), b.dx(), t), blend(a.dy(), b.dy(), t));
}

// What an area is filled with, as the file describes it.
struct Paint {
    int type = 0;                           // 0 plain colour, 0x10 to 0x13 gradients, 0x40 to 0x43 pictures
    QColor color;
    QTransform matrix;
    QVector<QPair<int, QColor>> stops;      // position 0 to 255, colour
    double focus = 0;                       // where a round gradient's bright spot sits, -1 to 1
    int spread = 0;
    int picture = 0;
};

Paint blend(const Paint &a, const Paint &b, double t)
{
    Paint p = a;
    p.color = blend(a.color, b.color, t);
    p.matrix = blend(a.matrix, b.matrix, t);
    p.focus = blend(a.focus, b.focus, t);
    for (int i = 0; i < p.stops.size() && i < b.stops.size(); ++i)
        p.stops[i] = {int(std::lround(blend(a.stops[i].first, b.stops[i].first, t))),
                      blend(a.stops[i].second, b.stops[i].second, t)};
    return p;
}

struct Pen {
    double width = 1;
    QColor color;
    Paint paint;            // only for a gradient or picture line (type above 0)
    Qt::PenCapStyle cap = Qt::RoundCap;
    Qt::PenJoinStyle join = Qt::RoundJoin;
    bool noClose = false;   // ends stay open even where they meet
};

struct Styles {
    QVector<Paint> fills;
    QVector<Pen> lines;
};

// One record of an outline: either a change of pen position or styles, or an edge drawn from where the pen is.
struct Step {
    bool edge = false, move = false, curve = false;
    QPoint to, control;                     // twips
    int fill0 = -1, fill1 = -1, line = -1;  // -1 leaves it as it was
    int styles = -1;                        // a new set of styles starts here
};

struct Morph {
    struct PenPair {
        Pen from, to;
    };
    QVector<QPair<Paint, Paint>> fills;
    QVector<PenPair> lines;
    QVector<Step> from, to;
};

struct Font {
    QVector<QPainterPath> glyphs;
    QVector<double> advances;       // empty when the font has no measurements
    QHash<int, int> glyphFor;       // character to glyph, when the font says which is which
    QString name;
    QHash<quint32, double> kerning; // by both letters: how much closer or further apart, like advances
    double unit = 1.0 / 1024;       // page units per stored glyph unit, for text one twip high
    double ascent = 0;
    bool bold = false, italic = false;
};

struct Picture {
    QImage image;
    QColor average;
};

struct Placed {
    int id = 0;
    QTransform matrix;
    ColorChange color;
    int born = 0;       // timeline frame it appeared on, so nested animations play from there
    int ratio = 0;      // how far along a shape tween is, 0 to 65535
    int clipDepth = 0;  // a mask: everything above it up to this depth only shows inside it
    bool hidden = false;
    QSharedPointer<const Effects> effects;
};
using DisplayList = QMap<int, Placed>;      // by depth, lowest drawn first
using Timeline = QVector<DisplayList>;
using Drawings = QMap<int, Frame>;          // what each depth of the main timeline shows on one frame

// What a timeline plays. Frames count from 0.
struct SoundStart {
    int frame = 0;
    int id = 0;
    double volume = 1;
};

struct SoundStream {
    int format = 0, rate = 0, bits = 16, channels = 1;
    int first = 0, last = 0;    // the frames its pieces arrived on
    QByteArray data;            // MP3 frames, or sample values
};

struct SoundTrack {
    QVector<SoundStart> starts;
    QVector<SoundStream> streams;
    int format = -1, rate = 0, bits = 16, channels = 1;    // of the streams, from the header
};

struct Sample {
    QString kind;               // ".mp3" or ".wav"
    QByteArray data;            // the whole file
};

QByteArray wavFile(const QByteArray &samples, int rate, int channels, int bits)
{
    auto put = [](QByteArray *out, quint32 v, int bytes) {
        for (int i = 0; i < bytes; ++i)
            out->append(char((v >> (8 * i)) & 0xff));
    };
    const int frame = channels * bits / 8;
    QByteArray out("RIFF");
    put(&out, quint32(36 + samples.size()), 4);
    out += "WAVEfmt ";
    put(&out, 16, 4);
    put(&out, 1, 2);            // plain samples
    put(&out, channels, 2);
    put(&out, rate, 4);
    put(&out, rate * frame, 4);
    put(&out, frame, 2);
    put(&out, bits, 2);
    out += "data";
    put(&out, quint32(samples.size()), 4);
    return out + samples;
}

// Flash's ADPCM: 2 to 5 bits a sample, restarting from a stored value every 4096 samples.
QByteArray decodeAdpcm(const uchar *data, qsizetype size, int channels, qint64 maxSamples)
{
    static const int steps[89] = {
        7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88,
        97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658,
        724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660,
        4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818,
        18500, 20350, 22385, 24623, 27086, 29794, 32767};
    static const int moves[4][16] = {{-1, 2},
                                     {-1, -1, 2, 4},
                                     {-1, -1, -1, -1, 2, 4, 6, 8},
                                     {-1, -1, -1, -1, -1, -1, -1, -1, 1, 2, 4, 6, 8, 10, 13, 16}};
    Reader r(data, size);
    const int bits = int(r.ub(2)) + 2;
    QByteArray out;
    qint64 left = std::min<qint64>(maxSamples, 8 * 1024 * 1024);
    auto put = [&out](int v) {
        out.append(char(v & 0xff));
        out.append(char((v >> 8) & 0xff));
    };
    auto bitsLeft = [&r] { return 8 * qint64(r.size - r.pos) - r.bit; };
    while (left > 0 && bitsLeft() >= 22 * channels) {
        int value[2] = {0, 0}, index[2] = {0, 0};
        for (int c = 0; c < channels; ++c) {
            value[c] = r.sb(16);
            index[c] = std::min<int>(int(r.ub(6)), 88);
            put(value[c]);
        }
        --left;
        for (int n = 0; n < 4095 && left > 0 && bitsLeft() >= bits * channels; ++n, --left) {
            for (int c = 0; c < channels; ++c) {
                const int code = int(r.ub(bits));
                int step = steps[index[c]];
                int change = step >> (bits - 1);
                for (int mask = 1 << (bits - 2); mask; mask >>= 1, step >>= 1)
                    if (code & mask)
                        change += step;
                value[c] = qBound(-32768, value[c] + ((code & (1 << (bits - 1))) ? -change : change), 32767);
                index[c] = qBound(0, index[c] + moves[bits - 2][code & ((1 << (bits - 1)) - 1)], 88);
                put(value[c]);
            }
        }
    }
    return out;
}

QPoint moved(QPoint p, int dx, int dy)      // damaged files must not push a coordinate out of an int's range
{
    const qint64 limit = 1 << 28;
    return QPoint(int(qBound(-limit, qint64(p.x()) + dx, limit)), int(qBound(-limit, qint64(p.y()) + dy, limit)));
}

QRgb premultiplied(int r, int g, int b, int a)
{
    return qRgba(std::min(r, a), std::min(g, a), std::min(b, a), a);
}

// How one stretch of a text box's words is set.
struct TextStyle {
    QString face;           // empty: the box's own font
    double height = 240;    // twips
    QColor color = Qt::black;
    double spacing = 0;     // extra room after each letter, in page units
    bool kern = true;
    bool bold = false, italic = false, underline = false;
    bool operator==(const TextStyle &o) const
    {
        return face == o.face && height == o.height && color == o.color && spacing == o.spacing && kern == o.kern
            && bold == o.bold && italic == o.italic && underline == o.underline;
    }
};

struct TextRun {
    QString text;
    TextStyle style;
};

struct Paragraph {
    int align = 0;          // 0 left, 1 right, 2 centre
    QVector<TextRun> runs;
    TextStyle end;          // what an empty paragraph is set in
};

void addText(QVector<TextRun> *runs, const QString &text, const TextStyle &style)
{
    if (!runs->isEmpty() && runs->last().style == style)
        runs->last().text += text;
    else
        runs->append({text, style});
}

QString attribute(const QString &tag, const char *name)
{
    const QRegularExpression re(QString("\\s%1\\s*=\\s*(\"([^\"]*)\"|'([^']*)'|([^\\s>]+))")
                                    .arg(QLatin1String(name)), QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch m = re.match(tag);
    return m.captured(2) + m.captured(3) + m.captured(4);
}

// The words and their looks out of Flash's small subset of HTML.
QVector<Paragraph> readHtml(const QString &html, const TextStyle &base, int align)
{
    static const QHash<QString, QChar> entities{{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'},
                                                {"apos", '\''}, {"nbsp", ' '}};
    QVector<Paragraph> out(1);
    out.last().align = align;
    out.last().end = base;
    QVector<TextStyle> fonts{base};
    int bold = 0, italic = 0, underline = 0;
    auto style = [&] {
        TextStyle s = fonts.last();
        s.bold = s.bold || bold > 0;
        s.italic = s.italic || italic > 0;
        s.underline = underline > 0;
        return s;
    };
    for (int i = 0; i < html.size(); ++i) {
        const QChar c = html[i];
        if (c == '<') {
            const int end = html.indexOf('>', i);
            if (end < 0)
                break;
            const QString tag = html.mid(i + 1, end - i - 1);
            const QString name = tag.section(QRegularExpression("[\\s/]"), 0, 0, QString::SectionSkipEmpty).toLower();
            const bool closing = tag.startsWith('/');
            if (name == "br" || (name == "p" && closing) || (name == "li" && closing)) {
                out.last().end = style();
                if (out.size() < 1000)
                    out.append({align, {}, style()});
            } else if (name == "p") {
                const QString a = attribute(tag, "align").toLower();
                out.last().align = a == "right" ? 1 : a == "center" ? 2 : a == "left" ? 0 : align;
            } else if (name == "b") {
                bold += closing ? -1 : 1;
            } else if (name == "i") {
                italic += closing ? -1 : 1;
            } else if (name == "u") {
                underline += closing ? -1 : 1;
            } else if (name == "font") {
                if (closing) {
                    if (fonts.size() > 1)
                        fonts.removeLast();
                } else if (fonts.size() < 100) {
                    TextStyle s = fonts.last();
                    const QString face = attribute(tag, "face"), size = attribute(tag, "size");
                    const QString kerning = attribute(tag, "kerning"), spacing = attribute(tag, "letterspacing");
                    const QColor colour(attribute(tag, "color"));
                    if (!face.isEmpty())
                        s.face = face;
                    const bool relative = size.startsWith('+') || size.startsWith('-');
                    if (relative || size.toDouble() > 0) {      // "+2" and "-2" change the size around them
                        s.height = qBound(20.0, (relative ? s.height / 20 + size.toDouble() : size.toDouble()) * 20,
                                          20000.0);
                    }
                    if (colour.isValid())
                        s.color = QColor(colour.red(), colour.green(), colour.blue(), base.color.alpha());
                    if (!kerning.isEmpty())
                        s.kern = kerning != "0";
                    if (!spacing.isEmpty())
                        s.spacing = qBound(-100.0, spacing.toDouble(), 500.0);
                    fonts.append(s);
                }
            }
            i = end;
        } else if (c == '&' && html.indexOf(';', i) > i && html.indexOf(';', i) - i <= 6) {
            const int end = html.indexOf(';', i);
            addText(&out.last().runs, QString(entities.value(html.mid(i + 1, end - i - 1), '?')), style());
            i = end;
        } else if (c == '\r' || c == '\n') {
            out.last().end = style();
            if (out.size() < 1000)
                out.append({align, {}, style()});
        } else {
            addText(&out.last().runs, QString(c), style());
        }
    }
    while (out.size() > 1 && out.last().runs.isEmpty())
        out.removeLast();
    return out;
}

// Measures a text box's words, set in the movie's own letters or in a font from this computer.
struct Typesetter {
    const Font *font;       // the movie's font; only used when own
    bool own;               // it has letters and says which letter is which
    double size;            // text height in page units
    double scale;           // stored glyph units to page units
    bool kern;
    double spacing;
    QFont system;
    QFontMetricsF metrics;

    Typesetter(const Font *f, const TextStyle &style)
        : font(f), own(f && !f->glyphFor.isEmpty()), size(style.height / 20.0),
          scale(own ? style.height * f->unit : 0), kern(style.kern), spacing(style.spacing),
          system(systemFont(f, style)), metrics(system)
    {
    }

    // Flash's names for "whatever this computer has" (_sans, _serif, _typewriter) are not real fonts, so
    // common ones of each kind are asked for.
    static QStringList families(const QString &name)
    {
        if (name == "_sans")
            return {"Arial", "Liberation Sans", "DejaVu Sans"};
        if (name == "_serif")
            return {"Times New Roman", "Liberation Serif", "DejaVu Serif"};
        if (name == "_typewriter")
            return {"Courier New", "Liberation Mono", "DejaVu Sans Mono"};
        return name.isEmpty() ? QStringList() : QStringList{name};
    }

    static QFont systemFont(const Font *f, const TextStyle &style)
    {
        // The face asked for first, then the box's own, in case that one is not on this computer.
        QStringList wanted = families(style.face) + families(f ? f->name : QString());
        const QString first = style.face.isEmpty() && f ? f->name : style.face;
        QFont font;
        font.setStyleHint(first == "_typewriter" ? QFont::TypeWriter
                          : first == "_serif" ? QFont::Serif : QFont::SansSerif);
        wanted += families("_sans");
        wanted.removeDuplicates();
        font.setFamilies(wanted);
        font.setBold(style.bold || (f && f->bold));
        font.setItalic(style.italic || (f && f->italic));
        font.setKerning(style.kern);
        if (style.spacing != 0)
            font.setLetterSpacing(QFont::AbsoluteSpacing, style.spacing);
        font.setPixelSize(qBound(1, int(std::lround(style.height / 20.0)), 2000));
        return font;
    }

    // How far one letter of the movie's own font moves the pen; a letter the font lacks leaves a gap.
    double step(QChar ch) const
    {
        const int index = font->glyphFor.value(ch.unicode(), -1);
        if (index < 0 || index >= font->glyphs.size())
            return size * 0.3 + spacing;
        if (index < font->advances.size())
            return font->advances[index] * scale + spacing;
        const double inked = font->glyphs[index].boundingRect().right() * scale;
        return (inked > 0 ? inked + size * 0.06 : size * 0.3) + spacing;
    }

    // The movie font's own adjustment between two letters that stand next to each other.
    double between(QChar a, QChar b) const
    {
        return kern ? font->kerning.value((quint32(a.unicode()) << 16) | b.unicode(), 0) * scale : 0;
    }

    double widthOf(const QString &text) const
    {
        if (!own)
            return metrics.horizontalAdvance(text);
        double w = 0;
        for (int i = 0; i < text.size(); ++i)
            w += step(text[i]) + (i > 0 ? between(text[i - 1], text[i]) : 0);
        return w;
    }

    double ascent() const { return !own ? metrics.ascent() : font->ascent > 0 ? font->ascent * scale : size * 0.9; }
};

struct Parser {
    int version = 0;                // of the SWF format, from the file's header
    QHash<int, Frame> shapes;       // shapes and text, ready to place
    QHash<int, Morph> morphs;
    QHash<quint64, Frame> morphed;  // tweens already worked out, by id and ratio
    QHash<int, Timeline> sprites;   // movie clips, and buttons as one-frame clips
    QHash<int, Font> fonts;
    QHash<int, Picture> pictures;
    QHash<QPair<qint64, int>, QImage> faded;    // see-through copies of pictures, by picture and strength
    QHash<QByteArray, QImage> tinted;           // recoloured copies
    QByteArray jpegTables;
    QSet<QString> notes;
    QColor background = Qt::white;
    qint64 kept = MaxShapesInMovie;     // all wide: they go on counting down after running out
    qint64 drawn = MaxShapesDrawn;
    qint64 pointsKept = MaxPointsInMovie;
    qint64 pointsDrawn = MaxPointsDrawn;
    qint64 placingsLeft = MaxPlacings;
    int recordsLeft = MaxRecordsRead;
    qint64 tweenLeft = MaxTweenSteps;
    qint64 textLeft = MaxTextElements;
    qint64 jpegLeft = MaxJpegBytes;
    QHash<int, bool> still;         // which clips stand still, once worked out
    qint64 pixelsLeft = MaxPixels;
    qint64 maskWork = MaxMaskWork;
    int masking = 0;                // inside a mask, where see-through shapes still count

    QSet<int> clips;                // which of the sprites are movie clips (the others are buttons)
    QHash<int, QString> names;      // what the movie calls its pieces
    QVector<Symbol> symbols;
    QVector<int> symbolOf;          // the character each symbol was made from
    QHash<int, int> symbolFor;      // the other way round
    QHash<int, SoundTrack> tracks;  // by sprite, 0 for the movie itself
    QHash<int, Sample> samples;     // sounds by id
    qint64 soundLeft = 4 * Document::MaxSoundBytes;

    void note(const char *text) { notes.insert(QString::fromLatin1(text)); }

    // ---------- styles ----------

    QColor color(Reader &r, bool alpha)
    {
        const int red = r.u8(), green = r.u8(), blue = r.u8();
        return QColor(red, green, blue, alpha ? r.u8() : 255);
    }

    static bool isGradient(int type) { return type == 0x10 || type == 0x12 || type == 0x13; }
    static bool isPicture(int type) { return type >= 0x40 && type <= 0x43; }

    Paint paint(Reader &r, bool alpha)
    {
        Paint p;
        p.type = r.u8();
        if (p.type == 0x00) {
            p.color = color(r, alpha);
        } else if (isGradient(p.type)) {
            p.matrix = r.matrix();
            const int head = r.u8();
            p.spread = head >> 6;
            for (int i = 0; i < (head & 0x0f) && !r.bad; ++i) {
                const int at = r.u8();
                p.stops.append({at, color(r, alpha)});
            }
            if (p.type == 0x13)
                p.focus = r.s16() / 256.0;
        } else if (isPicture(p.type)) {
            p.picture = r.u16();
            p.matrix = r.matrix();
        } else {
            r.bad = true;
        }
        return p;
    }

    // A shape tween's fill: the same kind of fill twice, as it starts and as it ends.
    void paintPair(Reader &r, Paint *a, Paint *b)
    {
        a->type = b->type = r.u8();
        if (a->type == 0x00) {
            a->color = color(r, true);
            b->color = color(r, true);
        } else if (isGradient(a->type)) {
            a->matrix = r.matrix();
            b->matrix = r.matrix();
            const int head = r.u8();
            a->spread = b->spread = head >> 6;
            for (int i = 0; i < (head & 0x0f) && !r.bad; ++i) {
                const int at = r.u8();
                a->stops.append({at, color(r, true)});
                const int to = r.u8();
                b->stops.append({to, color(r, true)});
            }
            if (a->type == 0x13) {
                a->focus = r.s16() / 256.0;
                b->focus = r.s16() / 256.0;
            }
        } else if (isPicture(a->type)) {
            a->picture = b->picture = r.u16();
            a->matrix = r.matrix();
            b->matrix = r.matrix();
        } else {
            r.bad = true;
        }
    }

    // The fill as Driftline keeps it: a brush for a gradient or picture, plus one colour that stands in for it.
    void fillWith(const Paint &p, Stroke *s) const
    {
        s->brush = QBrush();
        if (p.type == 0x00) {
            s->color = p.color;
            return;
        }
        s->color = QColor(0, 0, 0, 0);
        if (isPicture(p.type)) {
            const auto it = pictures.constFind(p.picture);
            if (it == pictures.constEnd())
                return;
            s->color = it->average;
            // A picture's matrix is in twentieths of a picture dot.
            const QTransform &m = p.matrix;
            const QTransform dots(m.m11() / 20, m.m12() / 20, m.m21() / 20, m.m22() / 20, m.dx(), m.dy());
            if (dots.isInvertible()) {
                s->brush = QBrush(it->image);
                s->brush.setTransform(dots);
            }
            return;
        }
        if (p.stops.isEmpty())
            return;
        QGradientStops stops;
        int sum[4] = {0, 0, 0, 0};
        double last = 0;
        for (const auto &stop : p.stops) {
            // In order, and never twice in one spot: Qt would drop the first of a hard edge's two colours.
            const double at = stop.first / 255.0;
            last = stops.isEmpty() || at > last ? std::max(last, at) : std::min(1.0, last + 1e-6);
            stops.append({last, stop.second});
            sum[0] += stop.second.red(), sum[1] += stop.second.green();
            sum[2] += stop.second.blue(), sum[3] += stop.second.alpha();
        }
        const int n = int(stops.size());
        s->color = QColor(sum[0] / n, sum[1] / n, sum[2] / n, sum[3] / n);
        if (!p.matrix.isInvertible())
            return;
        const QGradient::Spread spread =
            p.spread == 1 ? QGradient::ReflectSpread : p.spread == 2 ? QGradient::RepeatSpread : QGradient::PadSpread;
        if (p.type == 0x10) {
            QLinearGradient g(-GradientHalf, 0, GradientHalf, 0);
            g.setStops(stops);
            g.setSpread(spread);
            s->brush = QBrush(g);
        } else {
            QRadialGradient g(QPointF(0, 0), GradientHalf, QPointF(qBound(-0.98, p.focus, 0.98) * GradientHalf, 0));
            g.setStops(stops);
            g.setSpread(spread);
            s->brush = QBrush(g);
        }
        s->brush.setTransform(p.matrix);
    }

    QColor standIn(const Paint &p) const
    {
        Stroke s;
        fillWith(p, &s);
        return s.color;
    }

    // The fourth shape format packs a line's ends and corners into two bytes; reads up to its colour.
    bool readLineExtras(Reader &r, Pen *pen)
    {
        const int cap = r.ub(2);        // at the start; Driftline has one kind for both ends
        const int join = r.ub(2);
        const bool filled = r.ub(1);
        r.ub(8);                        // scaling, hinting, reserved
        pen->noClose = r.ub(1);
        r.ub(2);                        // end cap
        pen->cap = cap == 1 ? Qt::FlatCap : cap == 2 ? Qt::SquareCap : Qt::RoundCap;
        pen->join = join == 1 ? Qt::BevelJoin : join == 2 ? Qt::MiterJoin : Qt::RoundJoin;
        if (join == 2)
            r.u16();
        return filled;
    }

    Styles styles(Reader &r, int shapeVersion)
    {
        const bool alpha = shapeVersion >= 3;
        Styles s;
        int n = r.u8();
        if (n == 0xff && shapeVersion >= 2)
            n = r.u16();
        for (int i = 0; i < n && !r.bad; ++i)
            s.fills.append(paint(r, alpha));
        n = r.u8();
        if (n == 0xff)
            n = r.u16();
        for (int i = 0; i < n && !r.bad; ++i) {
            Pen pen;
            pen.width = std::max(r.u16() / 20.0, 1.0);    // "hairline" is stored as almost nothing
            if (shapeVersion < 4) {
                pen.color = color(r, alpha);
            } else if (readLineExtras(r, &pen)) {
                pen.paint = paint(r, true);
                pen.color = standIn(pen.paint);
            } else {
                pen.color = color(r, true);
            }
            s.lines.append(pen);
        }
        return s;
    }

    // ---------- outlines ----------

    // Reads outline records up to the end marker. sets collects style lists met on the way (null: not allowed).
    void steps(Reader &r, int shapeVersion, QVector<Step> *out, QVector<Styles> *sets)
    {
        r.align();
        int fillBits = r.ub(4), lineBits = r.ub(4);
        QPoint at;
        int edges = 0;
        while (!r.bad) {
            if (--recordsLeft < 0 || out->size() > 2 * MaxEdges) {
                r.bad = true;
                return;
            }
            if (!r.ub(1)) {
                const quint32 flags = r.ub(5);
                if (flags == 0)
                    return;
                Step s;
                if (flags & 0x01) {
                    const int n = r.ub(5);
                    const int x = r.sb(n), y = r.sb(n);
                    at = moved(QPoint(), x, y);
                    s.move = true;
                    s.to = at;
                }
                if (flags & 0x02)
                    s.fill0 = r.ub(fillBits);
                if (flags & 0x04)
                    s.fill1 = r.ub(fillBits);
                if (flags & 0x08)
                    s.line = r.ub(lineBits);
                if (flags & 0x10) {
                    if (!sets || sets->size() > 4096) {
                        r.bad = true;
                        return;
                    }
                    sets->append(styles(r, shapeVersion));
                    s.styles = int(sets->size()) - 1;
                    r.align();
                    fillBits = r.ub(4);
                    lineBits = r.ub(4);
                }
                out->append(s);
                continue;
            }
            Step s;
            s.edge = true;
            const bool straight = r.ub(1);
            const int n = r.ub(4) + 2;
            if (straight) {
                int dx = 0, dy = 0;
                if (r.ub(1)) {
                    dx = r.sb(n);
                    dy = r.sb(n);
                } else if (r.ub(1)) {
                    dy = r.sb(n);
                } else {
                    dx = r.sb(n);
                }
                s.to = moved(at, dx, dy);
            } else {
                s.curve = true;
                const int cx = r.sb(n), cy = r.sb(n);
                const int ax = r.sb(n), ay = r.sb(n);
                s.control = moved(at, cx, cy);
                s.to = moved(s.control, ax, ay);
            }
            at = s.to;
            if (++edges > MaxEdges) {
                r.bad = true;
                return;
            }
            out->append(s);
        }
    }

    struct Edge {
        QPoint from, control, to;
        bool curve;
    };

    static quint64 key(QPoint p) { return (quint64(quint32(p.x())) << 32) | quint32(p.y()); }
    static QPointF px(QPoint p) { return QPointF(p.x() / 20.0, p.y() / 20.0); }

    static void addEdge(QPainterPath &path, const Edge &e)
    {
        if (e.curve)
            path.quadTo(px(e.control), px(e.to));
        else
            path.lineTo(px(e.to));
    }

    // A fill's outline arrives as loose edges in any order; join them end to end into loops.
    static QPainterPath loops(const QVector<Edge> &edges)
    {
        QHash<quint64, QVector<int>> startingAt;    // the lowest number last, so it is taken first
        for (int i = int(edges.size()) - 1; i >= 0; --i)
            startingAt[key(edges[i].from)].append(i);
        QVector<bool> used(edges.size(), false);
        QPainterPath path;
        path.setFillRule(Qt::OddEvenFill);
        for (int first = 0; first < edges.size(); ++first) {
            if (used[first])
                continue;
            path.moveTo(px(edges[first].from));
            for (int i = first; i >= 0;) {
                used[i] = true;
                addEdge(path, edges[i]);
                const auto next = startingAt.find(key(edges[i].to));
                i = -1;
                while (i < 0 && next != startingAt.end() && !next->isEmpty()) {
                    const int candidate = next->takeLast();
                    if (!used[candidate])
                        i = candidate;
                }
            }
            path.closeSubpath();
        }
        return path;
    }

    // Turns outline records and their styles into drawings: for each style list, fills first, then lines on top.
    Frame assemble(const QVector<Step> &steps, const QVector<Styles> &sets) const
    {
        Frame result;
        Styles styles = sets.value(0);
        QHash<int, QVector<Edge>> fillEdges;
        QHash<int, QVector<QPainterPath>> linePaths;
        auto flush = [&] {
            for (int i = 1; i <= styles.fills.size(); ++i) {
                if (!fillEdges.contains(i))
                    continue;
                Stroke s;
                s.fill = true;
                s.width = 0;
                fillWith(styles.fills[i - 1], &s);
                if (s.color.alpha() == 0 && s.brush.style() == Qt::NoBrush)
                    continue;
                s.path = loops(fillEdges[i]);
                result.append(s);
            }
            for (int i = 1; i <= styles.lines.size(); ++i) {
                const Pen &pen = styles.lines[i - 1];
                for (QPainterPath path : linePaths.value(i)) {
                    // A run that ends where it began has a corner there, not two loose ends.
                    if (!pen.noClose && path.elementCount() > 2
                        && path.currentPosition() == QPointF(path.elementAt(0).x, path.elementAt(0).y))
                        path.closeSubpath();
                    Stroke s;
                    if (pen.paint.type != 0)
                        fillWith(pen.paint, &s);
                    s.path = path;
                    s.color = pen.color;
                    s.width = pen.width;
                    s.cap = pen.cap;
                    s.join = pen.join;
                    result.append(s);
                }
            }
            fillEdges.clear();
            linePaths.clear();
        };

        QPoint at, lineEnd;
        int fill0 = 0, fill1 = 0, line = 0;
        bool lineOpen = false;
        for (const Step &s : steps) {
            if (!s.edge) {
                if (s.move)
                    at = s.to;
                // A new style list comes into force before the styles picked in the same record.
                if (s.styles >= 0) {
                    flush();
                    styles = sets.value(s.styles);
                    fill0 = fill1 = line = 0;
                    lineOpen = false;
                }
                if (s.fill0 >= 0)
                    fill0 = s.fill0;
                if (s.fill1 >= 0)
                    fill1 = s.fill1;
                if (s.line >= 0) {
                    line = s.line;
                    lineOpen = false;
                }
                continue;
            }
            const Edge e{at, s.control, s.to, s.curve};
            at = s.to;
            // fill1 lies on one side of the edge and fill0 on the other, so fill0 runs backwards.
            if (fill0 != fill1) {
                if (fill1 > 0 && fill1 <= styles.fills.size())
                    fillEdges[fill1].append(e);
                if (fill0 > 0 && fill0 <= styles.fills.size())
                    fillEdges[fill0].append({e.to, e.control, e.from, e.curve});
            }
            if (line > 0 && line <= styles.lines.size()) {
                QVector<QPainterPath> &runs = linePaths[line];
                if (!lineOpen || lineEnd != e.from) {
                    runs.append(QPainterPath(px(e.from)));
                    lineOpen = true;
                }
                addEdge(runs.last(), e);
                lineEnd = e.to;
            }
        }
        flush();
        return result;
    }

    void shape(Reader &r, int shapeVersion)
    {
        const int id = r.u16();
        r.rect();
        if (shapeVersion == 4) {
            r.rect();
            r.u8();
        }
        QVector<Styles> sets{styles(r, shapeVersion)};
        QVector<Step> outline;
        steps(r, shapeVersion, &outline, &sets);
        if (!r.bad)
            shapes.insert(id, assemble(outline, sets));
    }

    // ---------- shape tweens ----------

    void morph(Reader &r, bool second)
    {
        const int id = r.u16();
        r.rect();
        r.rect();
        if (second) {
            r.rect();
            r.rect();
            r.u8();
        }
        const quint32 offset = r.u32();     // from here to the end outline
        const qsizetype endAt = r.pos + qsizetype(offset);
        Morph m;
        int n = r.u8();
        if (n == 0xff)
            n = r.u16();
        for (int i = 0; i < n && !r.bad; ++i) {
            Paint a, b;
            paintPair(r, &a, &b);
            m.fills.append({a, b});
        }
        n = r.u8();
        if (n == 0xff)
            n = r.u16();
        for (int i = 0; i < n && !r.bad; ++i) {
            Morph::PenPair pen;
            pen.from.width = std::max(r.u16() / 20.0, 1.0);
            pen.to.width = std::max(r.u16() / 20.0, 1.0);
            if (second && readLineExtras(r, &pen.from)) {
                paintPair(r, &pen.from.paint, &pen.to.paint);
                pen.from.color = standIn(pen.from.paint);
                pen.to.color = standIn(pen.to.paint);
            } else {
                pen.from.color = color(r, true);
                pen.to.color = color(r, true);
            }
            m.lines.append(pen);
        }
        steps(r, 3, &m.from, nullptr);
        if (offset != 0 && endAt <= r.size) {
            r.bit = 0;
            r.pos = endAt;
        }
        steps(r, 3, &m.to, nullptr);
        if (!r.bad)
            morphs.insert(id, m);
    }

    // The shape part of the way from its start outline to its end outline.
    Frame tween(int id, int ratio)
    {
        const quint64 cacheKey = (quint64(id) << 16) | quint64(ratio);
        const auto cached = morphed.constFind(cacheKey);
        if (cached != morphed.constEnd())
            return *cached;
        const Morph &m = morphs[id];
        if ((tweenLeft -= m.from.size() + m.to.size() + m.fills.size() + m.lines.size() + 1) < 0) {
            note("Some shape tweens were too detailed and were left out.");
            return {};
        }
        const double t = ratio / 65535.0;
        Styles styles;
        for (const auto &pair : m.fills)
            styles.fills.append(blend(pair.first, pair.second, t));
        for (const Morph::PenPair &pair : m.lines) {
            Pen pen = pair.from;
            pen.width = blend(pair.from.width, pair.to.width, t);
            pen.color = blend(pair.from.color, pair.to.color, t);
            if (pen.paint.type != 0)
                pen.paint = blend(pair.from.paint, pair.to.paint, t);
            styles.lines.append(pen);
        }

        // Edges pair up in order. Each outline keeps its own pen; the tween's pen sits between the two.
        QVector<Step> outline;
        QPoint startAt, endAt, pen;
        bool penDown = false;
        int next = 0;
        for (const Step &a : m.from) {
            if (!a.edge) {
                if (a.move)
                    startAt = a.to;
                Step s = a;
                s.move = false;
                outline.append(s);
                continue;
            }
            for (; next < m.to.size() && !m.to[next].edge; ++next)
                if (m.to[next].move)
                    endAt = m.to[next].to;
            Step b;
            b.to = endAt;       // when the end outline runs out, the edge shrinks to where it stopped
            if (next < m.to.size())
                b = m.to[next++];
            const QPoint from = blend(startAt, endAt, t);
            if (!penDown || from != pen) {
                Step jump;
                jump.move = true;
                jump.to = from;
                outline.append(jump);
            }
            Step s;
            s.edge = true;
            s.curve = a.curve || b.curve;
            s.to = blend(a.to, b.to, t);
            if (s.curve) {  // a straight edge meeting a curved one is a curve whose bend is on the line
                const QPoint bendA = a.curve ? a.control : (startAt + a.to) / 2;
                const QPoint bendB = b.curve ? b.control : (endAt + b.to) / 2;
                s.control = blend(bendA, bendB, t);
            }
            outline.append(s);
            startAt = a.to;
            endAt = b.to;
            pen = s.to;
            penDown = true;
        }
        const Frame result = assemble(outline, {styles});
        if (morphed.size() < 20000)
            morphed.insert(cacheKey, result);
        return result;
    }

    // ---------- pictures ----------

    void keepPicture(int id, const QImage &image)
    {
        if (image.isNull()) {
            note("Some pictures could not be read and were left out.");
            return;
        }
        // One image per picture, shared by every shape and frame that shows it, so it is saved once.
        const QImage dot = image.scaled(1, 1, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        pictures.insert(id, {image, dot.pixelColor(0, 0)});
    }

    bool roomFor(qint64 width, qint64 height)
    {
        if (width < 1 || height < 1 || width > 16384 || height > 16384 || width * height > pixelsLeft)
            return false;
        pixelsLeft -= width * height;
        return true;
    }

    // Pictures stored dot by dot and zlib-packed: with a colour table, 15-bit, or 32-bit.
    void lossless(Reader &r, bool alpha)
    {
        const int id = r.u16(), format = r.u8(), w = r.u16(), h = r.u16();
        const int colours = format == 3 ? r.u8() + 1 : 0;
        if (r.bad || format < 3 || format > 5 || !roomFor(w, h)) {
            keepPicture(id, QImage());
            return;
        }
        const qsizetype dotBytes = format == 3 ? 1 : format == 4 ? 2 : 4;
        const qsizetype rowBytes = (w * dotBytes + 3) & ~qsizetype(3);    // rows are padded to four bytes
        const qsizetype tableBytes = colours * (alpha ? 4 : 3);
        QByteArray raw;
        swfInflate(r.data + r.pos, r.left(), tableBytes + rowBytes * h, &raw);
        QImage image(w, h, QImage::Format_ARGB32_Premultiplied);
        if (raw.size() < tableBytes + rowBytes * h || image.isNull()) {
            keepPicture(id, QImage());
            return;
        }
        const uchar *d = reinterpret_cast<const uchar *>(raw.constData());
        QVector<QRgb> table;
        for (int i = 0; i < colours; ++i) {
            const uchar *c = d + i * (alpha ? 4 : 3);
            table.append(alpha ? premultiplied(c[0], c[1], c[2], c[3]) : qRgb(c[0], c[1], c[2]));
        }
        for (int y = 0; y < h; ++y) {
            const uchar *row = d + tableBytes + rowBytes * y;
            QRgb *line = reinterpret_cast<QRgb *>(image.scanLine(y));
            for (int x = 0; x < w; ++x) {
                if (format == 3) {
                    line[x] = row[x] < table.size() ? table[row[x]] : 0;
                } else if (format == 4) {
                    const int v = (row[2 * x] << 8) | row[2 * x + 1];
                    line[x] = qRgb(((v >> 10) & 31) * 255 / 31, ((v >> 5) & 31) * 255 / 31, (v & 31) * 255 / 31);
                } else {
                    const uchar *p = row + 4 * x;
                    line[x] = alpha ? premultiplied(p[1], p[2], p[3], p[0]) : qRgb(p[1], p[2], p[3]);
                }
            }
        }
        keepPicture(id, image);
    }

    // JPEG pictures (later files may hold PNG or GIF the same way), with an optional see-through plane.
    void jpeg(Reader &r, int code)
    {
        const int id = r.u16();
        const bool hasAlpha = code == 35 || code == 90;
        const quint32 alphaAt = hasAlpha ? r.u32() : 0;
        if (code == 90)
            r.u16();
        const qsizetype length = hasAlpha ? std::min<qsizetype>(alphaAt, r.left()) : r.left();
        if (r.bad || length <= 0) {
            keepPicture(id, QImage());
            return;
        }
        if ((jpegLeft -= length + (code == 6 ? jpegTables.size() : 0)) < 0) {
            keepPicture(id, QImage());
            return;
        }
        QByteArray data = code == 6 ? jpegTables : QByteArray();
        data.append(reinterpret_cast<const char *>(r.data + r.pos), length);
        // Many files carry a stray "end, start" marker pair, at the front or between tables and picture.
        static const QByteArray stray("\xff\xd9\xff\xd8", 4);
        for (int i = 0, at = 0; i < 4 && (at = int(data.indexOf(stray))) >= 0; ++i)
            data.remove(at, 4);
        QBuffer buffer(&data);
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer);
        // Only the kinds of picture the format allows here, whatever else this Qt could read.
        static const QSet<QByteArray> allowed{"jpeg", "jpg", "png", "gif"};
        const QSize size = reader.size();
        if (!allowed.contains(reader.format()) || !roomFor(size.width(), size.height())) {
            keepPicture(id, QImage());
            return;
        }
        QImage image = reader.read().convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QByteArray alpha;
        const qint64 dots = qint64(image.width()) * image.height();
        if (hasAlpha && !image.isNull())
            swfInflate(r.data + r.pos + length, r.left() - length, dots, &alpha);
        if (!image.isNull() && alpha.size() == dots) {
            const uchar *a = reinterpret_cast<const uchar *>(alpha.constData());
            for (int y = 0; y < image.height(); ++y) {
                QRgb *line = reinterpret_cast<QRgb *>(image.scanLine(y));
                for (int x = 0; x < image.width(); ++x, ++a)
                    line[x] = premultiplied(qRed(line[x]), qGreen(line[x]), qBlue(line[x]), *a);
            }
        }
        keepPicture(id, image);
    }

    // ---------- text ----------

    // A letter's outline: every loop is part of the one filled area.
    QPainterPath glyph(const Reader &whole, qsizetype at)
    {
        QPainterPath path;
        if (at < 0 || at >= whole.size)
            return path;
        Reader r(whole.data + at, whole.size - at);
        QVector<Step> outline;
        steps(r, 1, &outline, nullptr);
        if (r.bad)
            return path;
        QPoint pen;
        bool open = false;
        for (const Step &s : outline) {
            if (!s.edge) {
                if (s.move) {
                    if (open)
                        path.closeSubpath();
                    open = false;
                    pen = s.to;
                }
                continue;
            }
            if (!open)
                path.moveTo(px(pen));
            open = true;
            addEdge(path, {pen, s.control, s.to, s.curve});
            pen = s.to;
        }
        if (open)
            path.closeSubpath();
        return path;
    }

    void font1(Reader &r)
    {
        const int id = r.u16();
        const qsizetype table = r.pos;
        const int first = r.u16();
        QVector<int> offsets{first};
        for (int i = 1; i < first / 2 && !r.bad; ++i)
            offsets.append(r.u16());
        if (r.bad)
            return;
        Font f;
        for (int offset : offsets)
            f.glyphs.append(glyph(r, table + offset));
        fonts.insert(id, f);
    }

    void font2(Reader &r, bool fine)
    {
        const int id = r.u16();
        const int flags = r.u8();
        r.u8();     // language
        Font f;
        QByteArray name;
        for (int i = r.u8(); i > 0 && !r.bad; --i)
            name.append(char(r.u8()));
        f.name = QString::fromUtf8(name.constData());      // stops at the padding some files add
        f.bold = flags & 0x01;
        f.italic = flags & 0x02;
        if (fine)
            f.unit = 1.0 / (1024 * 20);     // the third font format draws letters twenty times finer
        const int n = r.u16();
        const bool wideOffsets = flags & 0x08, wideCodes = flags & 0x04;
        const qsizetype table = r.pos;
        QVector<quint32> offsets;
        for (int i = 0; i < n && !r.bad; ++i)
            offsets.append(wideOffsets ? r.u32() : r.u16());
        const quint32 codesAt = n == 0 ? 0 : wideOffsets ? r.u32() : r.u16();
        if (r.bad)
            return;
        for (quint32 offset : offsets)
            f.glyphs.append(glyph(r, table + qsizetype(offset)));
        r.pos = table + qsizetype(codesAt);
        for (int i = 0; i < n && !r.bad; ++i)
            f.glyphFor.insert(wideCodes ? r.u16() : r.u8(), i);
        if ((flags & 0x80) && !r.bad) {
            f.ascent = r.u16() / 20.0;
            r.u16();    // descent
            r.u16();    // leading
            for (int i = 0; i < n; ++i)
                f.advances.append(r.s16() / 20.0);
            for (int i = 0; i < n && !r.bad; ++i)
                r.rect();       // each letter's box
            for (int i = r.u16(); i > 0 && !r.bad; --i) {
                const quint32 a = wideCodes ? r.u16() : r.u8();
                const quint32 b = wideCodes ? r.u16() : r.u8();
                const double by = r.s16() / 20.0;
                if (!r.bad)
                    f.kerning.insert((a << 16) | b, by);
            }
            // Only the kerning is missing: the letters and their measurements are all there.
            if (r.bad && f.advances.size() == n) {
                r.bad = false;
                fonts.insert(id, f);
                return;
            }
        }
        // A font cut short still has its outlines; only what depends on the missing tables is dropped.
        if (r.bad) {
            f.glyphFor.clear();
            f.advances.clear();
            r.bad = false;
        }
        fonts.insert(id, f);
    }

    const Font *font(int id) const
    {
        const auto it = fonts.constFind(id);
        return it == fonts.constEnd() ? nullptr : &*it;
    }

    // Adds one letter to a line of text. False when the movie has more text than Driftline will take.
    bool addGlyph(QPainterPath *row, const Font &f, int index, double scale, double x, double y)
    {
        if (index < 0 || index >= f.glyphs.size())
            return true;
        const QPainterPath &outline = f.glyphs[index];
        if ((textLeft -= outline.elementCount() + 1) < 0)
            return false;
        row->addPath(QTransform(scale, 0, 0, scale, x, y).map(outline));
        return true;
    }

    // Fixed text: runs of letters picked by number from a font, each with its own step to the next.
    void text(Reader &r, bool alpha)
    {
        const int id = r.u16();
        r.rect();
        const QTransform matrix = r.matrix();
        const int glyphBits = r.u8(), advanceBits = r.u8();
        if (glyphBits > 32 || advanceBits > 32)
            r.bad = true;
        Frame result;
        const Font *f = nullptr;
        QColor colour = Qt::black;
        double x = 0, y = 0, height = 240;
        while (!r.bad) {
            const int flags = r.u8();
            if (flags == 0)
                break;
            if (flags & 0x08)
                f = font(r.u16());
            if (flags & 0x04)
                colour = color(r, alpha);
            if (flags & 0x01)
                x = r.s16();
            if (flags & 0x02)
                y = r.s16();
            if (flags & 0x08)
                height = r.u16();
            QPainterPath row;
            for (int i = r.u8(); i > 0 && !r.bad; --i) {
                const int index = int(r.ub(glyphBits));
                const int advance = r.sb(advanceBits);
                if (f && index >= 0 && index < f->glyphs.size() && !addGlyph(&row, *f, index, height * f->unit, x / 20, y / 20))
                    r.bad = true;
                x += advance;
            }
            r.align();
            if (!row.isEmpty())
                result.append({matrix.map(row), colour, 0, true, {}});
        }
        if (!r.bad)
            shapes.insert(id, result);
    }

    // Part of a line, starting at the origin. False when the movie has more text than Driftline takes.
    bool setLine(const Typesetter &t, const QString &line, QPainterPath *row, double *width)
    {
        if (!t.own) {
            row->addText(0, 0, t.system, line);
            *width = t.metrics.horizontalAdvance(line);
            return (textLeft -= row->elementCount() + 1) >= 0;
        }
        for (int i = 0; i < line.size(); ++i) {
            const int index = t.font->glyphFor.value(line[i].unicode(), -1);
            if (i > 0)
                *width += t.between(line[i - 1], line[i]);
            if (index >= 0 && index < t.font->glyphs.size() && !addGlyph(row, *t.font, index, t.scale, *width, 0))
                return false;
            *width += t.step(line[i]);
        }
        return true;
    }

    // The letters for one stretch of text: the box's font, another of the movie's fonts with the name and
    // weight asked for, or else one from this computer.
    Typesetter typesetter(const Font *boxFont, const TextStyle &style) const
    {
        const QString face = style.face.isEmpty() && boxFont ? boxFont->name : style.face;
        auto fits = [&](const Font &f) {
            return f.name.compare(face, Qt::CaseInsensitive) == 0 && f.bold == style.bold && f.italic == style.italic
                && !f.glyphFor.isEmpty();
        };
        if (boxFont && (fits(*boxFont) || (face.compare(boxFont->name, Qt::CaseInsensitive) == 0
                                           && !style.bold && !style.italic)))
            return Typesetter(boxFont, style);
        for (const Font &f : fonts)
            if (fits(f))
                return Typesetter(&f, style);
        Font standing;
        standing.name = boxFont ? boxFont->name : face;
        return Typesetter(&standing, style);
    }

    // Word wrap: a word that would not fit in the room starts the next line. A word may change style partway.
    QVector<QVector<TextRun>> wrapped(const Font *f, const QVector<TextRun> &runs, double room) const
    {
        QVector<QVector<TextRun>> lines(1);
        QVector<TextRun> word;
        TextRun space;
        double used = 0, wordWidth = 0;
        auto put = [&] {
            const double gap = space.text.isEmpty() ? 0 : typesetter(f, space.style).widthOf(space.text);
            if (!lines.last().isEmpty() && used + gap + wordWidth > room) {
                if (lines.size() < 2000)
                    lines.append(QVector<TextRun>());
                used = 0;
            } else if (!space.text.isEmpty()) {
                addText(&lines.last(), space.text, space.style);
                used += gap;
            }
            for (const TextRun &part : std::as_const(word))
                addText(&lines.last(), part.text, part.style);
            used += wordWidth;
            word.clear();
            wordWidth = 0;
            space.text.clear();
        };
        for (const TextRun &run : runs) {
            const QStringList parts = run.text.split(' ');
            for (int i = 0; i < parts.size(); ++i) {
                if (i > 0) {
                    put();
                    space = {" ", run.style};
                }
                if (!parts[i].isEmpty()) {
                    word.append({parts[i], run.style});
                    wordWidth += typesetter(f, run.style).widthOf(parts[i]);
                }
            }
        }
        put();
        return lines;
    }

    // A text box: only the words it starts with are drawn, left to right, in the looks the movie gives them.
    void editText(Reader &r)
    {
        const int id = r.u16();
        const QRectF box = r.rect();
        const int a = r.u8(), b = r.u8();
        const bool hasText = a & 0x80, hasFont = a & 0x01, hasClass = b & 0x80;
        const Font *f = hasFont ? font(r.u16()) : nullptr;
        if (hasClass)
            r.string();
        TextStyle base;
        base.height = hasFont || hasClass ? r.u16() : 240;
        base.color = a & 0x04 ? color(r, true) : QColor(Qt::black);
        base.bold = f && f->bold;
        base.italic = f && f->italic;
        if (a & 0x02)
            r.u16();    // longest text allowed
        int align = 0;
        double left = 0, right = 0, indent = 0, leading = 0;
        if (b & 0x20) {
            align = r.u8();
            left = r.u16() / 20.0;
            right = r.u16() / 20.0;
            indent = r.u16() / 20.0;
            leading = r.s16() / 20.0;
        }
        r.string();     // the script variable it shows
        const QByteArray bytes = hasText ? r.string() : QByteArray();
        if (r.bad)
            return;
        const QString words = (version >= 6 ? QString::fromUtf8(bytes) : QString::fromLatin1(bytes)).left(8000);
        if ((textLeft -= words.size()) < 0) {
            r.bad = true;
            return;
        }
        QVector<Paragraph> paragraphs;
        if (b & 0x02) {
            paragraphs = readHtml(words, base, align);
        } else {
            for (const QString &line : QString(words.left(4000)).replace('\r', '\n').split('\n'))
                paragraphs.append({align, {{line, base}}, base});
        }
        bool anything = false;
        for (const Paragraph &p : std::as_const(paragraphs))
            for (const TextRun &run : p.runs)
                anything = anything || !run.text.trimmed().isEmpty();
        if (!anything) {
            shapes.insert(id, Frame());
            return;
        }

        const double room = box.width() - 4 - left - right;     // Flash keeps a two-pixel gutter inside the box
        QVector<QPair<QColor, QPainterPath>> byColour;
        // (Fonts from this computer and underlines cross over themselves, so they are filled "winding".)
        auto ink = [&byColour](const QColor &c, Qt::FillRule rule) -> QPainterPath & {
            for (auto &entry : byColour)
                if (entry.first == c && entry.second.fillRule() == rule)
                    return entry.second;
            QPainterPath path;
            path.setFillRule(rule);
            byColour.append({c, path});
            return byColour.last().second;
        };
        double top = box.top() + 2;
        bool firstLine = true;
        for (const Paragraph &p : std::as_const(paragraphs)) {
            const QVector<QVector<TextRun>> lines =
                (a & 0x40) ? wrapped(f, p.runs, room) : QVector<QVector<TextRun>>{p.runs};
            for (const QVector<TextRun> &line : lines) {
                double ascent = 0, size = 0, width = 0;
                QVector<QPair<QPainterPath, double>> pieces;
                for (const TextRun &run : line) {
                    const Typesetter t = typesetter(f, run.style);
                    if (!t.own && !run.text.trimmed().isEmpty())
                        note("Some text was drawn with a font from this computer, so it may look a little different.");
                    QPainterPath row;
                    double w = 0;
                    if (!setLine(t, run.text, &row, &w)) {
                        r.bad = true;
                        return;
                    }
                    pieces.append({row, w});
                    ascent = std::max(ascent, t.ascent());
                    size = std::max(size, t.size);
                    width += w;
                }
                if (line.isEmpty()) {
                    const Typesetter t = typesetter(f, p.end);
                    ascent = t.ascent();
                    size = t.size;
                }
                double x = box.left() + 2 + left + (firstLine ? indent : 0);
                if (p.align == 1)
                    x += room - width;
                else if (p.align == 2)
                    x += (room - width) / 2;
                for (int i = 0; i < pieces.size(); ++i) {
                    const TextStyle &style = line[i].style;
                    ink(style.color, typesetter(f, style).own ? Qt::OddEvenFill : Qt::WindingFill).addPath(pieces[i].first.translated(x, top + ascent));
                    if (style.underline)
                        ink(style.color, Qt::WindingFill).addRect(x, top + ascent + style.height / 200, pieces[i].second,
                                                 style.height / 300);
                    x += pieces[i].second;
                }
                top += size + leading;
                firstLine = false;
            }
        }
        Frame result;
        for (const auto &entry : std::as_const(byColour))
            if (!entry.second.isEmpty())
                result.append({entry.second, entry.first, 0, true, {}});
        shapes.insert(id, result);
    }

    // ---------- buttons ----------

    // A button becomes a one-frame clip of what it shows when nothing is touching it.
    void button(Reader &r, bool second)
    {
        const int id = r.u16();
        if (second) {
            r.u8();
            r.u16();
        }
        DisplayList up;
        while (!r.bad) {
            const int flags = r.u8();
            if (flags == 0)
                break;
            Placed p;
            p.id = r.u16();
            const int depth = r.u16();
            p.matrix = r.matrix();
            if (second)
                p.color = readColorChange(r, true);
            if (r.bad)
                break;
            if (flags & 0x01)
                up.insert(depth, p);
            if (second && (flags & 0x10))
                break;      // effects follow that Driftline does not read; the parts so far are still good
            if (second && (flags & 0x20))
                r.u8();
        }
        r.bad = false;
        sprites.insert(id, Timeline{up});
        note("Buttons are shown, but nothing happens when they are pressed.");
    }

    // ---------- sounds ----------

    void defineSound(Reader &r)
    {
        const int id = r.u16(), flags = r.u8();
        const int format = flags >> 4;
        const int rate = SoundRates[(flags >> 2) & 3], bits = (flags & 2) ? 16 : 8, channels = (flags & 1) + 1;
        const quint32 count = r.u32();
        if (r.bad || (soundLeft -= r.left()) < 0)
            return;
        const char *at = reinterpret_cast<const char *>(r.data + r.pos);
        if (format == 2 && r.left() > 2)
            samples.insert(id, {".mp3", QByteArray(at + 2, r.left() - 2)});    // after the count of samples to skip
        else if (format == 0 || format == 3)
            samples.insert(id, {".wav", wavFile(QByteArray(at, r.left()), rate, channels, bits)});
        else if (format == 1) {
            const QByteArray unpacked = decodeAdpcm(r.data + r.pos, r.left(), channels, count);
            soundLeft -= unpacked.size();
            samples.insert(id, {".wav", wavFile(unpacked, rate, channels, 16)});
        } else
            note("Some sounds are in a format Driftline can't read, and were left out.");
    }

    void startSound(Reader &r, SoundTrack *track, int frame)
    {
        SoundStart s;
        s.frame = frame;
        s.id = r.u16();
        const int flags = r.u8();
        if (flags & 0x20)
            return;             // this one stops a sound
        if (flags & 0x01)
            r.u32();            // where in the sound to begin
        if (flags & 0x02)
            r.u32();            // and to end
        if ((flags & 0x04) && r.u16() > 1)
            note("Repeating sounds play once.");
        if ((flags & 0x08) && r.u8() > 0) {
            r.u32();
            const int left = r.u16(), right = r.u16();
            s.volume = qBound(0.0, std::max(left, right) / 32768.0, 1.0);
        }
        if (flags & 0x03)
            note("Trimmed sounds play in full.");
        if (!r.bad && track->starts.size() < 4 * Document::MaxSounds)
            track->starts.append(s);
    }

    void streamHead(Reader &r, SoundTrack *track)
    {
        r.u8();                 // how the player should mix it
        const int flags = r.u8();
        track->format = flags >> 4;
        track->rate = SoundRates[(flags >> 2) & 3];
        track->channels = (flags & 1) + 1;
        track->bits = (flags & 2) ? 16 : 8;
    }

    void streamBlock(Reader &r, SoundTrack *track, int frame)
    {
        const int format = track->format;
        if (format < 0 || format > 3) {
            note("Some sounds are in a format Driftline can't read, and were left out.");
            return;
        }
        if (format == 2)
            r.u32();            // sample counts
        if (r.bad || r.left() <= 0 || (soundLeft -= r.left()) < 0)
            return;
        QByteArray piece;
        if (format == 1) {
            piece = decodeAdpcm(r.data + r.pos, r.left(), track->channels, 1 << 20);
            soundLeft -= piece.size();
        } else
            piece = QByteArray(reinterpret_cast<const char *>(r.data + r.pos), r.left());
        // A few frames without any sound means a new sound begins.
        if (track->streams.isEmpty() || frame > track->streams.last().last + 3) {
            if (track->streams.size() >= Document::MaxSounds)
                return;
            SoundStream s{format, track->rate, format == 1 ? 16 : track->bits, track->channels, frame, frame, {}};
            track->streams.append(s);
        }
        track->streams.last().last = frame;
        track->streams.last().data += piece;
    }

    // ---------- filters ----------

    double fixed(Reader &r) { return qint32(r.u32()) / 65536.0; }

    // Reads an item's filters. False at one that cannot be read, which leaves the rest of the record unreadable.
    bool filters(Reader &r, Effects *out)
    {
        static const char unsupported[] = "Some effects (blur, bevel and the like) are not supported, so those parts "
                                          "look plain.";
        auto skip = [&r](int bytes) {
            for (int i = 0; i < bytes && !r.bad; ++i)
                r.u8();
        };
        for (int n = r.u8(); n > 0 && !r.bad; --n) {
            const int kind = r.u8();
            if (kind == 0 || kind == 2) {       // drop shadow, glow
                Halo h;
                h.glow = kind == 2;
                h.color = color(r, true);
                const double blurX = fixed(r), blurY = fixed(r);
                if (kind == 0) {
                    const double angle = fixed(r), distance = qBound(-500.0, fixed(r), 500.0);
                    h.dx = std::cos(angle) * distance;
                    h.dy = std::sin(angle) * distance;
                }
                h.strength = r.u16() / 256.0;
                const int flags = r.u8();
                h.blur = qBound(0.0, (blurX + blurY) / 2, 200.0);
                if (flags & 0xc0) {             // inside the shape, or with the shape cut out of it
                    note(unsupported);
                } else {
                    out->halos.append(h);
                    note("Shadows and glows are approximated with plain see-through shapes.");
                }
            } else if (kind == 6) {             // colour matrix: applied to the colours themselves
                ColorMatrix m{};
                for (float &v : m) {
                    const quint32 raw = r.u32();
                    float value;
                    memcpy(&value, &raw, 4);
                    v = std::isfinite(value) ? qBound(-10000.0f, value, 10000.0f) : 0;
                }
                out->matrices.append(m);
            } else if (kind == 1) {
                skip(9);
                note(unsupported);
            } else if (kind == 3) {
                skip(27);
                note(unsupported);
            } else if (kind == 4 || kind == 7) {
                skip(r.u8() * 5 + 19);
                note(unsupported);
            } else if (kind == 5) {
                const int w = r.u8(), h = r.u8();
                skip(8 + 4 * w * h + 5);
                note(unsupported);
            } else {
                note(unsupported);
                return false;
            }
        }
        return !r.bad;
    }

    // ---------- timeline ----------

    void place(Reader &r, int code, DisplayList *list, int frame)
    {
        if (code == 4) {
            Placed p;
            p.id = r.u16();
            const int depth = r.u16();
            p.matrix = r.matrix();
            if (!r.atEnd())
                p.color = readColorChange(r, false);
            p.born = frame;
            list->insert(depth, p);
            return;
        }
        const int flags = r.u8();
        const int more = code == 70 ? r.u8() : 0;
        const int depth = r.u16();
        const bool move = flags & 0x01, hasId = flags & 0x02;
        if ((more & 0x08) || ((more & 0x10) && hasId))          // a class name
            r.string();
        Placed p = move ? list->value(depth) : Placed();
        if (hasId) {
            const int id = r.u16();
            if (!move || id != p.id)
                p.born = frame;
            p.id = id;
        }
        if (flags & 0x04)
            p.matrix = r.matrix();
        if (flags & 0x08)
            p.color = readColorChange(r, true);
        if (flags & 0x10)
            p.ratio = r.u16();
        if (flags & 0x20)
            r.string();
        if (flags & 0x40)
            p.clipDepth = r.u16();
        // What follows only changes how the item looks; if it is cut short, the item itself is still good.
        const bool complete = !r.bad;
        bool readable = true;
        if (more & 0x01) {
            Effects e;
            readable = filters(r, &e);
            p.effects.reset();
            if (!e.halos.isEmpty() || !e.matrices.isEmpty())
                p.effects = QSharedPointer<const Effects>::create(e);
        }
        if ((more & 0x02) && readable) {
            const int mode = r.u8();
            p.hidden = mode == 11 || mode == 12;    // "alpha" and "erase" only cut into what is around them
            if (mode > 2)
                note(p.hidden ? "Parts that only erase others (a blend mode) were left out."
                              : "Blend modes (like Multiply or Screen) are not supported, so those parts look normal.");
        }
        if ((more & 0x04) && readable)
            r.u8();             // kept as a picture while playing
        if ((more & 0x20) && readable && r.u8() == 0 && !r.bad)
            p.hidden = true;
        if (flags & 0x80)
            note("Scripts were ignored; nothing interactive will run.");
        if (!complete || (move && !hasId && !list->contains(depth)))
            return;
        r.bad = false;
        list->insert(depth, p);
    }

    // Walks one list of tags: the movie itself, or a movie clip inside it (nesting 1).
    bool tags(Reader &r, Timeline *timeline, int nesting, int sprite = 0)
    {
        SoundTrack track;
        auto done = [&](bool ok) {
            if (!track.starts.isEmpty() || !track.streams.isEmpty())
                tracks.insert(sprite, track);
            return ok;
        };
        DisplayList list;
        bool changed = true;    // since the last frame; an unchanged list is shared and costs nothing to keep
        while (!r.atEnd()) {
            const int header = r.u16();
            const int code = header >> 6;
            qint64 length = header & 0x3f;
            if (length == 0x3f)
                length = r.u32();
            if (r.bad || length > r.size - r.pos)
                return done(false);
            Reader body(r.data + r.pos, length);
            r.pos += length;

            switch (code) {
            case 0:
                return done(true);
            case 1:
                if (timeline->size() < MaxTimeline && (placingsLeft -= changed ? int(list.size()) + 1 : 1) >= 0)
                    timeline->append(list);
                else
                    note("The movie has too much in it, so only the first part was brought in.");
                changed = false;
                break;
            case 2: shape(body, 1); break;
            case 22: shape(body, 2); break;
            case 32: shape(body, 3); break;
            case 83: shape(body, 4); break;
            case 46: morph(body, false); break;
            case 84: morph(body, true); break;
            case 4: case 26: case 70:
                place(body, code, &list, int(timeline->size()));
                changed = true;
                break;
            case 5: case 28:
                if (code == 5)
                    body.u16();
                list.remove(body.u16());
                changed = true;
                break;
            case 9: background = color(body, false); break;
            case 39: {
                const int id = body.u16();
                body.u16();
                Timeline inner;
                if (nesting > 0 || !tags(body, &inner, nesting + 1, id)) {
                    body.bad = true;
                } else {
                    sprites.insert(id, inner);
                    clips.insert(id);
                }
                break;
            }
            case 8: jpegTables = QByteArray(reinterpret_cast<const char *>(body.data), body.size); break;
            case 6: case 21: case 35: case 90: jpeg(body, code); break;
            case 20: lossless(body, false); break;
            case 36: lossless(body, true); break;
            case 10: font1(body); break;
            case 48: font2(body, false); break;
            case 75: font2(body, true); break;
            case 11: text(body, false); break;
            case 33: text(body, true); break;
            case 37: editText(body); break;
            case 7: button(body, false); break;
            case 34: button(body, true); break;
            case 12: case 59: case 82: note("Scripts were ignored; nothing interactive will run."); break;
            case 14: defineSound(body); break;
            case 15: startSound(body, &track, int(timeline->size())); break;
            case 18: case 45: streamHead(body, &track); break;
            case 19: streamBlock(body, &track, int(timeline->size())); break;
            case 17: note("Button sounds were left out."); break;
            case 89: note("Some sounds are started by scripts, and were left out."); break;
            case 56: case 76:           // the names the movie gives its pieces
                for (int i = body.u16(); i > 0 && !body.bad; --i) {
                    const int id = body.u16();
                    const QString name = QString::fromUtf8(body.string());
                    if (id != 0 && !body.bad)
                        names.insert(id, name);
                }
                break;
            case 60: case 61: note("Video was left out."); break;
            default: break;
            }
            // One unreadable piece should not cost the user the rest of the movie.
            if (body.bad)
                note("Part of the movie was damaged or too big, and was left out.");
        }
        return done(true);   // some files simply stop without an end tag
    }

    // ---------- flattening into drawing frames ----------

    // A picture cannot be tinted the way a colour can, but it can fade: a see-through copy, in sixteen
    // steps so that a long fade does not fill the drawing with copies. Out of room, it stays as it is.
    QImage fadedPicture(const QImage &image, double strength)
    {
        const int level = qBound(0, int(std::lround(strength * 16)), 16);
        const QPair<qint64, int> key(image.cacheKey(), level);
        const auto made = faded.constFind(key);
        if (made != faded.constEnd())
            return *made;
        if (level == 16 || !roomFor(image.width(), image.height()))
            return image;
        QImage copy = image;
        for (int y = 0; y < copy.height(); ++y) {
            QRgb *line = reinterpret_cast<QRgb *>(copy.scanLine(y));
            for (int x = 0; x < copy.width(); ++x)      // the colours are stored already multiplied by alpha
                line[x] = qRgba(qRed(line[x]) * level / 16, qGreen(line[x]) * level / 16,
                                qBlue(line[x]) * level / 16, qAlpha(line[x]) * level / 16);
        }
        faded.insert(key, copy);
        return copy;
    }

    // A picture with its colours changed, dot by dot. One copy for each picture and change; out of room, the
    // picture stays as it is.
    QImage tintedPicture(const QImage &image, const ColorChange &c)
    {
        QByteArray key = QByteArray::number(image.cacheKey());
        for (int i = 0; i < 4; ++i)
            key += ',' + QByteArray::number(qRound(c.mul[i] * 32)) + ',' + QByteArray::number(qRound(c.add[i] / 4));
        for (const ColorMatrix &m : c.matrices)
            key.append(reinterpret_cast<const char *>(m.data()), sizeof(ColorMatrix));
        const auto made = tinted.constFind(key);
        if (made != tinted.constEnd())
            return *made;
        if (!roomFor(image.width(), image.height())) {
            note("Some tinted pictures kept their own colours.");
            return image;
        }
        QImage copy = image.convertToFormat(QImage::Format_ARGB32);
        QRgb from = 0, to = 0;
        bool first = true;
        for (int y = 0; y < copy.height(); ++y) {
            QRgb *line = reinterpret_cast<QRgb *>(copy.scanLine(y));
            for (int x = 0; x < copy.width(); ++x) {
                if (first || line[x] != from) {     // runs of one colour are common
                    from = line[x];
                    to = qAlpha(from) == 0 ? 0 : c.apply(QColor::fromRgba(from)).rgba();
                    first = false;
                }
                line[x] = to;
            }
        }
        copy = copy.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        tinted.insert(key, copy);
        return copy;
    }

    QBrush placedBrush(const QBrush &brush, const ColorChange &c, const QTransform &m)
    {
        QBrush placed = brush;
        const QGradient *g = brush.gradient();
        if (brush.style() == Qt::TexturePattern && !c.onlyFades())
            placed = QBrush(tintedPicture(brush.textureImage(), c));
        else if (brush.style() == Qt::TexturePattern && c.mul[3] < 1)
            placed = QBrush(fadedPicture(brush.textureImage(), c.mul[3]));
        if (g && !c.none()) {
            QGradient tinted = *g;
            QGradientStops stops = g->stops();
            for (QGradientStop &stop : stops)
                stop.second = c.apply(stop.second);
            tinted.setStops(stops);
            placed = QBrush(tinted);
        }
        placed.setTransform(brush.transform() * m);
        return placed;
    }

    // Whether a sprite looks the same on every frame.
    bool standsStill(int id, int level = 0)
    {
        const auto it = sprites.constFind(id);
        if (it == sprites.constEnd())
            return !morphs.contains(id);
        if (it->size() != 1 || level >= MaxNesting)
            return false;
        const auto known = still.constFind(id);
        if (known != still.constEnd())
            return *known;
        still.insert(id, false);        // one that holds itself does not
        for (const Placed &p : it->first())
            if (!standsStill(p.id, level + 1))
                return false;
        still.insert(id, true);
        return true;
    }

    // The symbol for a movie clip that stands still, made the first time. 0 when it has none.
    int symbolForClip(int id, int nesting)
    {
        const auto made = symbolFor.constFind(id);
        if (made != symbolFor.constEnd())
            return *made;
        if (symbols.size() >= Document::MaxSymbols)
            return 0;
        Symbol s;
        if (!render(sprites[id].first(), 0, QTransform(), ColorChange(), nesting + 1, &s.shapes, nullptr)
            || s.shapes.isEmpty())
            return 0;
        s.id = int(symbols.size()) + 1;
        symbols.append(s);
        symbolOf.append(id);
        symbolFor.insert(id, s.id);
        return s.id;
    }

    // A placed copy of a symbol. Empty-handed (false) when this item has to be plain shapes.
    bool instance(const Placed &p, const QTransform &m, int nesting, Frame *out)
    {
        if (!clips.contains(p.id) || !m.isInvertible() || !standsStill(p.id))
            return false;
        const int symbol = symbolForClip(p.id, nesting);
        if (symbol == 0)
            return false;
        // Each copy shows all of the symbol's shapes, so it counts as that many against the limits.
        const int shown = int(symbols[symbol - 1].shapes.size());
        kept -= shown;
        drawn -= shown;
        QRectF box;
        for (const Stroke &s : std::as_const(symbols[symbol - 1].shapes)) {
            const double pad = s.fill ? 0 : s.width / 2;
            box |= s.path.controlPointRect().adjusted(-pad, -pad, pad, pad);
        }
        const QRectF placed = m.mapRect(box);
        if (!(std::abs(placed.left()) < 1e6 && std::abs(placed.right()) < 1e6 && std::abs(placed.top()) < 1e6
              && std::abs(placed.bottom()) < 1e6))
            return false;
        Stroke s;
        s.path.addPolygon(m.map(QPolygonF(box)));
        s.fill = true;
        s.width = 0;
        s.use = QSharedPointer<const SymbolUse>::create(SymbolUse{symbol, m});
        out->append(s);
        return true;
    }

    // Shadows and glows as ordinary shapes, to go underneath what casts them.
    Frame halos(const Frame &art, const QVector<Halo> &list, const ColorChange &c)
    {
        Frame under;
        for (const Halo &h : list) {
            QColor colour = c.apply(h.color);
            const double soft = h.blur > 0 ? (h.glow ? 0.5 : 0.7) : 1;
            colour.setAlpha(qBound(0, int(std::lround(colour.alpha() * std::min(1.0, h.strength) * soft)), 255));
            if (colour.alpha() == 0 || (h.glow && h.blur <= 0))
                continue;
            for (const Stroke &s : art) {
                if (s.use || (--kept < 0) || (pointsKept -= s.path.elementCount()) < 0)
                    break;
                Stroke copy;
                copy.path = s.path.translated(h.dx, h.dy);
                copy.path.setFillRule(s.path.fillRule());
                copy.color = colour;
                copy.fill = s.fill && !h.glow;      // a glow is a soft, wide line around the outline
                copy.width = copy.fill ? 0 : h.glow ? qBound(0.05, (s.fill ? 0 : s.width) + h.blur, 5000.0) : s.width;
                copy.cap = s.cap;
                copy.join = s.join;
                under.append(copy);
            }
        }
        return under;
    }

    // Draws one placed item: a shape, text or tween as it is, a clip or button by drawing what is inside it.
    // With asSymbol, a clip that stands still is put down as a placed copy of a symbol.
    bool item(const Placed &p, int frame, const QTransform &outer, const ColorChange &outerColor, int nesting,
              Frame *out, bool asSymbol)
    {
        if (--drawn < 0)
            return false;
        if (p.hidden)
            return true;
        const QTransform m = p.matrix * outer;
        ColorChange own = p.color;
        if (p.effects)
            own.matrices += p.effects->matrices;
        const ColorChange c = own.within(outerColor);
        const auto sprite = sprites.constFind(p.id);
        Frame art;
        if (sprite != sprites.constEnd()) {
            if (sprite->isEmpty() || nesting >= MaxNesting)
                return true;
            if (asSymbol && c.none() && !p.effects && instance(p, m, nesting, out))
                return kept >= 0 && drawn >= 0;
            const int age = std::max(0, frame - p.born);
            if (!render(sprite->at(age % int(sprite->size())), age, m, c, nesting + 1, &art, nullptr,
                        age % int(sprite->size())))
                return false;
        } else {
            const auto shapeIt = shapes.constFind(p.id);
            Frame source;
            if (shapeIt != shapes.constEnd())
                source = *shapeIt;
            else if (morphs.contains(p.id))
                source = tween(p.id, p.ratio);
            const double scale = std::sqrt(std::abs(m.determinant()));
            for (const Stroke &s : source) {
                const int points = s.path.elementCount();
                if (--kept < 0 || --drawn < 0 || (pointsKept -= points) < 0 || (pointsDrawn -= points) < 0)
                    return false;
                Stroke placed = s;
                placed.path = m.map(s.path);
                placed.path.setFillRule(s.path.fillRule());
                placed.color = c.apply(s.color);
                placed.width = s.fill ? 0 : qBound(0.05, s.width * scale, 5000.0);
                if (s.brush.style() != Qt::NoBrush)
                    placed.brush = placedBrush(s.brush, c, m);
                const QRectF box = placed.path.controlPointRect();
                if ((placed.color.alpha() > 0 || masking > 0) && std::abs(box.left()) < 1e6
                    && std::abs(box.right()) < 1e6 && std::abs(box.top()) < 1e6 && std::abs(box.bottom()) < 1e6)
                    art.append(placed);
            }
        }
        if (p.effects && masking == 0)
            *out += halos(art, p.effects->halos, outerColor);
        *out += art;
        return true;
    }

    // Keeps only what shows inside a mask. A line that is cut becomes the filled outline of its own stroke.
    void clip(Frame *frame, const QPainterPath &area)
    {
        const QRectF areaBox = area.boundingRect();
        Frame inside;
        for (Stroke s : std::as_const(*frame)) {
            if ((maskWork -= s.path.elementCount() + area.elementCount() + 1) < 0) {
                note("Some masks were too detailed and were not applied.");
                inside.append(s);
                continue;
            }
            const double w = s.fill ? 0.01 : s.width;
            const QRectF box = s.path.boundingRect().adjusted(-w, -w, w, w);
            if (!box.intersects(areaBox))
                continue;
            if (!area.contains(box)) {
                const qint64 cost = qint64(s.path.elementCount()) * area.elementCount();
                if (cost > MaxMaskStep || (maskWork -= cost) < 0) {
                    note("Some masks were too detailed and were not applied.");
                    inside.append(s);
                    continue;
                }
                if (!s.fill) {
                    QPainterPathStroker stroker;
                    stroker.setWidth(s.width);
                    stroker.setCapStyle(s.cap);
                    stroker.setJoinStyle(s.join);
                    s.path = stroker.createStroke(s.path);
                    s.path.setFillRule(Qt::WindingFill);
                    s.fill = true;
                    s.width = 0;
                }
                s.path = s.path.intersected(area);
                if (s.path.isEmpty())
                    continue;
            }
            inside.append(s);
        }
        *frame = inside;
    }

    // The area a mask lets through: all of its filled shapes together.
    QPainterPath maskArea(const Frame &mask)
    {
        QPainterPath area;
        for (const Stroke &s : mask) {
            if (!s.fill)
                continue;
            const qint64 cost = qint64(s.path.elementCount()) * std::max(1, area.elementCount());
            if (area.isEmpty())
                area = s.path;
            else if (cost <= MaxMaskStep && (maskWork -= cost) >= 0)
                area = area.united(s.path);
        }
        return area;
    }

    // Draws a display list, bottom depth first. With byDepth, each depth's shapes are kept apart (the main
    // timeline, so depths can become layers); otherwise everything lands in out.
    bool render(const DisplayList &list, int frame, const QTransform &outer, const ColorChange &outerColor,
                int nesting, Frame *out, Drawings *byDepth, int pass = -1)
    {
        struct Mask {
            int upTo;
            QPainterPath area;
        };
        QVector<Mask> masks;
        for (auto it = list.constBegin(); it != list.constEnd(); ++it) {
            const int depth = it.key();
            masks.erase(std::remove_if(masks.begin(), masks.end(), [depth](const Mask &m) { return m.upTo < depth; }),
                        masks.end());
            Frame art;
            masking += it->clipDepth > 0;
            // Copies of symbols stay copies on the main timeline, unless a mask has to cut into them.
            const bool ok = item(*it, pass >= 0 && it->born > 0 ? pass : frame, outer, outerColor, nesting, &art,
                                 byDepth && masks.isEmpty() && it->clipDepth == 0);
            masking -= it->clipDepth > 0;
            if (!ok)
                return false;
            if (it->clipDepth > 0) {
                if (masks.size() < MaxMasks)
                    masks.append({it->clipDepth, maskArea(art)});
                else
                    note("Some masks were too detailed and were not applied.");
                continue;
            }
            if (art.isEmpty())
                continue;
            for (const Mask &m : std::as_const(masks))
                clip(&art, m.area);
            if (art.isEmpty())
                continue;
            if (byDepth)
                (*byDepth)[depth] += art;
            else
                *out += art;
        }
        return true;
    }
};

bool sameDrawings(const Drawings &a, const Drawings &b)
{
    if (a.size() != b.size())
        return false;
    for (auto i = a.constBegin(), j = b.constBegin(); i != a.constEnd(); ++i, ++j)
        if (i.key() != j.key() || !sameFrame(i.value(), j.value()))
            return false;
    return true;
}

// Depths become layers, bottom depth at the bottom. With more depths than layers allowed, neighbours share
// a layer, which keeps everything in the same order so the picture does not change.
QVector<Layer> layersFrom(const QVector<Drawings> &frames)
{
    QMap<int, bool> seen;
    for (const Drawings &d : frames)
        for (auto it = d.constBegin(); it != d.constEnd(); ++it)
            seen.insert(it.key(), true);
    const QList<int> depths = seen.keys();
    const int count = qBound(1, int(depths.size()), int(Document::MaxLayers));
    QVector<Layer> layers;
    for (int n = 0; n < count; ++n) {
        Layer layer;
        layer.name = QString("Layer %1").arg(n + 1);
        const int from = int(n * depths.size() / count), to = int((n + 1) * depths.size() / count);
        bool still = frames.size() > 1;
        for (const Drawings &d : frames) {
            Frame drawing;
            for (int k = from; k < to; ++k)
                drawing += d.value(depths[k]);
            still = still && (layer.frames.isEmpty() || sameFrame(layer.frames.first(), drawing));
            layer.frames.append(drawing);
        }
        if (still) {
            layer.still = true;
            layer.frames.resize(1);
        }
        layers.append(layer);
    }
    return layers;
}

// The movie's bytes after the eight-byte header, unpacked if they were packed.
bool unpack(const QByteArray &file, QByteArray *body, QString *error)
{
    if (file.size() < 9 || (file.mid(1, 2) != "WS") || (file[0] != 'F' && file[0] != 'C' && file[0] != 'Z')) {
        *error = "This is not a Flash movie (.swf).";
        return false;
    }
    if (file.size() > MaxBytes) {
        *error = "The file is too large.";
        return false;
    }
    const uchar *bytes = reinterpret_cast<const uchar *>(file.constData());
    const quint32 length = Reader(bytes + 4, 4).u32();      // of the whole movie once unpacked
    if (file[0] == 'F') {
        *body = file.mid(8);
    } else if (length < 9 || length > quint32(MaxBytes)) {
        *error = Damaged;
        return false;
    } else if (file[0] == 'C') {
        // A movie cut short is still worth opening for the part that is there.
        swfInflate(bytes + 8, file.size() - 8, length - 8, body);
    } else if (file.size() > 12) {
        swfLzma(bytes + 12, file.size() - 12, length - 8, body);    // four more bytes give the packed size
    }
    if (body->isEmpty()) {
        *error = Damaged;
        return false;
    }
    return true;
}

} // namespace

bool readSwf(const QByteArray &file, SwfMovie *movie, QString *error)
{
    QByteArray body;
    if (!unpack(file, &body, error))
        return false;
    Reader r(reinterpret_cast<const uchar *>(body.constData()), body.size());
    const QRectF stage = r.rect();
    const int rate = r.u16();
    r.u16();   // the frame count; the frames actually present are counted instead
    Parser parser;
    parser.version = uchar(file[3]);
    Timeline main;
    if (r.bad || !parser.tags(r, &main, 0))
        parser.note("Part of the movie was damaged or too big, and was left out.");
    if (main.isEmpty()) {
        *error = Damaged;
        return false;
    }

    // A one-frame movie whose animation lives inside movie clips: play the clips out. When one clip is all
    // there is, it stands in for the main timeline, so its depths become the layers.
    QTransform toPage = QTransform::fromTranslate(-stage.x(), -stage.y());
    ColorChange tint;
    int standIn = 0;        // the clip that is being played as the movie, if any
    if (main.size() == 1 && main.first().size() == 1) {
        const Placed only = main.first().first();
        const Timeline inside = parser.sprites.value(only.id);
        if (inside.size() > 1 && only.clipDepth == 0) {
            main = inside;
            standIn = only.id;
            toPage = only.matrix * toPage;
            tint = only.color;
        }
    }
    // The sounds that play: those of the movie itself, and of the clip standing in for it.
    QVector<SoundStart> starts;
    QVector<SoundStream> streams;
    for (int id : {0, standIn}) {
        const SoundTrack t = parser.tracks.take(id);
        starts += t.starts;
        streams += t.streams;
    }
    if (!parser.tracks.isEmpty())
        parser.note("Sounds inside movie clips were left out.");
    QSet<int> soundFrames;
    for (const SoundStart &s : std::as_const(starts))
        soundFrames.insert(s.frame);
    for (const SoundStream &s : std::as_const(streams))
        soundFrames.insert(s.first);
    QHash<int, int> drawingFor;     // timeline frame -> frame of the drawing

    int count = int(main.size());
    if (count == 1) {
        for (const Placed &p : std::as_const(main.first()))
            count = std::max(count, int(parser.sprites.value(p.id).size()));
    }

    // Draw every frame; a frame that looks exactly like the one before just makes that one stay up longer.
    QVector<Drawings> frames;
    QVector<int> holds;
    for (int i = 0; i < count; ++i) {
        Drawings now;
        const qint64 keptBefore = parser.kept;
        const qint64 pointsBefore = parser.pointsKept;
        if (!parser.render(main[std::min(i, int(main.size()) - 1)], i, toPage, tint, 0, nullptr, &now)) {
            if (frames.isEmpty()) {
                *error = "This movie has too much in it for Driftline to open.";
                return false;
            }
            parser.note("The movie has too much in it, so only the first part was brought in.");
            break;
        }
        // A frame where a sound starts stays a frame of its own.
        if (!frames.isEmpty() && holds.last() < Document::MaxHold && !soundFrames.contains(i)
            && sameDrawings(frames.last(), now)) {
            ++holds.last();
            parser.kept = keptBefore;
            parser.pointsKept = pointsBefore;
            continue;
        }
        if (frames.size() == Document::MaxFrames) {
            parser.notes.insert(QString("Only the first %1 frames were brought in.").arg(Document::MaxFrames));
            break;
        }
        if (soundFrames.contains(i))
            drawingFor.insert(i, int(frames.size()));
        frames.append(now);
        holds.append(1);
    }

    qint64 soundBytes = 0;
    auto addSound = [&](int frame, const QString &name, const QByteArray &data, double volume) {
        const auto at = drawingFor.constFind(frame);
        if (at == drawingFor.constEnd() || data.isEmpty())
            return;
        if (movie->sounds.size() >= Document::MaxSounds || soundBytes + data.size() > Document::MaxSoundBytes) {
            parser.note("There were too many sounds, so some were left out.");
            return;
        }
        soundBytes += data.size();
        movie->sounds.append({name, data, *at, volume});
    };
    movie->sounds.clear();
    for (const SoundStart &s : std::as_const(starts)) {
        const auto sample = parser.samples.constFind(s.id);
        if (sample != parser.samples.constEnd())
            addSound(s.frame, parser.names.value(s.id, QString("Sound %1").arg(movie->sounds.size() + 1)),
                     sample->data, s.volume);
    }
    for (const SoundStream &s : std::as_const(streams))
        addSound(s.first, QString("Sound %1").arg(movie->sounds.size() + 1),
                 s.format == 2 ? s.data : wavFile(s.data, s.rate, s.channels, s.bits), 1);

    // The symbols take the names the movie gives their clips.
    for (int i = 0; i < parser.symbols.size(); ++i) {
        QString name = parser.names.value(parser.symbolOf[i]);
        parser.symbols[i].name = name.isEmpty() ? QString("Movie clip %1").arg(i + 1) : name;
    }
    movie->symbols = parser.symbols;
    movie->layers = layersFrom(frames);
    bool anything = false;
    for (const Layer &layer : std::as_const(movie->layers))
        for (const Frame &frame : layer.frames)
            anything = anything || !frame.isEmpty();
    if (!anything)
        parser.note("No drawings Driftline can show were found on the timeline.");

    movie->page = QSizeF(qBound(1.0, stage.width(), 10000.0), qBound(1.0, stage.height(), 10000.0));
    movie->background = parser.background;
    movie->fps = qBound(1, int(std::lround(rate / 256.0)), 60);
    movie->holds = holds;
    movie->notes = QStringList(parser.notes.begin(), parser.notes.end());
    movie->notes.sort();
    return true;
}
