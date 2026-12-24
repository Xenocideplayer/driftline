// Animated GIF files, written from the GIF89a specification: choosing the colours, LZW packing and the file layout.
#pragma once
#include "render.h"

#include <QHash>
#include <QSaveFile>
#include <array>

// Counts the colours of the frames it is shown, then picks the 256 or fewer that a GIF may use.
class ColorCounter {
public:
    void add(const QImage &frame);                // Format_ARGB32; see-through pixels are not counted
    // Every colour exactly when they fit. Otherwise the big flat areas keep their exact colours and the
    // rest (soft edges, gradients, photos) share what is left.
    QVector<QRgb> palette(int maxColors) const;

private:
    QHash<QRgb, qint64> m_counts;
};

// Finds the nearest palette colour for each pixel, remembering its answers. With `dither`, a colour that is not
// in the palette becomes a fine regular pattern of ones that are, which looks like it from a little way off.
// The pattern depends only on the pixel's place, so parts that don't move don't shimmer between frames.
class ColorMatcher {
public:
    ColorMatcher(const QVector<QRgb> &palette, int transparentIndex, bool dither = false);
    QByteArray match(const QImage &frame);        // Format_ARGB32 in; one palette index per pixel, row by row

private:
    int nearest(QRgb color);
    using Mix = std::array<uchar, 16>;            // palette indexes for the 16 places of the pattern, dark to light
    const Mix &mixFor(QRgb color);

    QVector<QRgb> m_palette;
    int m_transparent;
    QHash<QRgb, int> m_known;
    bool m_dither;
    QHash<QRgb, Mix> m_mixes;
};

// The file itself: one colour table for the whole animation, looping forever.
class GifWriter {
public:
    // transparentIndex: the palette entry that means "see-through", or -1 for a solid picture.
    bool open(const QString &path, QSize size, const QVector<QRgb> &palette, int transparentIndex, QString *error);
    void addFrame(const QByteArray &pixels, int hundredths);   // palette indexes; how long the frame stays up
    bool close(QString *error);

private:
    QRect changedArea(const QByteArray &pixels) const;

    QSaveFile m_file;
    QSize m_size;
    int m_bits = 1;             // the palette holds 2^bits colours
    int m_transparent = -1;
    QByteArray m_previous;      // the last frame, to store only the part that changed
};

// How long each picture stays up, in the hundredths of a second GIF counts in. 0: too quick to show, left out.
QVector<int> gifDelays(const Document &doc);
bool exportGif(const Document &doc, const QString &path, const ExportOptions &options, QString *error,
               const ExportProgress &progress = {});
