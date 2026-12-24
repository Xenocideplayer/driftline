#include "videowriter.h"

#include "aviwriter.h"    // videoSize: video players expect even sizes
#include "tween.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <algorithm>
#include <cstring>
#include <filesystem>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <codecapi.h>
#include <wrl/client.h>
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")
#endif

namespace {

QString cantSave(const QString &path)
{
    return QString("Couldn't save %1. Check that the folder still exists and has room.").arg(path);
}

// The video is made under another name in the same folder, then moved over `path` in one step, so that
// stopping or failing leaves whatever was there.
bool moveInto(const QString &from, const QString &to)
{
    std::error_code failed;
    std::filesystem::rename(std::filesystem::path(from.toStdU16String()), std::filesystem::path(to.toStdU16String()),
                            failed);
    return !failed;
}

QString workTemplate(const QString &path)
{
    return QFileInfo(path).absolutePath() + "/driftline-video-XXXXXX";
}

// The ending that matches what is in a sound's bytes, so that it can be read back from a file.
QString soundSuffix(const SoundClip &clip)
{
    const QByteArray &d = clip.data;
    if (d.startsWith("RIFF"))
        return "wav";
    if (d.startsWith("ID3"))
        return "mp3";
    if (d.startsWith("fLaC"))
        return "flac";
    if (d.startsWith("OggS"))
        return "ogg";
    if (d.mid(4, 4) == "ftyp")
        return "m4a";
    if (d.startsWith("\x30\x26\xB2\x75"))
        return "wma";
    if (d.size() > 1 && uchar(d[0]) == 0xFF && (uchar(d[1]) & 0xE0) == 0xE0)
        return (uchar(d[1]) & 0xF6) == 0xF0 ? "aac" : "mp3";
    // The name comes out of the drawing file, so only the endings of sound files are taken from it: others
    // could make ffmpeg read the bytes as a list of further files to open.
    const QString named = QFileInfo(clip.name).suffix().toLower();
    static const QStringList known{"wav", "mp3", "m4a", "aac", "ogg", "opus", "flac", "wma", "aif", "aiff"};
    return known.contains(named) ? named : QString("wav");
}

double secondsBefore(const Document &doc, int frame)
{
    int ticks = 0;
    for (int f = 0; f < std::min(frame, doc.frameCount()); ++f)
        ticks += doc.hold(f);
    return double(ticks) / doc.fps();
}

// Writes the sounds that can be heard in the video into `folder`.
bool saveSounds(const Document &doc, const QString &folder, QVector<SoundInput> *out)
{
    for (const SoundClip &clip : doc.sounds()) {
        if (clip.volume <= 0 || clip.start >= doc.frameCount())
            continue;
        const QString name = QString("%1/sound%2.%3").arg(folder).arg(out->size()).arg(soundSuffix(clip));
        QFile file(name);
        if (!file.open(QIODevice::WriteOnly) || file.write(clip.data) != clip.data.size())
            return false;
        out->append({name, secondsBefore(doc, std::max(0, clip.start)), std::min(clip.volume, 1.0)});
    }
    return true;
}

#ifdef Q_OS_WIN

using Microsoft::WRL::ComPtr;

constexpr int SoundRate = 48000;     // samples a second, for each of the two ears

// Windows "N" editions come without Media Foundation until its feature pack is added.
bool windowsMakesVideo()
{
    static const bool there = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)
                              && LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return there;
}

// Media Foundation, switched on for as long as this lives.
struct MediaSession {
    HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);   // fails harmlessly when already set up
    bool on = SUCCEEDED(MFStartup(MF_VERSION));
    ~MediaSession()
    {
        if (on)
            MFShutdown();
        if (SUCCEEDED(com))
            CoUninitialize();
    }
};

ComPtr<IMFMediaType> mediaType(const GUID &major, const GUID &subtype)
{
    ComPtr<IMFMediaType> type;
    if (SUCCEEDED(MFCreateMediaType(&type))) {
        type->SetGUID(MF_MT_MAJOR_TYPE, major);
        type->SetGUID(MF_MT_SUBTYPE, subtype);
    }
    return type;
}

