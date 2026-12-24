#include "gifwriter.h"

#include "tween.h"

#include <algorithm>
#include <climits>
#include <cstring>

namespace {

constexpr int SeeThroughBelow = 128;   // GIF pixels are either there or not: softer edges are cut off here

struct Counted {
    QRgb color;
    qint64 count;
};

int channel(QRgb color, int which)
{
    return (color >> (which * 8)) & 0xff;
}

// A group of similar colours that will share one palette entry.
struct Box {
    int from, to;        // its colours, as a range of the list
    int widest = 0;      // the channel in which they differ most
    qint64 score = 0;    // how much splitting it would help: 0 when it cannot be split
};

Box measure(const QVector<Counted> &colors, int from, int to)
{
    Box box{from, to};
    qint64 pixels = 0;
    int range = 0;
    for (int c = 0; c < 3; ++c) {
        int low = 255, high = 0;
        for (int i = from; i < to; ++i) {
            low = std::min(low, channel(colors[i].color, c));
            high = std::max(high, channel(colors[i].color, c));
        }
        if (high - low > range) {
            range = high - low;
            box.widest = c;
        }
    }
    for (int i = from; i < to; ++i)
        pixels += colors[i].count;
    box.score = pixels * range;
    return box;
}

QRgb average(const QVector<Counted> &colors, const Box &box)
{
    qint64 sum[3] = {0, 0, 0}, pixels = 0;
    for (int i = box.from; i < box.to; ++i) {
        for (int c = 0; c < 3; ++c)
            sum[c] += channel(colors[i].color, c) * colors[i].count;
        pixels += colors[i].count;
    }
    return qRgb(int(sum[2] / pixels), int(sum[1] / pixels), int(sum[0] / pixels));
}

// Median cut: keep halving the group that matters most, at the point with half its pixels on each side.
QVector<QRgb> medianCut(QVector<Counted> colors, int wanted)
{
    QVector<Box> boxes{measure(colors, 0, colors.size())};
    while (boxes.size() < wanted) {
        int best = 0;
        for (int i = 1; i < boxes.size(); ++i)
            if (boxes[i].score > boxes[best].score)
                best = i;
        const Box box = boxes[best];
        if (box.score == 0)
            break;
        std::sort(colors.begin() + box.from, colors.begin() + box.to, [&box](const Counted &a, const Counted &b) {
            const int x = channel(a.color, box.widest), y = channel(b.color, box.widest);
            return x != y ? x < y : a.color < b.color;     // the same file on every system
        });
        qint64 pixels = 0, seen = 0;
        for (int i = box.from; i < box.to; ++i)
            pixels += colors[i].count;
        int cut = box.from;
        while (cut < box.to - 1 && (seen += colors[cut].count) * 2 < pixels)
            ++cut;
        cut = std::max(cut, box.from + 1);
        boxes[best] = measure(colors, box.from, cut);
        boxes.append(measure(colors, cut, box.to));
    }
    QVector<QRgb> palette;
    for (const Box &box : std::as_const(boxes))
        palette.append(average(colors, box));
    return palette;
}

// Collects LZW codes, lowest bit first, into GIF's data blocks of up to 255 bytes.
class BlockWriter {
public:
    explicit BlockWriter(QByteArray *out) : m_out(out) {}
    void put(int code, int bits)
    {
        m_pending |= quint32(code) << m_pendingBits;
        m_pendingBits += bits;
        for (; m_pendingBits >= 8; m_pendingBits -= 8, m_pending >>= 8)
            byte(int(m_pending & 0xff));
    }
    void finish()
    {
        if (m_pendingBits > 0)
            byte(int(m_pending & 0xff));
        flush();
        m_out->append('\0');    // an empty block ends the picture
    }

private:
    void byte(int value)
    {
        m_block[m_used++] = char(value);
        if (m_used == 255)
            flush();
    }
    void flush()
    {
        if (m_used == 0)
            return;
        m_out->append(char(m_used));
        m_out->append(m_block, m_used);
        m_used = 0;
    }

