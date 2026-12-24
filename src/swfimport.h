// Reads the artwork and timeline of a .swf movie (plain, zlib-packed or LZMA-packed), written from Adobe's
// published SWF format. Needs a QGuiApplication, because text without letters of its own uses a system font.
// Shapes, gradients, pictures, text, buttons (as they look at rest), masks and shape tweens come across as
// drawings on layers. Movie clips that stand still become symbols, and sounds on the main timeline become
// sound clips. Scripts and video are not read; what was left out or only approximated is listed in the notes.
#pragma once
#include "document.h"

#include <QByteArray>
#include <QStringList>

struct SwfMovie {
    QSizeF page{800, 600};
    QColor background = Qt::white;
    int fps = 12;
    QVector<Layer> layers;   // bottom first; every layer that is not still has one drawing per entry in holds
    QVector<int> holds;      // how many ticks each frame stays up, so a long pause is one frame
    QStringList notes;       // things in the file that were not brought across
    QVector<Symbol> symbols;     // movie clips placed as copies rather than plain shapes
    QVector<SoundClip> sounds;   // MP3 or WAV files; `start` counts frames of this drawing
};

bool readSwf(const QByteArray &file, SwfMovie *movie, QString *error);