ComPtr<IMFMediaType> soundType(const GUID &subtype, int bytesPerSecond)
{
    ComPtr<IMFMediaType> type = mediaType(MFMediaType_Audio, subtype);
    if (type) {
        type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, SoundRate);
        type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, bytesPerSecond);
    }
    return type;
}

ComPtr<IMFMediaType> pictureType(const GUID &subtype, QSize size, int fps)
{
    ComPtr<IMFMediaType> type = mediaType(MFMediaType_Video, subtype);
    if (type) {
        MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, size.width(), size.height());
        MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, fps, 1);
        MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    }
    return type;
}

// A whole sound file as 16-bit stereo, no longer than `most` samples per ear.
bool decodeSound(const QString &file, qint64 most, QVector<qint16> *out)
{
    ComPtr<IMFSourceReader> reader;
    const std::wstring name = QDir::toNativeSeparators(file).toStdWString();
    if (FAILED(MFCreateSourceReaderFromURL(name.c_str(), nullptr, &reader)))
        return false;
    const DWORD stream = DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    reader->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    reader->SetStreamSelection(stream, TRUE);
    const ComPtr<IMFMediaType> wanted = soundType(MFAudioFormat_PCM, SoundRate * 4);
    if (!wanted)
        return false;
    wanted->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
    if (FAILED(reader->SetCurrentMediaType(stream, nullptr, wanted.Get())))
        return false;
    while (out->size() < most * 2) {
        DWORD flags = 0;
        ComPtr<IMFSample> sample;
        if (FAILED(reader->ReadSample(stream, 0, nullptr, &flags, nullptr, &sample)))
            return false;
        if (sample) {
            ComPtr<IMFMediaBuffer> buffer;
            BYTE *bytes = nullptr;
            DWORD length = 0;
            if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) || FAILED(buffer->Lock(&bytes, nullptr, &length)))
                return false;
            const int had = out->size();
            out->resize(had + int(length / 2));
            std::memcpy(out->data() + had, bytes, length / 2 * 2);
            buffer->Unlock();
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
            break;
    }
    return true;
}

struct PlacedSound {
    qint64 at = 0;              // in samples per ear, from the start of the video
    double volume = 1;
    QVector<qint16> samples;    // left, right, left, right...
};

// All the sounds added together for samples `from` up to `to`.
QVector<qint16> mix(const QVector<PlacedSound> &sounds, qint64 from, qint64 to)
{
    QVector<qint32> sum(int(to - from) * 2, 0);
    for (const PlacedSound &s : sounds) {
        const qint64 first = std::max(from, s.at), last = std::min(to, s.at + s.samples.size() / 2);
        for (qint64 i = first; i < last; ++i)
            for (int ear = 0; ear < 2; ++ear)
                sum[int(i - from) * 2 + ear] += qRound(s.samples[int(i - s.at) * 2 + ear] * s.volume);
    }
    QVector<qint16> out(sum.size());
    for (int i = 0; i < sum.size(); ++i)
        out[i] = qint16(std::clamp(sum[i], -32768, 32767));
    return out;
}

// One piece of picture or sound, stamped with when it plays (in units of 100 nanoseconds).
ComPtr<IMFSample> timedSample(const void *data, qint64 bytes, qint64 time, qint64 duration)
{
    ComPtr<IMFMediaBuffer> buffer;
    BYTE *to = nullptr;
    if (FAILED(MFCreateMemoryBuffer(DWORD(bytes), &buffer)) || FAILED(buffer->Lock(&to, nullptr, nullptr)))
        return nullptr;
    std::memcpy(to, data, size_t(bytes));
    buffer->Unlock();
    buffer->SetCurrentLength(DWORD(bytes));
    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample)))
        return nullptr;
    sample->AddBuffer(buffer.Get());
    sample->SetSampleTime(time);
    sample->SetSampleDuration(duration);
    return sample;
}

