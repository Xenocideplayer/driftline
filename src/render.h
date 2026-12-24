// Turns frames of the drawing into pictures, and saves them as PNG files. The other exporters build on this.
#pragma once
#include "document.h"

#include <QImage>
#include <QPen>
#include <functional>

struct ExportOptions {
    int percent = 100;          // the picture's size compared with the page
    bool transparent = false;   // leave the page colour out, so whatever is behind shows through
    bool dither = false;        // GIF only: mix neighbouring pixels to imitate colours a GIF has no room for
};

// Told how far a long export has got; answering false stops it (the unfinished file is thrown away).
using ExportProgress = std::function<bool(int done, int total)>;

constexpr int MaxExportSide = 8000;   // pixels; bigger pictures need more memory than most computers have spare

// The pen a line is drawn with: its thickness, ends, corners and colour (or gradient or picture).
// A valid `tint` replaces the colour; the line is never thinner than minWidth.
QPen linePen(const Stroke &line, const QColor &tint = QColor(), double minWidth = 0);

// Draws shapes and placed symbols, bottom first, skipping what is outside `visible`.
// `budget` limits the work spent inside symbols, which within symbols multiply quickly.
void paintShapes(QPainter &painter, const Frame &frame, const QRectF &visible, const QVector<Symbol> &symbols,
                 const QColor &tint = QColor(), double minWidth = 0, int budget = 200000);

// All visible layers of one frame, antialiased, drawn the same way the page shows them. `tick` is how far into
// a gliding frame the picture is taken.
QImage renderFrame(const Document &doc, int frame, QSize pixels, bool transparentBackground, int tick = 0);

QSize exportSize(const Document &doc, int percent);
QString sizeProblem(QSize pixels);   // empty when the size is fine, otherwise why not, in plain words

// Every export function returns false with *error set when it fails, and false with *error empty when stopped.
bool exportPicture(const Document &doc, int frame, const QString &path, const ExportOptions &options, QString *error);
// One PNG per frame (and per in-between picture) next to `path`: drawing.png becomes drawing-0001.png, drawing-0002.png ...
// Stopping it keeps the pictures that were already saved.
bool exportPictures(const Document &doc, const QString &path, const ExportOptions &options, QString *error,
                    const ExportProgress &progress = {});
QString sequenceName(const QString &path, int frame);   // the file exportPictures writes for a frame (from 0)
// Every frame on one picture, side by side in rows that read like a page: what games call a sprite sheet.
bool exportSheet(const Document &doc, const QString &path, const ExportOptions &options, QString *error,
                 const ExportProgress &progress = {});
QSize sheetGrid(const Document &doc);                   // how many frames across and down
QSize sheetSize(const Document &doc, int percent);      // the whole sheet, in pixels
