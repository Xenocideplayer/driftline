#include "render.h"

#include "tween.h"

#include <QFileInfo>
#include <QPainter>
#include <QSaveFile>
#include <cmath>

QPen linePen(const Stroke &line, const QColor &tint, double minWidth)
{
    const QBrush paint = !tint.isValid() && line.brush.style() != Qt::NoBrush ? line.brush
                                                                              : QBrush(tint.isValid() ? tint : line.color);
    // SvgMiterJoin cuts very sharp corners off the same way exported SVG pictures do.
    QPen pen(paint, std::max(line.width, minWidth), Qt::SolidLine, line.cap,
             line.join == Qt::MiterJoin ? Qt::SvgMiterJoin : line.join);
    pen.setMiterLimit(4);
    return pen;
}

static void paintLevel(QPainter &painter, const Frame &frame, const QRectF &visible, const QVector<Symbol> &symbols,
                       const QColor &tint, double minWidth, int level, int *budget)
{
    for (const Stroke &s : frame) {
        if (level > 0 && (*budget -= 1 + s.path.elementCount() / 16) < 0)
            return;
        const double pad = s.join == Qt::MiterJoin && !s.fill ? 2 * s.width : s.width;
        const QRectF box = s.path.controlPointRect().adjusted(-pad, -pad, pad, pad);
        if (s.use) {
            const Symbol *found = nullptr;
            for (const Symbol &candidate : symbols)
                if (candidate.id == s.use->symbol)
                    found = &candidate;
            bool invertible = false;
            const QTransform back = s.use->place.inverted(&invertible);
            // Lines in a copy that was stretched a long way can reach a little past its box.
            const double spill = box.width() + box.height();
            if (!found || !invertible || level > Document::MaxSymbolDepth
                || !box.adjusted(-spill, -spill, spill, spill).intersects(visible))
                continue;
            painter.save();
            painter.setTransform(s.use->place, true);
            const double scale = std::sqrt(std::abs(s.use->place.determinant()));
            paintLevel(painter, found->shapes, back.mapRect(visible), symbols, tint,
                       scale > 0 ? minWidth / scale : minWidth, level + 1, budget);
            painter.restore();
            continue;
        }
        if (!box.intersects(visible))
            continue;
        // A picture shown smaller than it is looks ragged unless it is smoothed.
        if (s.brush.style() == Qt::TexturePattern && std::abs(s.brush.transform().determinant()) < 0.999)
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
        if (s.fill)
            painter.fillPath(s.path, !tint.isValid() && s.brush.style() != Qt::NoBrush
                                         ? s.brush : QBrush(tint.isValid() ? tint : s.color));
        else
            painter.strokePath(s.path, linePen(s, tint, minWidth));
    }
}

void paintShapes(QPainter &painter, const Frame &frame, const QRectF &visible, const QVector<Symbol> &symbols,
                 const QColor &tint, double minWidth, int budget)
{
    paintLevel(painter, frame, visible, symbols, tint, minWidth, 0, &budget);
}

QImage renderFrame(const Document &doc, int frame, QSize pixels, bool transparentBackground, int tick)
{
    QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
    image.fill(transparentBackground ? QColor(Qt::transparent) : QColor(doc.background.rgb()));
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(pixels.width() / doc.page.width(), pixels.height() / doc.page.height());
    Frame shapes;
    for (int l = 0; l < doc.layerCount(); ++l)
        if (doc.layers()[l].visible)
            shapes += drawingAt(doc, l, frame, tick);
    paintShapes(p, shapes, QRectF(QPointF(0, 0), doc.page), doc.symbols());
    return image;
}

QSize exportSize(const Document &doc, int percent)
{
    return QSize(std::max(1, qRound(doc.page.width() * percent / 100.0)),
                 std::max(1, qRound(doc.page.height() * percent / 100.0)));
}

QString sizeProblem(QSize pixels)
{
    if (pixels.width() <= MaxExportSide && pixels.height() <= MaxExportSide)
        return QString();
    return QString("That would be %1 x %2 pixels, which is too big to make safely. The limit is %3 pixels a side, "
                   "so please pick a smaller size.")
        .arg(pixels.width()).arg(pixels.height()).arg(MaxExportSide);
}

QString sequenceName(const QString &path, int frame)
{
    const QFileInfo info(path);
    return QString("%1/%2-%3.png").arg(info.path(), info.completeBaseName()).arg(frame + 1, 4, 10, QChar('0'));
}

// Writes through a temporary file, so a failed save never damages a picture that was already there.
static bool savePng(const QImage &image, const QString &path, QString *error)
{
    QSaveFile file(path);
    if (file.open(QIODevice::WriteOnly) && image.save(&file, "PNG") && file.commit())
        return true;
    *error = QString("Couldn't save %1. Check that the folder still exists and has room.").arg(path);
    return false;
}

bool exportPicture(const Document &doc, int frame, const QString &path, const ExportOptions &options, QString *error)
{
    const QSize size = exportSize(doc, options.percent);
    *error = sizeProblem(size);
    return error->isEmpty() && savePng(renderFrame(doc, frame, size, options.transparent), path, error);
}

bool exportPictures(const Document &doc, const QString &path, const ExportOptions &options, QString *error,
                    const ExportProgress &progress)
{
    const QSize size = exportSize(doc, options.percent);
    *error = sizeProblem(size);
    if (!error->isEmpty())
        return false;
    const QVector<Moment> all = moments(doc);
    for (int i = 0; i < all.size(); ++i) {
        if (progress && !progress(i, all.size()))
            return false;
        if (!savePng(renderFrame(doc, all[i].frame, size, options.transparent, all[i].tick), sequenceName(path, i), error))
            return false;
    }
    return true;
}

QSize sheetGrid(const Document &doc)
{
    // As near to square as the frames allow, which keeps both sides well inside the size limit.
    const int count = moments(doc).size();
    const int across = int(std::ceil(std::sqrt(double(count))));
    return QSize(across, (count + across - 1) / across);
}

QSize sheetSize(const Document &doc, int percent)
{
    const QSize cell = exportSize(doc, percent), grid = sheetGrid(doc);
    return QSize(cell.width() * grid.width(), cell.height() * grid.height());
}

bool exportSheet(const Document &doc, const QString &path, const ExportOptions &options, QString *error,
                 const ExportProgress &progress)
{
    const QSize cell = exportSize(doc, options.percent), size = sheetSize(doc, options.percent);
    *error = sizeProblem(size);
    if (!error->isEmpty())
        return false;
    QImage sheet(size, QImage::Format_ARGB32_Premultiplied);
    sheet.fill(options.transparent ? QColor(Qt::transparent) : QColor(doc.background.rgb()));   // also any unused places
    QPainter p(&sheet);
    const int across = sheetGrid(doc).width();
    const QVector<Moment> all = moments(doc);
    for (int i = 0; i < all.size(); ++i) {
        if (progress && !progress(i, all.size()))
            return false;
        p.drawImage(i % across * cell.width(), i / across * cell.height(),
                    renderFrame(doc, all[i].frame, cell, options.transparent, all[i].tick));
    }
    p.end();
    return savePng(sheet, path, error);
}