bool writeWithWindows(const Document &doc, const QString &path, QSize size, QString *error,
                      const ExportProgress &progress, bool *nothingEncoded)
{
    QTemporaryDir work(workTemplate(path));
    if (!work.isValid() || QFileInfo(path).isDir()) {
        *error = cantSave(path);
        return false;
    }
    const QString made = work.filePath("video.mp4");
    const QString noEncoder = "Windows couldn't make this video. Try a smaller size, or export a video (AVI) instead.";
    const int fps = doc.fps();
    {
        MediaSession session;     // declared first, so it is switched off after everything that uses it
        if (!session.on) {
            *error = "Windows couldn't start its video maker. Export a video (AVI) instead.";
            return false;
        }

        const qint64 totalSamples = qint64(doc.totalTicks()) * SoundRate / fps;
        QVector<SoundInput> files;
        if (!saveSounds(doc, work.path(), &files)) {
            *error = cantSave(path);
            return false;
        }
        QVector<PlacedSound> sounds;
        for (const SoundInput &input : std::as_const(files)) {
            PlacedSound sound{qint64(input.delay * SoundRate + 0.5), input.volume, {}};
            // Samples are held in one list, which cannot pass about three hours.
            const qint64 most = std::min<qint64>(totalSamples - sound.at, 500000000);
            if (!decodeSound(input.file, most, &sound.samples)) {
                *error = "Windows couldn't read one of the sounds in this drawing, so no video was made. "
                         "Try that sound as a WAV or MP3 file.";
                return false;
            }
            sounds.append(sound);
        }

        ComPtr<IMFAttributes> settings;
        ComPtr<IMFSinkWriter> writer;
        if (FAILED(MFCreateAttributes(&settings, 1))) {
            *error = noEncoder;
            return false;
        }
        settings->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
        const std::wstring name = QDir::toNativeSeparators(made).toStdWString();
        if (FAILED(MFCreateSinkWriterFromURL(name.c_str(), nullptr, settings.Get(), &writer))) {
            *error = cantSave(path);
            return false;
        }

        DWORD pictures = 0, sound = 0;
        const ComPtr<IMFMediaType> h264 = pictureType(MFVideoFormat_H264, size, fps);
        const ComPtr<IMFMediaType> raw = pictureType(MFVideoFormat_RGB32, size, fps);
        if (!h264 || !raw) {
            *error = noEncoder;
            return false;
        }
        // Generous for drawings, whose sharp edges suffer first when the file is squeezed.
        const double rate = double(size.width()) * size.height() * fps * 0.25;
        h264->SetUINT32(MF_MT_AVG_BITRATE, UINT32(std::clamp(rate, 2e6, 60e6)));
        h264->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Main);
        raw->SetUINT32(MF_MT_DEFAULT_STRIDE, UINT32(size.width() * 4));    // top row first
        bool ok = SUCCEEDED(writer->AddStream(h264.Get(), &pictures))
                  && SUCCEEDED(writer->SetInputMediaType(pictures, raw.Get(), nullptr));
        if (ok && !sounds.isEmpty()) {
            const ComPtr<IMFMediaType> aac = soundType(MFAudioFormat_AAC, 24000);
            const ComPtr<IMFMediaType> pcm = soundType(MFAudioFormat_PCM, SoundRate * 4);
            if (pcm)
                pcm->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
            ok = aac && pcm && SUCCEEDED(writer->AddStream(aac.Get(), &sound))
                 && SUCCEEDED(writer->SetInputMediaType(sound, pcm.Get(), nullptr));
        }
        if (!ok || FAILED(writer->BeginWriting())) {
            *error = noEncoder;
            return false;
        }

        qint64 tick = 0;
        const QVector<Moment> all = moments(doc);
        for (int i = 0; i < all.size(); ++i) {
            if (progress && !progress(i, all.size()))
                return false;
            const QImage image =
                renderFrame(doc, all[i].frame, size, false, all[i].tick).convertToFormat(QImage::Format_RGB32);
            for (int repeat = 0; repeat < all[i].ticks; ++repeat, ++tick) {
                // A long-held frame takes a while too: keep Cancel working.
                if (repeat % 8 == 7 && progress && !progress(i, all.size()))
                    return false;
                const qint64 start = tick * 10000000 / fps, end = (tick + 1) * 10000000 / fps;
                const ComPtr<IMFSample> picture = timedSample(image.constBits(), image.sizeInBytes(), start, end - start);
                if (!picture || FAILED(writer->WriteSample(pictures, picture.Get()))) {
                    *error = noEncoder;
                    return false;
                }
                if (sounds.isEmpty())
                    continue;
                // The sound that plays during this picture, so that the two stay side by side in the file.
                const qint64 from = tick * SoundRate / fps, to = (tick + 1) * SoundRate / fps;
                const QVector<qint16> heard = mix(sounds, from, to);
                const ComPtr<IMFSample> piece = timedSample(heard.constData(), heard.size() * 2ll,
                                                            from * 10000000 / SoundRate,
                                                            (to - from) * 10000000 / SoundRate);
                if (!piece || FAILED(writer->WriteSample(sound, piece.Get()))) {
                    *error = noEncoder;
                    return false;
                }
            }
        }
        if (const HRESULT finished = writer->Finalize(); FAILED(finished)) {
            *nothingEncoded = finished == MF_E_SINK_NO_SAMPLES_PROCESSED;
            *error = QString("Couldn't finish saving %1. The disk may be full.").arg(path);
            return false;
        }
    }
    if (moveInto(made, path))
        return true;
    *error = cantSave(path);
    return false;
}