    QByteArray *m_out;
    quint32 m_pending = 0;
    int m_pendingBits = 0;
    char m_block[255];
    int m_used = 0;
};

// The LZW dictionary: which code stands for "this earlier code followed by this pixel".
class CodeTable {
public:
    CodeTable() { clear(); }
    void clear() { std::fill(m_keys, m_keys + Slots, -1); }
    // The place for a pair: either holding it already, or free for it.
    int slot(int key) const
    {
        int i = int((quint32(key) * 0x9E3779B1u) >> 19);
        while (m_keys[i] != -1 && m_keys[i] != key)
            i = (i + 1) & (Slots - 1);
        return i;
    }
    bool has(int slot) const { return m_keys[slot] != -1; }
    int code(int slot) const { return m_codes[slot]; }
    void set(int slot, int key, int code)
    {
        m_keys[slot] = key;
        m_codes[slot] = qint16(code);
    }

private:
    static constexpr int Slots = 8192;   // twice the 4096 codes GIF allows, so lookups stay short
    int m_keys[Slots];
    qint16 m_codes[Slots];
};

QByteArray lzwPacked(const QByteArray &pixels, int minCodeBits)
{
    QByteArray out;
    out.reserve(pixels.size() / 4 + 16);
    out.append(char(minCodeBits));
    BlockWriter blocks(&out);
    const int clearCode = 1 << minCodeBits, endCode = clearCode + 1;
    CodeTable table;
    int next = endCode + 1, bits = minCodeBits + 1;
    blocks.put(clearCode, bits);
    int prefix = uchar(pixels[0]);
    for (int i = 1; i < pixels.size(); ++i) {
        const int pixel = uchar(pixels[i]);
        const int key = prefix << 8 | pixel;
        const int slot = table.slot(key);
        if (table.has(slot)) {
            prefix = table.code(slot);
            continue;
        }
        blocks.put(prefix, bits);
        if (next < 4096) {
            table.set(slot, key, next);
            if (next == (1 << bits) && bits < 12)
                ++bits;     // the reader widens its codes at the same moment
            ++next;
        } else {
            blocks.put(clearCode, bits);    // dictionary full: both sides start again
            table.clear();
            next = endCode + 1;
            bits = minCodeBits + 1;
        }
        prefix = pixel;
    }
    blocks.put(prefix, bits);
    if (next == (1 << bits) && bits < 12)    // the reader widens after that last code, so must the end code
        ++bits;
    blocks.put(endCode, bits);
    blocks.finish();
    return out;
}

void put16(QByteArray *out, int value)
{
    out->append(char(value & 0xff));
    out->append(char(value >> 8 & 0xff));
}

} // namespace

void ColorCounter::add(const QImage &frame)
{
    for (int y = 0; y < frame.height(); ++y) {
        const QRgb *row = reinterpret_cast<const QRgb *>(frame.constScanLine(y));
        QRgb last = 0;
        qint64 *count = nullptr;    // flat areas are long runs of one colour, so look each run up once
        for (int x = 0; x < frame.width(); ++x) {
            if (qAlpha(row[x]) < SeeThroughBelow)
                continue;
            const QRgb color = row[x] | 0xff000000;
            if (!count || color != last) {
                count = &m_counts[color];
                last = color;
            }
            ++*count;
        }
    }
}

QVector<QRgb> ColorCounter::palette(int maxColors) const
{
    QVector<Counted> colors;
    qint64 pixels = 0;
    for (auto it = m_counts.constBegin(); it != m_counts.constEnd(); ++it) {
        colors.append({it.key(), it.value()});
        pixels += it.value();
    }
    // Most used first; the colour value breaks ties so the same drawing always gives the same file.
    std::sort(colors.begin(), colors.end(), [](const Counted &a, const Counted &b) {
        return a.count != b.count ? a.count > b.count : a.color < b.color;
    });
    QVector<QRgb> palette;
    int exact = colors.size();
    if (exact > maxColors) {
        // Anything covering a thousandth of the animation is a flat area whose colour must not drift.
        exact = 0;
        while (exact < maxColors / 2 && colors[exact].count * 1000 >= pixels)
            ++exact;
    }
    for (int i = 0; i < exact; ++i)
        palette.append(colors[i].color);
    if (exact < colors.size())
        palette += medianCut(colors.mid(exact), maxColors - exact);
    return palette;
}

ColorMatcher::ColorMatcher(const QVector<QRgb> &palette, int transparentIndex, bool dither)
    : m_palette(palette), m_transparent(transparentIndex), m_dither(dither)
{
    for (int i = palette.size() - 1; i >= 0; --i)
        if (i != transparentIndex)
            m_known.insert(palette[i] | 0xff000000, i);
}

int ColorMatcher::nearest(QRgb color)
{
    const auto known = m_known.constFind(color);
    if (known != m_known.constEnd())
        return *known;
    int best = 0, bestDistance = INT_MAX;
    for (int i = 0; i < m_palette.size(); ++i) {
        if (i == m_transparent)
            continue;
        const int r = qRed(color) - qRed(m_palette[i]), g = qGreen(color) - qGreen(m_palette[i]),
                  b = qBlue(color) - qBlue(m_palette[i]);
        const int distance = r * r + g * g + b * b;
        if (distance < bestDistance) {
            bestDistance = distance;
            best = i;
        }
    }
    m_known.insert(color, best);
    return best;
}

