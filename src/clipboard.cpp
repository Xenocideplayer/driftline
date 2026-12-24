#include "clipboard.h"

#include "render.h"
#include "svgwriter.h"

#include <QFileInfo>
#include <QImageReader>
#include <QMimeData>
#include <QPainter>
#include <QUrl>
#include <algorithm>
#include <cmath>

namespace clip {

const char ShapesType[] = "application/x-driftline-shapes";

namespace {

const int MaxFiles = 20;                  // pictures taken from one drop
const qint64 MaxPixels = 64000000;        // a picture larger than this is not opened at all

// The box the shapes' ink fits in.
QRectF inkBox(const Document &doc, const Frame &shapes)
{
    QRectF box;
    for (const Stroke &s : doc.expanded(shapes)) {
        const double pad = s.fill ? 0 : (s.join == Qt::MiterJoin ? 2 * s.width : s.width);
        box |= s.path.boundingRect().adjusted(-pad - 1, -pad - 1, pad + 1, pad + 1);
    }
    return box;
}

QImage shrunk(const QImage &image)
{
    return image.width() > MaxSide || image.height() > MaxSide
               ? image.scaled(MaxSide, MaxSide, Qt::KeepAspectRatio, Qt::SmoothTransformation)
               : image;
}

QStringList pictureFiles(const QMimeData *data)
{
    QStringList files;
    const QList<QByteArray> known = QImageReader::supportedImageFormats();
    for (const QUrl &url : data->urls())
        if (url.isLocalFile() && known.contains(QFileInfo(url.toLocalFile()).suffix().toLower().toLatin1()))
            files.append(url.toLocalFile());
    return files;
}

} // namespace

QMimeData *pack(const Document &doc, const Frame &shapes)
{
    auto *data = new QMimeData;
    data->setData(ShapesType, doc.pack(shapes));
    const QRectF box = inkBox(doc, shapes);
    if (box.isEmpty())
        return data;
    data->setData("image/svg+xml", svgOfShapes(doc, shapes, box));
    const double scale = std::min(1.0, MaxSide / std::max(box.width(), box.height()));
    QImage image(std::max(1, int(std::ceil(box.width() * scale))), std::max(1, int(std::ceil(box.height() * scale))),
                 QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(scale, scale);
    p.translate(-box.topLeft());
    paintShapes(p, shapes, box, doc.symbols());
    p.end();
    data->setImageData(image);
    return data;
}

bool mayHoldPictures(const QMimeData *data)
{
    return data && (data->hasImage() || !pictureFiles(data).isEmpty());
}

QVector<QImage> pictures(const QMimeData *data, QString *problem)
{
    QVector<QImage> found;
    if (!data)
        return found;
    // Files first: a copied file may also carry a small preview of itself as a picture.
    const QStringList files = pictureFiles(data);
    for (const QString &file : files.mid(0, MaxFiles)) {
        QImageReader reader(file);
        reader.setAutoTransform(true);        // photos come in the right way up
        const QSize size = reader.size();
        QImage image;
        if (!size.isEmpty() && qint64(size.width()) * size.height() <= MaxPixels)
            image = reader.read();
        if (image.isNull())
            *problem = QString("The picture \"%1\" couldn't be opened. It may be damaged or very large.")
                           .arg(QFileInfo(file).fileName());
        else
            found.append(shrunk(image));
    }
    if (files.isEmpty() && data->hasImage()) {
        const QImage image = qvariant_cast<QImage>(data->imageData());
        if (!image.isNull())
            found.append(shrunk(image));
    }
    return found;
}

Stroke pictureShape(const QImage &image, QPointF centre, QSizeF room)
{
    const double scale = std::min({1.0, room.width() / image.width(), room.height() / image.height()});
    const QSizeF size(image.width() * scale, image.height() * scale);
    const QPointF corner = centre - QPointF(size.width() / 2, size.height() / 2);
    Stroke s;
    s.path.addRect(QRectF(corner, size));
    s.fill = true;
    s.color = QColor(160, 165, 175);
    s.brush = QBrush(image);
    s.brush.setTransform(QTransform(scale, 0, 0, scale, corner.x(), corner.y()));
    return s;
}

} // namespace clip