// Windows now and then finishes a very short video before its encoder has taken in the picture, and reports
// that there was nothing to save. It works when asked again.
bool exportWithWindows(const Document &doc, const QString &path, QSize size, QString *error,
                       const ExportProgress &progress)
{
    for (int attempt = 1;; ++attempt) {
        bool nothingEncoded = false;
        error->clear();
        const bool ok = writeWithWindows(doc, path, size, error, progress, &nothingEncoded);
        if (ok || !nothingEncoded || attempt >= 10)
            return ok;
    }
}

#endif // Q_OS_WIN

} // namespace

QString ffmpegProgram()
{
    return QStandardPaths::findExecutable("ffmpeg");
}

bool canMakeVideo(VideoFormat format)
{
#ifdef Q_OS_WIN
    if (format == VideoFormat::Mp4 && windowsMakesVideo())
        return true;
#else
    Q_UNUSED(format)
#endif
    return !ffmpegProgram().isEmpty();
}

QString movieSizeProblem(VideoFormat format, QSize pixels)
{
    const QString trouble = sizeProblem(pixels);
    if (!trouble.isEmpty() || format != VideoFormat::Mp4)
        return trouble;
    const int w = pixels.width(), h = pixels.height();
    if (w > 4096 || h > 4096 || qint64(w) * h > 4096 * 2304)
        return QString("%1 x %2 pixels is too big for an MP4 video. Pick a smaller size.").arg(w).arg(h);
    if (w < 64 || h < 64)
        return QString("%1 x %2 pixels is too small for an MP4 video. Pick a bigger size.").arg(w).arg(h);
    return QString();
}

QStringList ffmpegArguments(VideoFormat format, QSize size, int fps, const QVector<SoundInput> &sounds,
                            double seconds, const QString &out)
{
    QStringList args{"-y", "-hide_banner", "-loglevel", "error",
                     "-f", "rawvideo", "-pix_fmt", "bgra",
                     "-s", QString("%1x%2").arg(size.width()).arg(size.height()),
                     "-r", QString::number(fps), "-i", "pipe:0"};
    // A sound is only ever read from its own file, never from the internet, whatever its bytes say.
    for (const SoundInput &sound : sounds)
        args << "-protocol_whitelist" << "file" << "-i" << sound.file;
    if (!sounds.isEmpty()) {
        QString filter, together;
        for (int i = 0; i < sounds.size(); ++i) {
            const qint64 delay = qRound64(sounds[i].delay * 1000);
            filter += QString("[%1:a]aresample=48000,aformat=channel_layouts=stereo,volume=%2,adelay=%3|%3[s%4];")
                          .arg(i + 1).arg(sounds[i].volume).arg(delay).arg(i);
            together += QString("[s%1]").arg(i);
        }
        if (sounds.size() > 1)
            together += QString("amix=inputs=%1:duration=longest:normalize=0,").arg(sounds.size());
        args << "-filter_complex" << filter + together + "apad[sound]" << "-map" << "0:v" << "-map" << "[sound]";
    }
    if (format == VideoFormat::Mp4) {
        args << "-c:v" << "libx264" << "-crf" << "18" << "-movflags" << "+faststart";
        if (!sounds.isEmpty())
            args << "-c:a" << "aac" << "-b:a" << "192k";
    } else {
        args << "-c:v" << "libvpx-vp9" << "-crf" << "32" << "-b:v" << "0";
        if (!sounds.isEmpty())
            args << "-c:a" << "libopus";
    }
    // HD players assume BT.709; say so and convert that way, or flat colours shift.
    args << "-vf" << "scale=out_color_matrix=bt709:out_range=tv" << "-colorspace" << "bt709" << "-color_primaries"
         << "bt709" << "-color_trc" << "bt709" << "-color_range" << "tv";
    args << "-pix_fmt" << "yuv420p" << "-t" << QString::number(seconds, 'f', 3) << out;
    return args;
}