// Pattern dithering: choose 16 palette colours one at a time, each making up for what the ones before missed,
// so that together they average out close to the wanted colour. A palette colour is simply chosen 16 times.
const ColorMatcher::Mix &ColorMatcher::mixFor(QRgb color)
{
    const auto known = m_mixes.constFind(color);
    if (known != m_mixes.constEnd())
        return *known;
    Mix mix;
    int missedRed = 0, missedGreen = 0, missedBlue = 0;
    for (uchar &entry : mix) {
        // Only three quarters of the shortfall is chased: a little less exact, much less speckled.
        const QRgb goal = qRgb(qBound(0, qRed(color) + missedRed * 3 / 4, 255),
                               qBound(0, qGreen(color) + missedGreen * 3 / 4, 255),
                               qBound(0, qBlue(color) + missedBlue * 3 / 4, 255));
        const int index = nearest(goal);
        entry = uchar(index);
        missedRed += qRed(color) - qRed(m_palette[index]);
        missedGreen += qGreen(color) - qGreen(m_palette[index]);
        missedBlue += qBlue(color) - qBlue(m_palette[index]);
    }
    std::sort(mix.begin(), mix.end(), [this](uchar a, uchar b) {
        return qGray(m_palette[a]) != qGray(m_palette[b]) ? qGray(m_palette[a]) < qGray(m_palette[b]) : a < b;
    });
    return *m_mixes.insert(color, mix);
}

