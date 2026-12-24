// Video files: an AVI container (written from the RIFF/AVI format description) holding one JPEG picture per frame,
// the "Motion JPEG" kind that ordinary players and video editors open.
#pragma once
#include "render.h"

#include <QSaveFile>

class AviWriter {
public:
    bool open(const QString &path, QSize size, int fps, QString *error);
    bool addFrame(const QByteArray &jpeg, QString *error);   // false when the file would grow past what AVI allows
    bool close(QString *error);

private:
    QByteArray header() const;

    QSaveFile m_file;
    QSize m_size;
    int m_fps = 12;
    qint64 m_movieBytes = 0;    // everything in the list of frames so far
    int m_biggest = 0;          // the largest frame, which players use to size their buffers
    QByteArray m_index;         // where each frame is, written after the frames
};

QSize videoSize(const Document &doc, int percent);   // exportSize made even, as video players expect
// Every frame at the drawing's speed; a frame that is held for several ticks is repeated that many times.
bool exportVideo(const Document &doc, const QString &path, const ExportOptions &options, QString *error,
                 const ExportProgress &progress = {});
