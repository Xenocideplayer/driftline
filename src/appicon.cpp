#include "appicon.h"

#include <QBuffer>
#include <QDataStream>
#include <QDir>
#include <QPainter>
#include <QPainterPath>
#include <QSaveFile>

namespace {

QByteArray png(const QImage &image)
{
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return bytes;
}

// One picture the way .ico files store small sizes: a bitmap header, the pixels from the bottom row up,
// then a one-bit "see-through" mask that modern Windows ignores but still expects to be there.
QByteArray icoBitmap(const QImage &source)
{
    const QImage image = source.convertToFormat(QImage::Format_ARGB32);
    const int size = image.width();
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    out.setByteOrder(QDataStream::LittleEndian);
    out << quint32(40) << qint32(size) << qint32(size * 2) << quint16(1) << quint16(32);
    out << quint32(0) << quint32(0) << qint32(0) << qint32(0) << quint32(0) << quint32(0);
    for (int y = size - 1; y >= 0; --y)
        for (int x = 0; x < size; ++x)
            out << quint32(image.pixel(x, y));    // lands in the file as blue, green, red, alpha
    const QByteArray mask((size + 31) / 32 * 4 * size, '\0');
    out.writeRawData(mask.constData(), mask.size());
    return bytes;
}

bool writeFile(const QString &path, const QByteArray &bytes, QString *error)
{
    QSaveFile file(path);
    if (file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit())
        return true;
    *error = "Couldn't write " + path + ": " + file.errorString();
    return false;
}

} // namespace

QVector<int> appIconSizes()
{
    return {16, 24, 32, 48, 64, 128, 256};
}

// The same picture as appIcon() in icons.cpp, which is fixed at 64 pixels; tests keep the two in step.
QImage appIconImage(int size)
{
    QImage image(size, size, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(size / 64.0, size / 64.0);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(38, 50, 66));
    p.drawRoundedRect(QRectF(2, 2, 60, 60), 14, 14);
    QPainterPath wave(QPointF(10, 42));
    wave.cubicTo(20, 8, 32, 14, 32, 32);
    wave.cubicTo(32, 50, 44, 56, 54, 22);
    p.strokePath(wave, QPen(QColor(90, 220, 205), 7, Qt::SolidLine, Qt::RoundCap));
    p.setBrush(QColor(255, 190, 70));
    p.drawEllipse(QPointF(54, 22), 6, 6);
    return image;
}

QByteArray appIconIco()
{
    const QVector<int> sizes = appIconSizes();
    QVector<QByteArray> pictures;
    for (int size : sizes)    // 256 is stored as a PNG, as Windows expects; smaller sizes as plain bitmaps
        pictures.append(size < 256 ? icoBitmap(appIconImage(size)) : png(appIconImage(size)));

    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    out.setByteOrder(QDataStream::LittleEndian);
    out << quint16(0) << quint16(1) << quint16(sizes.size());
    quint32 offset = quint32(6 + 16 * sizes.size());
    for (int i = 0; i < sizes.size(); ++i) {
        const quint8 side = quint8(sizes[i] % 256);    // 0 stands for 256
        out << side << side << quint8(0) << quint8(0) << quint16(1) << quint16(32);
        out << quint32(pictures[i].size()) << offset;
        offset += quint32(pictures[i].size());
    }
    for (const QByteArray &picture : pictures)
        out.writeRawData(picture.constData(), picture.size());
    return bytes;
}

bool writeAppIcons(const QString &folder, QString *error)
{
    const QDir dir(folder);
    if (!dir.mkpath(".")) {
        *error = "Couldn't make the folder " + folder;
        return false;
    }
    for (int size : appIconSizes())
        if (!writeFile(dir.filePath(QString("driftline-%1.png").arg(size)), png(appIconImage(size)), error))
            return false;
    return writeFile(dir.filePath("driftline.ico"), appIconIco(), error);
}
