// What goes onto and comes off the system clipboard (and is dragged onto the page): Driftline's own shapes,
// pictures and SVG for other programs, and pictures coming the other way, which become picture fills.
#pragma once
#include "document.h"

#include <QImage>

class QMimeData;

namespace clip {

extern const char ShapesType[];      // Driftline's own form, between two Driftlines
constexpr int MaxSide = 4096;        // bigger pictures are shrunk on the way in and out

// Everything the clipboard gets for these shapes of this drawing. The caller owns it.
QMimeData *pack(const Document &doc, const Frame &shapes);

// Whether this might hold pictures: a picture itself, or picture files. Cheap, for drag and drop.
bool mayHoldPictures(const QMimeData *data);

// The pictures carried, shrunk to MaxSide. `problem` is set to plain words when one could not be read.
QVector<QImage> pictures(const QMimeData *data, QString *problem);

// A box filled with the picture, centred on `centre`, at the picture's own size or shrunk to fit `room`.
Stroke pictureShape(const QImage &image, QPointF centre, QSizeF room);

} // namespace clip