bool exportWithFfmpeg(const QString &program, const Document &doc, VideoFormat format, const QString &path,
                      const ExportOptions &options, QString *error, const ExportProgress &progress)
{
    const QSize size = videoSize(doc, options.percent);
    *error = movieSizeProblem(format, size);
    if (!error->isEmpty())
        return false;
    QTemporaryDir work(workTemplate(path));
    QVector<SoundInput> sounds;
    if (!work.isValid() || QFileInfo(path).isDir() || !saveSounds(doc, work.path(), &sounds)) {
        *error = cantSave(path);
        return false;
    }
    const QString made = work.filePath(format == VideoFormat::Mp4 ? "video.mp4" : "video.webm");
    const QString log = work.filePath("ffmpeg.log");

    QProcess ffmpeg;      // destroyed before `work`, and stops the program if it is still running
    ffmpeg.setStandardOutputFile(QProcess::nullDevice());
    ffmpeg.setStandardErrorFile(log);
    ffmpeg.start(program, ffmpegArguments(format, size, doc.fps(), sounds,
                                          double(doc.totalTicks()) / doc.fps(), made));
    if (!ffmpeg.waitForStarted()) {
        *error = "Couldn't start ffmpeg, the program that makes this kind of video.";
        return false;
    }
    const auto stop = [&ffmpeg] {
        ffmpeg.kill();
        ffmpeg.waitForFinished();
    };
    const auto failed = [&] {
        stop();
        QFile file(log);
        const QString said = file.open(QIODevice::ReadOnly)
                                 ? QString::fromUtf8(file.readAll()).trimmed().section('\n', -1).trimmed()
                                 : QString();
        *error = "ffmpeg couldn't make the video.";
        if (!said.isEmpty())
            *error += QString("\n\nIt said: %1").arg(said);
        return false;
    };
    const QVector<Moment> all = moments(doc);
    for (int i = 0; i < all.size(); ++i) {
        if (progress && !progress(i, all.size())) {
            stop();
            return false;
        }
        const QImage image =
            renderFrame(doc, all[i].frame, size, false, all[i].tick).convertToFormat(QImage::Format_RGB32);
        for (int repeat = 0; repeat < all[i].ticks; ++repeat) {
            if (repeat % 8 == 7 && progress && !progress(i, all.size())) {
                stop();
                return false;
            }
            if (ffmpeg.write(reinterpret_cast<const char *>(image.constBits()), image.sizeInBytes()) < 0)
                return failed();
            while (ffmpeg.bytesToWrite() > 0)
                if (!ffmpeg.waitForBytesWritten(60000))
                    return failed();
        }
    }
    ffmpeg.closeWriteChannel();
    if (!ffmpeg.waitForFinished(600000) || ffmpeg.exitStatus() != QProcess::NormalExit || ffmpeg.exitCode() != 0)
        return failed();
    if (moveInto(made, path))
        return true;
    *error = cantSave(path);
    return false;
}

bool exportMovie(const Document &doc, VideoFormat format, const QString &path, const ExportOptions &options,
                 QString *error, const ExportProgress &progress)
{
    const QSize size = videoSize(doc, options.percent);
    *error = movieSizeProblem(format, size);
    if (!error->isEmpty())
        return false;
#ifdef Q_OS_WIN
    if (format == VideoFormat::Mp4 && windowsMakesVideo())
        return exportWithWindows(doc, path, size, error, progress);
#endif
    const QString program = ffmpegProgram();
    if (program.isEmpty()) {
        *error = "Making this kind of video needs the free program ffmpeg, which wasn't found on this computer.";
        return false;
    }
    return exportWithFfmpeg(program, doc, format, path, options, error, progress);
}