QByteArray ColorMatcher::match(const QImage &frame)
{
    // The order in which the places of a 4 x 4 square turn lighter, spread as evenly as possible.
    static constexpr int Pattern[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    QByteArray out(frame.width() * frame.height(), Qt::Uninitialized);
    char *to = out.data();
    for (int y = 0; y < frame.height(); ++y) {
        const QRgb *row = reinterpret_cast<const QRgb *>(frame.constScanLine(y));
        QRgb last = 0;
        int index = -1;
        const Mix *mix = nullptr;       // good until mixFor is next called
        QRgb mixed = 0;
        for (int x = 0; x < frame.width(); ++x) {
            if (m_transparent >= 0 && qAlpha(row[x]) < SeeThroughBelow) {
                *to++ = char(m_transparent);
                continue;
            }
            const QRgb color = row[x] | 0xff000000;
            if (m_dither) {
                if (!mix || color != mixed) {   // flat areas are long runs of one colour
                    mix = &mixFor(color);
                    mixed = color;
                }
                *to++ = char((*mix)[Pattern[y & 3][x & 3]]);
                continue;
            }
            if (index < 0 || color != last) {
                index = nearest(color);
                last = color;
            }
            *to++ = char(index);
        }
    }
    return out;
}

bool GifWriter::open(const QString &path, QSize size, const QVector<QRgb> &palette, int transparentIndex,
                     QString *error)
{
    m_file.setFileName(path);
    if (!m_file.open(QIODevice::WriteOnly)) {
        *error = QString("Couldn't save %1. Check that the folder still exists and has room.").arg(path);
        return false;
    }
    m_size = size;
    m_transparent = transparentIndex;
    m_previous.clear();
    m_bits = 1;
    while ((1 << m_bits) < int(palette.size()))
        ++m_bits;

    QByteArray head("GIF89a");
    put16(&head, size.width());
    put16(&head, size.height());
    head.append(char(0x80 | (m_bits - 1) << 4 | (m_bits - 1)));   // one colour table for every frame, this big
    head.append('\0');                                            // background colour: unused
    head.append('\0');                                            // square pixels
    for (int i = 0; i < (1 << m_bits); ++i) {
        const QRgb color = i < palette.size() ? palette[i] : 0;
        head.append(char(qRed(color)));
        head.append(char(qGreen(color)));
        head.append(char(qBlue(color)));
    }
    // The looping extension every player understands; a repeat count of 0 means for ever.
    head.append("\x21\xFF\x0B" "NETSCAPE2.0" "\x03\x01", 16);
    put16(&head, 0);
    head.append('\0');
    m_file.write(head);
    return true;
}

// The smallest rectangle holding every pixel that differs from the last frame (one pixel when none do).
QRect GifWriter::changedArea(const QByteArray &pixels) const
{
    const int w = m_size.width(), h = m_size.height();
    // See-through frames are wiped before the next one is shown, so they have to be whole.
    if (m_previous.isEmpty() || m_transparent >= 0)
        return QRect(0, 0, w, h);
    const char *now = pixels.constData(), *before = m_previous.constData();
    int top = 0, bottom = h - 1;
    while (top < h && std::memcmp(now + top * w, before + top * w, w) == 0)
        ++top;
    if (top == h)
        return QRect(0, 0, 1, 1);
    while (std::memcmp(now + bottom * w, before + bottom * w, w) == 0)
        --bottom;
    int left = w - 1, right = 0;
    for (int y = top; y <= bottom; ++y) {
        const char *a = now + y * w, *b = before + y * w;
        int x = 0;
        while (x < left && a[x] == b[x])
            ++x;
        left = x;
        x = w - 1;
        while (x > right && a[x] == b[x])
            --x;
        right = x;
    }
    return QRect(QPoint(left, top), QPoint(right, bottom));
}

void GifWriter::addFrame(const QByteArray &pixels, int hundredths)
{
    const QRect area = changedArea(pixels);
    QByteArray part;
    if (area.size() == m_size) {
        part = pixels;
    } else {
        part.reserve(area.width() * area.height());
        for (int y = area.top(); y <= area.bottom(); ++y)
            part.append(pixels.constData() + y * m_size.width() + area.left(), area.width());
    }

    QByteArray head("\x21\xF9\x04", 3);            // how to show the picture that follows
    // Solid frames are left in place for the next one to draw over; see-through ones are wiped first.
    head.append(char(m_transparent >= 0 ? 2 << 2 | 1 : 1 << 2));
    put16(&head, hundredths);
    head.append(char(std::max(m_transparent, 0)));
    head.append('\0');
    head.append('\x2C');                           // the picture: where it goes and how big it is
    put16(&head, area.left());
    put16(&head, area.top());
    put16(&head, area.width());
    put16(&head, area.height());
    head.append('\0');                             // no colour table of its own, not interlaced
    m_file.write(head);
    m_file.write(lzwPacked(part, std::max(2, m_bits)));
    m_previous = pixels;
}

bool GifWriter::close(QString *error)
{
    m_file.write("\x3B", 1);
    if (m_file.commit())
        return true;
    *error = QString("Couldn't finish saving %1. The disk may be full.").arg(m_file.fileName());
    return false;
}

QVector<int> gifDelays(const Document &doc)
{
    QVector<int> delays;
    int ticks = 0, written = 0;
    const QVector<Moment> all = moments(doc);
    for (int i = 0; i < all.size(); ++i) {
        ticks += all[i].ticks;
        // Aim each frame's end at the true time, so rounding never adds up over a long animation.
        int delay = qRound(ticks * 100.0 / doc.fps()) - written;
        // Players slow frames shorter than 2 hundredths right down. Above 50 pictures a second there is not
        // room for them all: one whose time has already been used up is left out (never the last).
        if (delay > 0 || i + 1 == all.size())
            delay = std::max(2, delay);
        else
            delay = 0;
        delays.append(delay);
        written += delay;
    }
    return delays;
}

bool exportGif(const Document &doc, const QString &path, const ExportOptions &options, QString *error,
               const ExportProgress &progress)
{
    const QSize size = exportSize(doc, options.percent);
    *error = sizeProblem(size);
    if (!error->isEmpty())
        return false;
    const QVector<Moment> all = moments(doc);
    const int frames = all.size();
    const auto picture = [&](int i) {
        QImage image = renderFrame(doc, all[i].frame, size, options.transparent, all[i].tick);
        image.convertTo(QImage::Format_ARGB32);
        return image;
    };
    // Twice through the animation: the colours have to be chosen before the first frame can be written,
    // and keeping every frame in memory in between would not fit for long or large animations.
    ColorCounter counter;
    for (int f = 0; f < frames; ++f) {
        if (progress && !progress(f, frames * 2))
            return false;
        counter.add(picture(f));
    }
    QVector<QRgb> palette = counter.palette(options.transparent ? 255 : 256);
    const int seeThrough = options.transparent ? palette.size() : -1;
    if (options.transparent)
        palette.append(qRgb(0, 0, 0));

    GifWriter gif;
    if (!gif.open(path, size, palette, seeThrough, error))
        return false;
    ColorMatcher matcher(palette, seeThrough, options.dither);
    const QVector<int> delays = gifDelays(doc);
    for (int f = 0; f < frames; ++f) {
        if (progress && !progress(frames + f, frames * 2))
            return false;
        if (delays[f] > 0)
            gif.addFrame(matcher.match(picture(f)), delays[f]);
    }
    return gif.close(error);
}
