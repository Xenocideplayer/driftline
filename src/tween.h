// Tweens: the in-between pictures Driftline draws while one frame glides into the next.
//
// A frame that glides stays up for its "Show for" ticks. At the first tick it is exactly its own drawing; each
// later tick is a little further along the way to the next frame's drawing, which appears when the ticks run out.
#pragma once
#include "document.h"

// How far along the glide is (0..1) once `progress` (0..1) of its time has passed. `ease` as in Tween.
double eased(double progress, int ease);

// The drawing part of the way from one drawing to another: t = 0 is `from`, t = 1 is `to`. Shapes are paired
// up, then moved, sized, turned, recoloured and reshaped; a shape with no partner fades out or in.
Frame between(const Frame &from, const Frame &to, double t);

// Whether this layer's drawing at `frame` glides into the next one.
bool glides(const Document &doc, int layer, int frame);
// Whether any shown layer changes while `frame` is up, so that every tick of it needs its own picture.
bool frameMoves(const Document &doc, int frame);
// What a layer shows `tick` ticks into a frame.
Frame drawingAt(const Document &doc, int layer, int frame, int tick);

// The different pictures of the animation in order: one for a frame that stands still, one for every tick of a
// frame that glides.
struct Moment {
    int frame = 0;
    int tick = 0;
    int ticks = 1;      // how long this picture stays up
};
QVector<Moment> moments(const Document &doc);
