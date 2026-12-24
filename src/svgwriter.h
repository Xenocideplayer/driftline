// SVG pictures: one frame as shapes that stay sharp at any size, for web pages and other drawing programs.
#pragma once
#include "render.h"

// The frame as SVG text: one group per visible layer, one path per shape, the page as the viewBox.
// background: start with a rectangle in the page colour (without it the picture is see-through).
QByteArray svgOfFrame(const Document &doc, int frame, bool background);
// Just these shapes, as a picture the size of `box`, for the clipboard.
QByteArray svgOfShapes(const Document &doc, const Frame &shapes, const QRectF &box);
bool exportSvg(const Document &doc, int frame, const QString &path, const ExportOptions &options, QString *error);
// The whole animation as one SVG file, which web browsers play over and over. Within each layer, frames that
// look the same are written once.
QByteArray svgOfAnimation(const Document &doc, bool background);
bool exportAnimatedSvg(const Document &doc, const QString &path, const ExportOptions &options, QString *error,
                       const ExportProgress &progress = {});
