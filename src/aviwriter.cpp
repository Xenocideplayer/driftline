#include "aviwriter.h"

#include "tween.h"

#include <QBuffer>
#include <algorithm>

namespace {

constexpr int HeaderBytes = 224;                    // everything before the first frame
constexpr qint64 MaxBytes = 2000ll * 1000 * 1000;   // many players stop reading an AVI at 2 GB

void put32(QByteArray *out, quint32 value)
{
    for (int shift = 0; shift < 32; shift += 8)
        out->append(char(value >> shift & 0xff));
}

void put16(QByteArray *out, int value)
{
    out->append(char(value & 0xff));
    out->append(char(value >> 8 & 0xff));
}

} // namespace

bool AviWriter::open(const QString &path, QSize size, int fps, QString *error)
{
    m_file.setFileName(path);
    if (!m_file.open(QIODevice::WriteOnly)) {
        *error = QString("Couldn't save %1. Check that the folder still exists and has room.").arg(path);
        return false;
    }
    m_size = size;
    m_fps = fps;
    m_movieBytes = 0;
    m_biggest = 0;
    m_index.clear();
    m_file.write(header());     // sizes and counts are not known yet: close() writes it again
    return true;
}

// RIFF 'AVI ' { LIST 'hdrl' { avih, LIST 'strl' { strh, strf } }, LIST 'movi' { frames }, idx1 }.
// Every number is little-endian and every size counts what follows it.
QByteArray AviWriter::header() const
{
    const quint32 frames = quint32(m_index.size() / 16);
    const quint32 movie = quint32(4 + m_movieBytes);            // 'movi' and the frames
    QByteArray h;
    h.append("RIFF");
    put32(&h, quint32(HeaderBytes + m_movieBytes + m_index.size()));   // the file, less these 8 bytes, plus idx1's 8
    h.append("AVI ");

    h.append("LIST");
    put32(&h, 4 + 8 + 56 + 12 + 8 + 56 + 8 + 40);
    h.append("hdrl");
    h.append("avih");                                // about the whole file
    put32(&h, 56);
    put32(&h, quint32(qRound(1000000.0 / m_fps)));   // microseconds per frame
    put32(&h, quint32(m_biggest) * m_fps);           // most bytes in any one second
    put32(&h, 0);                                    // no padding rule
    put32(&h, 0x10);                                 // there is an index at the end
    put32(&h, frames);
    put32(&h, 0);                                    // nothing to preload
    put32(&h, 1);                                    // one stream: the pictures
    put32(&h, quint32(m_biggest));
    put32(&h, quint32(m_size.width()));
    put32(&h, quint32(m_size.height()));
    h.append(QByteArray(16, '\0'));                  // reserved

    h.append("LIST");
    put32(&h, 4 + 8 + 56 + 8 + 40);
    h.append("strl");
    h.append("strh");                                // about the picture stream
    put32(&h, 56);
    h.append("vids");
    h.append("MJPG");
    put32(&h, 0);                                    // no flags
    put32(&h, 0);                                    // priority and language: unused
    put32(&h, 0);                                    // nothing to preload
    put32(&h, 1);                                    // rate / scale = frames per second
    put32(&h, quint32(m_fps));
    put32(&h, 0);                                    // starts at the beginning
    put32(&h, frames);
    put32(&h, quint32(m_biggest));
    put32(&h, 0xFFFFFFFFu);                          // quality: whatever the player prefers
    put32(&h, 0);                                    // frames differ in size
    put16(&h, 0);                                    // where it sits in the window: all of it
    put16(&h, 0);
    put16(&h, m_size.width());
    put16(&h, m_size.height());
    h.append("strf");                                // the picture format, as a Windows bitmap header
    put32(&h, 40);
    put32(&h, 40);
    put32(&h, quint32(m_size.width()));
    put32(&h, quint32(m_size.height()));
    put16(&h, 1);                                    // one plane
    put16(&h, 24);                                   // full colour
    h.append("MJPG");
    put32(&h, quint32(m_size.width() * m_size.height() * 3));
    h.append(QByteArray(16, '\0'));                  // print size and palette: unused

    h.append("LIST");
    put32(&h, movie);
    h.append("movi");
    Q_ASSERT(h.size() == HeaderBytes);
    return h;
}

bool AviWriter::addFrame(const QByteArray &jpeg, QString *error)
{
    const int padded = jpeg.size() + (jpeg.size() & 1);    // chunks start on even positions
    if (HeaderBytes + m_movieBytes + 8 + padded + m_index.size() + 24 > MaxBytes) {
        *error = "This video would be too big for one AVI file. Try a smaller size, or export fewer frames.";
        return false;
    }
    QByteArray chunk("00dc");                    // stream 0, a compressed picture
    put32(&chunk, quint32(jpeg.size()));
    m_file.write(chunk);
    m_file.write(jpeg);
    if (padded > jpeg.size())
        m_file.write("\0", 1);

    m_index.append("00dc");
    put32(&m_index, 0x10);                       // a complete picture: players can jump straight to it
    put32(&m_index, quint32(4 + m_movieBytes));  // counted from the word 'movi'
    put32(&m_index, quint32(jpeg.size()));
    m_movieBytes += 8 + padded;
    m_biggest = std::max(m_biggest, int(jpeg.size()));
    return true;
}

bool AviWriter::close(QString *error)
{
    QByteArray index("idx1");
    put32(&index, quint32(m_index.size()));
    m_file.write(index);
    m_file.write(m_index);
    if (m_file.seek(0) && m_file.write(header()) == HeaderBytes && m_file.commit())
        return true;
    *error = QString("Couldn't finish saving %1. The disk may be full.").arg(m_file.fileName());
    return false;
}

QSize videoSize(const Document &doc, int percent)
{
    const QSize size = exportSize(doc, percent);
    return QSize(size.width() + (size.width() & 1), size.height() + (size.height() & 1));
}

bool exportVideo(const Document &doc, const QString &path, const ExportOptions &options, QString *error,
                 const ExportProgress &progress)
{
    const QSize size = videoSize(doc, options.percent);
    *error = sizeProblem(size);
    if (!error->isEmpty())
        return false;
    AviWriter avi;
    if (!avi.open(path, size, doc.fps(), error))
        return false;
    const QVector<Moment> all = moments(doc);
    for (int i = 0; i < all.size(); ++i) {
        if (progress && !progress(i, all.size()))
            return false;
        // JPEG has no see-through pixels, so video always shows the page colour.
        const QImage image = renderFrame(doc, all[i].frame, size, false, all[i].tick).convertToFormat(QImage::Format_RGB888);
        QByteArray jpeg;
        QBuffer buffer(&jpeg);
        buffer.open(QIODevice::WriteOnly);
        if (!image.save(&buffer, "JPG", 92)) {
            *error = "Couldn't turn a frame into a video picture.";
            return false;
        }
        for (int tick = 0; tick < all[i].ticks; ++tick)
            if (tick % 8 == 7 && progress && !progress(i, all.size()))
                return false;
            else if (!avi.addFrame(jpeg, error))
                return false;
    }
    return avi.close(error);
}
