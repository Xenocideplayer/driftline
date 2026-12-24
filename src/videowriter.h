// MP4 and WebM video. On Windows, MP4 (H.264 pictures, AAC sound) is made with Media Foundation, which is part
// of Windows. WebM, and MP4 elsewhere, are made by handing the frames to the ffmpeg program when one is installed.
#pragma once
#include "render.h"

enum class VideoFormat { Mp4, WebM };

QString ffmpegProgram();                 // where ffmpeg is on PATH, or empty when there is none
bool canMakeVideo(VideoFormat format);   // whether this computer can make this kind
// Why a video can't be this many pixels, or empty when it can. Sizes must be even (see videoSize).
QString movieSizeProblem(VideoFormat format, QSize pixels);
// Every frame at the drawing's speed, with the drawing's sounds. A file already at `path` is only replaced
// once the new video is complete.
bool exportMovie(const Document &doc, VideoFormat format, const QString &path, const ExportOptions &options,
                 QString *error, const ExportProgress &progress = {});

// ----- the ffmpeg command, separate so that it can be checked without ffmpeg -----
struct SoundInput {
    QString file;
    double delay = 0;      // seconds from the start of the video
    double volume = 1;
};
// Raw BGRA pictures arrive on standard input; the video is `seconds` long.
QStringList ffmpegArguments(VideoFormat format, QSize size, int fps, const QVector<SoundInput> &sounds,
                            double seconds, const QString &out);
// Runs `program` (ffmpeg) and writes its video to `path`. exportMovie uses this.
bool exportWithFfmpeg(const QString &program, const Document &doc, VideoFormat format, const QString &path,
                      const ExportOptions &options, QString *error, const ExportProgress &progress = {});
