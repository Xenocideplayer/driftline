// MP4 (decoded back with Media Foundation), the ffmpeg command, smoother GIF colours and animated SVG.
#include "harness.h"

#include "aviwriter.h"
#include "exportdialog.h"
#include "gifwriter.h"
#include "svgwriter.h"
#include "videowriter.h"
#include "tween.h"

#include <QCheckBox>
#include <QImageReader>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QXmlStreamReader>
#include <QtEndian>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#endif

namespace {

const QColor Red(220, 40, 40), Green(30, 160, 70), Blue(40, 80, 210), Cream(250, 244, 230);

Stroke box(const QRectF &area, const QColor &color)
{
    Stroke s;
    s.path.addRect(area);
    s.fill = true;
    s.color = color;
    return s;
}

// Three frames on a cream page, the middle one held for three ticks, 10 ticks a second.
void fillSample(Document *doc)
{
    doc->setPage({400, 300}, Cream);
    doc->strokes() = {box({20, 20, 100, 100}, Red), box({200, 50, 80, 80}, Green)};
    doc->addFrame(false);
    doc->strokes() = {box({20, 20, 100, 100}, Red), box({220, 180, 80, 80}, Blue)};
    doc->addFrame(false);
    doc->strokes() = {box({20, 20, 100, 100}, Red)};
    doc->setHold(1, 3);
    doc->setFps(10);
}

#ifdef Q_OS_WIN   // only the tests that read an MP4 back use it
bool closeTo(const QColor &a, const QColor &b, int slack)
{
    return std::abs(a.red() - b.red()) <= slack && std::abs(a.green() - b.green()) <= slack
           && std::abs(a.blue() - b.blue()) <= slack;
}
#endif

// A WAV file holding a steady tone.
QByteArray tone(double seconds)
{
    const int rate = 22050, samples = int(seconds * rate);
    QByteArray wav("RIFF");
    const auto put32 = [&wav](quint32 v) { v = qToLittleEndian(v); wav.append(reinterpret_cast<char *>(&v), 4); };
    const auto put16 = [&wav](quint16 v) { v = qToLittleEndian(v); wav.append(reinterpret_cast<char *>(&v), 2); };
    put32(36 + samples * 2);
    wav.append("WAVEfmt ");
    put32(16);
    put16(1);
    put16(1);
    put32(rate);
    put32(rate * 2);
    put16(2);
    put16(16);
    wav.append("data");
    put32(samples * 2);
    for (int i = 0; i < samples; ++i)
        put16(quint16(qint16(12000 * std::sin(i * 2 * M_PI * 440 / rate))));
    return wav;
}

#ifdef Q_OS_WIN
using Microsoft::WRL::ComPtr;

struct Movie {
    QVector<QImage> pictures;
    QVector<double> times;            // when each picture appears, in seconds
    bool hasSound = false;
    QVector<qint16> sound;            // 48 kHz, left and right taking turns
    // How loud the sound is between two moments: the average size of its samples.
    double loudness(double from, double to) const
    {
        double sum = 0;
        int count = 0;
        for (int i = int(from * 48000) * 2; i < std::min<int>(int(to * 48000) * 2, sound.size()); ++i, ++count)
            sum += std::abs(sound[i]);
        return count ? sum / count : 0;
    }
};

// Decodes a video file back with Media Foundation: every picture, and the sound if it has any.
bool readMovie(const QString &path, Movie *movie)
{
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(MFStartup(MF_VERSION)))
        return false;
    const std::wstring name = QDir::toNativeSeparators(path).toStdWString();
    bool ok = false;
    do {
        ComPtr<IMFAttributes> settings;
        MFCreateAttributes(&settings, 1);
        settings->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
        ComPtr<IMFSourceReader> reader;
        if (FAILED(MFCreateSourceReaderFromURL(name.c_str(), settings.Get(), &reader)))
            break;
        const DWORD video = DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
        const DWORD audio = DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
        ComPtr<IMFMediaType> rgb;
        MFCreateMediaType(&rgb);
        rgb->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        rgb->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        if (FAILED(reader->SetCurrentMediaType(video, nullptr, rgb.Get())))
            break;
        ComPtr<IMFMediaType> native;
        if (FAILED(reader->GetNativeMediaType(video, 0, &native)))
            break;
        UINT32 width = 0, height = 0;
        MFGetAttributeSize(native.Get(), MF_MT_FRAME_SIZE, &width, &height);
        bool bad = false;
        for (;;) {
            DWORD flags = 0;
            LONGLONG time = 0;
            ComPtr<IMFSample> sample;
            if (FAILED(reader->ReadSample(video, 0, nullptr, &flags, &time, &sample))) {
                bad = true;
                break;
            }
            if (sample) {
                ComPtr<IMFMediaType> now;
                reader->GetCurrentMediaType(video, &now);
                UINT32 fullWidth = 0, fullHeight = 0;     // may be padded past the picture's own size
                MFGetAttributeSize(now.Get(), MF_MT_FRAME_SIZE, &fullWidth, &fullHeight);
                const int stride = int(MFGetAttributeUINT32(now.Get(), MF_MT_DEFAULT_STRIDE, fullWidth * 4));
                ComPtr<IMFMediaBuffer> buffer;
                BYTE *bytes = nullptr;
                DWORD length = 0;
                if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) || FAILED(buffer->Lock(&bytes, nullptr, &length))) {
                    bad = true;
                    break;
                }
                QImage image(int(width), int(height), QImage::Format_RGB32);
                for (int y = 0; y < int(height); ++y) {
                    const int row = stride < 0 ? int(fullHeight) - 1 - y : y;
                    memcpy(image.scanLine(y), bytes + row * std::abs(stride), width * 4);
                }
                buffer->Unlock();
                movie->pictures.append(image);
                movie->times.append(time / 1e7);
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
                break;
        }
        if (bad)
            break;
        ComPtr<IMFMediaType> pcm;
        MFCreateMediaType(&pcm);
        pcm->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        pcm->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        pcm->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        movie->hasSound = SUCCEEDED(reader->SetCurrentMediaType(audio, nullptr, pcm.Get()));
        while (movie->hasSound) {
            DWORD flags = 0;
            ComPtr<IMFSample> sample;
            if (FAILED(reader->ReadSample(audio, 0, nullptr, &flags, nullptr, &sample)))
                break;
            if (sample) {
                ComPtr<IMFMediaBuffer> buffer;
                BYTE *bytes = nullptr;
                DWORD length = 0;
                sample->ConvertToContiguousBuffer(&buffer);
                buffer->Lock(&bytes, nullptr, &length);
                const int had = movie->sound.size();
                movie->sound.resize(had + int(length / 2));
                memcpy(movie->sound.data() + had, bytes, length / 2 * 2);
                buffer->Unlock();
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
                break;
        }
        ok = true;
    } while (false);
    MFShutdown();
    return ok;
}
#endif

void keep(const QString &path)
{
    const QString shots = qEnvironmentVariable("DRIFTLINE_SHOTS");
    if (shots.isEmpty())
        return;
    const QString copy = shots + "/export-" + QFileInfo(path).fileName();
    QFile::remove(copy);
    QFile::copy(path, copy);
}

// How far the picture is from the truth when both are blurred, as the eye does from a little way off.
double blurredError(const QImage &picture, const QImage &truth)
{
    double total = 0;
    int blocks = 0;
    for (int y = 0; y + 8 <= truth.height(); y += 8) {
        for (int x = 0; x + 8 <= truth.width(); x += 8, ++blocks) {
            int r = 0, g = 0, b = 0;
            for (int j = 0; j < 8; ++j) {
                for (int i = 0; i < 8; ++i) {
                    const QRgb p = picture.pixel(x + i, y + j), t = truth.pixel(x + i, y + j);
                    r += qRed(p) - qRed(t);
                    g += qGreen(p) - qGreen(t);
                    b += qBlue(p) - qBlue(t);
                }
            }
            total += (std::abs(r) + std::abs(g) + std::abs(b)) / 64.0;
        }
    }
    return total / blocks;
}

} // namespace

class VideoTests : public QObject {
    Q_OBJECT
private slots:
    void mp4DecodesBackWithItsPictures()
    {
#ifndef Q_OS_WIN
        QSKIP("MP4 without ffmpeg is a Windows feature");
#else
        Document doc;
        fillSample(&doc);
        QTemporaryDir dir;
        const QString path = dir.filePath("out.mp4");
        QString error;
        QVector<int> steps;
        QVERIFY2(exportAs(ExportKind::Mp4, doc, 0, path, {}, &error,
                          [&steps](int done, int) { steps.append(done); return true; }),
                 qPrintable(error));
        QCOMPARE(steps, (QVector<int>{0, 1, 2}));
        QCOMPARE(QDir(dir.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot), QStringList{"out.mp4"});
        keep(path);

        Movie movie;
        QVERIFY(readMovie(path, &movie));
        QCOMPARE(movie.pictures.size(), 5);                 // 1 + 3 + 1 ticks
        QVERIFY(!movie.hasSound);
        for (int i = 0; i < 5; ++i)
            QVERIFY2(std::abs(movie.times[i] - movie.times[0] - i * 0.1) < 0.002, qPrintable(QString::number(i)));
        const QImage &first = movie.pictures[0];
        QCOMPARE(first.size(), QSize(400, 300));
        // The right way up, with the right colours.
        QVERIFY2(closeTo(first.pixelColor(70, 70), Red, 16), qPrintable(first.pixelColor(70, 70).name()));
        QVERIFY2(closeTo(first.pixelColor(240, 90), Green, 16), qPrintable(first.pixelColor(240, 90).name()));
        QVERIFY2(closeTo(first.pixelColor(380, 280), Cream, 8), qPrintable(first.pixelColor(380, 280).name()));
        for (int i = 1; i <= 3; ++i)
            QVERIFY(closeTo(movie.pictures[i].pixelColor(260, 220), Blue, 16));
        QVERIFY(closeTo(movie.pictures[4].pixelColor(260, 220), Cream, 8));
#endif
    }

    void mp4CarriesTheSoundFromItsFrame()
    {
#ifndef Q_OS_WIN
        QSKIP("MP4 without ffmpeg is a Windows feature");
#else
        Document doc;
        doc.setPage({320, 240}, Cream);
        doc.setFps(10);
        for (int f = 1; f < 20; ++f)
            doc.addFrame(false);
        QVERIFY(doc.addSound({"beep", tone(0.5), 10, 1.0}));      // from the 1 second mark
        QVERIFY(doc.addSound({"silent", tone(2.0), 0, 0.0}));
        QTemporaryDir dir;
        const QString path = dir.filePath("sound.mp4");
        QString error;
        QVERIFY2(exportMovie(doc, VideoFormat::Mp4, path, {}, &error), qPrintable(error));
        keep(path);
        Movie movie;
        QVERIFY(readMovie(path, &movie));
        QCOMPARE(movie.pictures.size(), 20);
        QVERIFY(movie.hasSound);
        const double length = movie.sound.size() / 2 / 48000.0;
        QVERIFY2(length > 1.9 && length < 2.15, qPrintable(QString::number(length)));
        QVERIFY2(movie.loudness(0.1, 0.9) < 100, qPrintable(QString::number(movie.loudness(0.1, 0.9))));
        QVERIFY2(movie.loudness(1.1, 1.4) > 5000, qPrintable(QString::number(movie.loudness(1.1, 1.4))));
        QVERIFY(movie.loudness(1.65, 1.9) < 100);

        // Half as loud.
        SoundClip quieter = doc.sounds()[0];
        quieter.volume = 0.5;
        QVERIFY(doc.setSound(0, quieter));
        QVERIFY2(exportMovie(doc, VideoFormat::Mp4, path, {}, &error), qPrintable(error));
        Movie half;
        QVERIFY(readMovie(path, &half));
        const double ratio = half.loudness(1.1, 1.4) / movie.loudness(1.1, 1.4);
        QVERIFY2(ratio > 0.42 && ratio < 0.58, qPrintable(QString::number(ratio)));
#endif
    }

    void mp4OfAnOddOrExtremeSize()
    {
#ifndef Q_OS_WIN
        QSKIP("MP4 without ffmpeg is a Windows feature");
#else
        QTemporaryDir dir;
        QString error;
        for (const QSize &page : {QSize(401, 299), QSize(64, 64), QSize(4096, 2304), QSize(2304, 4096)}) {
            Document doc;
            doc.setPage(page, Cream);
            doc.strokes() = {box({0, 0, page.width() / 2.0, page.height() / 2.0}, Red)};
            const QString path = dir.filePath("size.mp4");
            QVERIFY2(exportMovie(doc, VideoFormat::Mp4, path, {}, &error),
                     qPrintable(QString("%1 x %2: %3").arg(page.width()).arg(page.height()).arg(error)));
            Movie movie;
            QVERIFY(readMovie(path, &movie));
            QCOMPARE(movie.pictures.size(), 1);
            QCOMPARE(movie.pictures[0].size(), videoSize(doc, 100));
            QVERIFY(closeTo(movie.pictures[0].pixelColor(page.width() / 4, page.height() / 4), Red, 16));
        }
        QVERIFY(movieSizeProblem(VideoFormat::Mp4, {5000, 300}).contains("too big"));
        QVERIFY(movieSizeProblem(VideoFormat::Mp4, {40, 40}).contains("too small"));
#endif
    }

    // Windows used to report "nothing to save" for about one in fifteen videos of a single picture.
    void mp4OfASinglePictureAlwaysWorks()
    {
#ifndef Q_OS_WIN
        QSKIP("MP4 without ffmpeg is a Windows feature");
#else
        Document doc;
        doc.setPage({400, 300}, Cream);
        doc.strokes() = {box({20, 20, 100, 100}, Red)};
        QTemporaryDir dir;
        QString error;
        for (int i = 0; i < 60; ++i)
            QVERIFY2(exportMovie(doc, VideoFormat::Mp4, dir.filePath("one.mp4"), {}, &error),
                     qPrintable(QString("try %1: %2").arg(i).arg(error)));
#endif
    }

    void soundsGoIntoFoldersWithAwkwardNames()
    {
        if (!canMakeVideo(VideoFormat::Mp4))
            QSKIP("no MP4 maker here");
        Document doc;
        fillSample(&doc);
        QVERIFY(doc.addSound({"beep #1 100%.wav", tone(0.3), 0, 1.0}));
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkdir("art #2 100% %41"));
        QString error;
        QVERIFY2(exportMovie(doc, VideoFormat::Mp4, dir.filePath("art #2 100% %41/a #%.mp4"), {}, &error),
                 qPrintable(error));
    }

    void cancelWorksDuringALongHeldFrame()
    {
        Document doc;
        doc.setPage({64, 64}, Cream);
        doc.setHold(0, 100);
        QTemporaryDir dir;
        QString error;
        QVector<VideoFormat> formats;
        if (canMakeVideo(VideoFormat::Mp4))
            formats << VideoFormat::Mp4;
        for (VideoFormat format : std::as_const(formats)) {
            int asked = 0;
            QVERIFY(!exportMovie(doc, format, dir.filePath("v.mp4"), {}, &error, [&](int, int) { return ++asked < 3; }));
            QVERIFY(error.isEmpty());
            QCOMPARE(asked, 3);
        }
        int asked = 0;
        QVERIFY(!exportVideo(doc, dir.filePath("v.avi"), {}, &error, [&](int, int) { return ++asked < 3; }));
        QCOMPARE(asked, 3);
        QVERIFY(QDir(dir.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty());
    }

    void animatedSvgStoresAPictureFillOnce()
    {
        QImage noise(64, 64, QImage::Format_ARGB32);
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x)
                noise.setPixel(x, y, qRgb(x * 37 % 256, y * 91 % 256, (x * y) % 256));
        Document doc;
        doc.setPage({400, 300}, Cream);
        Stroke s = box({20, 20, 100, 100}, Red);
        s.brush = QBrush(noise);
        doc.strokes() = {s};
        doc.addFrame(true);
        doc.strokes() = {transformed(s, QTransform::fromTranslate(200, 0))};
        doc.setCurrent(0);
        doc.setHold(0, 20);
        doc.setTween(0, 0, true);
        const QByteArray svg = svgOfAnimation(doc, true);
        QCOMPARE(svg.count("data:image/png"), 1);
        QVERIFY(svg.count("<pattern") > 10);
        QVERIFY(svg.contains("href=\"#image1\""));
        QVERIFY(svg.contains("id=\"image1\""));
        QXmlStreamReader xml(svg);
        while (!xml.atEnd())
            xml.readNext();
        QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
    }

    void aSoundNameCannotChooseAPlaylistEnding()
    {
        const QStringList args = ffmpegArguments(VideoFormat::WebM, {64, 64}, 10, {{"s.wav", 0, 1}}, 1, "out.webm");
        const int at = args.indexOf("s.wav");
        QCOMPARE(args.mid(at - 3, 3), QStringList({"-protocol_whitelist", "file", "-i"}));
    }

    void stoppingOrFailingKeepsTheOldMp4()
    {
        if (!canMakeVideo(VideoFormat::Mp4))
            QSKIP("no MP4 maker here");
        Document doc;
        fillSample(&doc);
        QTemporaryDir dir;
        const QString path = dir.filePath("old.mp4");
        QFile old(path);
        QVERIFY(old.open(QIODevice::WriteOnly));
        old.write("precious");
        old.close();
        QString error = "x";
        QVERIFY(!exportMovie(doc, VideoFormat::Mp4, path, {}, &error, [](int done, int total) { return done < total - 1; }));
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY(doc.addSound({"broken", "this is not a sound", 0, 1.0}));
        QVERIFY(!exportMovie(doc, VideoFormat::Mp4, path, {}, &error));
        QVERIFY2(error.contains("sound"), qPrintable(error));
        QVERIFY(old.open(QIODevice::ReadOnly));
        QCOMPARE(old.readAll(), QByteArray("precious"));
        old.close();
        QCOMPARE(QDir(dir.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot), QStringList{"old.mp4"});

        QVERIFY(!exportMovie(doc, VideoFormat::Mp4, dir.filePath("no/such/folder/out.mp4"), {}, &error));
        QVERIFY2(error.startsWith("Couldn't save"), qPrintable(error));
    }

    void ffmpegIsAskedForTheRightThings()
    {
        const QVector<SoundInput> sounds{{"a.wav", 1.5, 0.5}, {"b.mp3", 0, 1}};
        QStringList args = ffmpegArguments(VideoFormat::WebM, {400, 300}, 12, sounds, 2.5, "out.webm");
        const QString all = args.join(' ');
        QVERIFY2(all.contains("-f rawvideo -pix_fmt bgra -s 400x300 -r 12 -i pipe:0 -protocol_whitelist file -i a.wav -protocol_whitelist file -i b.mp3"), qPrintable(all));
        QVERIFY2(all.contains("[1:a]aresample=48000,aformat=channel_layouts=stereo,volume=0.5,adelay=1500|1500[s0];"),
                 qPrintable(all));
        QVERIFY(all.contains("[s0][s1]amix=inputs=2:duration=longest:normalize=0,apad[sound]"));
        QVERIFY(all.contains("libvpx-vp9") && all.contains("libopus"));
        QVERIFY(all.endsWith("-t 2.500 out.webm"));

        args = ffmpegArguments(VideoFormat::Mp4, {400, 300}, 12, {}, 1, "out.mp4");
        QVERIFY(args.contains("libx264") && !args.contains("-filter_complex") && !args.contains("aac"));
    }

    void aProgramThatWontStartIsExplained()
    {
        Document doc;
        QTemporaryDir dir;
        QString error;
        QVERIFY(!exportWithFfmpeg(dir.filePath("no-ffmpeg-here"), doc, VideoFormat::WebM, dir.filePath("a.webm"), {},
                                  &error));
        QVERIFY2(error.contains("ffmpeg"), qPrintable(error));
        QVERIFY(QDir(dir.path()).isEmpty());
        if (ffmpegProgram().isEmpty()) {
            QVERIFY(!canMakeVideo(VideoFormat::WebM));
            QVERIFY(!exportAs(ExportKind::WebM, doc, 0, dir.filePath("a.webm"), {}, &error));
            QVERIFY(error.contains("ffmpeg"));
        }
    }

    // Runs only where ffmpeg is installed.
    void ffmpegMakesVideos()
    {
        if (ffmpegProgram().isEmpty())
            QSKIP("ffmpeg is not installed");
        Document doc;
        fillSample(&doc);
        QVERIFY(doc.addSound({"beep", tone(0.3), 1, 0.8}));
        QTemporaryDir dir;
        for (VideoFormat format : {VideoFormat::Mp4, VideoFormat::WebM}) {
            const QString path = dir.filePath(format == VideoFormat::Mp4 ? "a.mp4" : "a.webm");
            QString error;
            QVERIFY2(exportWithFfmpeg(ffmpegProgram(), doc, format, path, {}, &error), qPrintable(error));
            QVERIFY(QFileInfo(path).size() > 500);
        }
    }

    void ditheringLeavesPaletteColoursAlone()
    {
        const QVector<QRgb> palette{qRgb(0, 0, 0), qRgb(255, 255, 255), qRgb(220, 40, 40)};
        QImage image(64, 16, QImage::Format_ARGB32);
        image.fill(qRgb(220, 40, 40));
        QCOMPARE(ColorMatcher(palette, -1, true).match(image), QByteArray(64 * 16, 2));

        image.fill(qRgb(128, 128, 128));                    // half way: about as many black as white
        const QByteArray mixed = ColorMatcher(palette, -1, true).match(image);
        const int white = mixed.count(char(1)), black = mixed.count(char(0));
        QVERIFY2(white > 400 && black > 400, qPrintable(QString("%1 %2").arg(white).arg(black)));
        const QByteArray plain = ColorMatcher(palette, -1).match(image);
        QCOMPARE(plain.count(plain[0]), plain.size());
    }

    void ditheringSmoothsAColourfulGif()
    {
        // Far more shades than 256, changing in two directions.
        QImage photo(320, 240, QImage::Format_ARGB32);
        for (int y = 0; y < photo.height(); ++y)
            for (int x = 0; x < photo.width(); ++x)
                photo.setPixel(x, y, qRgb(x * 255 / 319, y * 255 / 239, (x + y) * 255 / 558));
        Document doc;
        doc.setPage({320, 240}, Cream);
        Stroke s = box({0, 0, 320, 240}, Qt::black);
        s.brush = QBrush(photo);
        doc.strokes() = {s};
        doc.addFrame(true);
        QTemporaryDir dir;
        QString error;
        ExportOptions smooth;
        smooth.dither = true;
        QVERIFY2(exportGif(doc, dir.filePath("plain.gif"), {}, &error), qPrintable(error));
        QVERIFY2(exportGif(doc, dir.filePath("smooth.gif"), smooth, &error), qPrintable(error));
        keep(dir.filePath("plain.gif"));
        keep(dir.filePath("smooth.gif"));
        const QImage truth = renderFrame(doc, 0, {320, 240}, false);
        const QImage plain = QImageReader(dir.filePath("plain.gif")).read().convertToFormat(QImage::Format_ARGB32);
        QImageReader reader(dir.filePath("smooth.gif"));
        const QImage first = reader.read().convertToFormat(QImage::Format_ARGB32);
        const QImage second = reader.read().convertToFormat(QImage::Format_ARGB32);
        const double before = blurredError(plain, truth), after = blurredError(first, truth);
        qInfo("blurred colour error: %.2f plain, %.2f dithered", before, after);
        QVERIFY(after < before * 0.6);
        QCOMPARE(second, first);                            // nothing moved, so nothing shimmers
    }

    void animatedSvgShowsEachFrameInTurn()
    {
        Document doc;
        fillSample(&doc);
        doc.addLayer("Backdrop");
        doc.moveLayer(1, 0);
        doc.setCurrentLayer(0);
        doc.strokes() = {box({0, 250, 400, 50}, Green)};
        doc.setLayerStill(0, true);
        QTemporaryDir dir;
        QString error;
        const QString path = dir.filePath("anim.svg");
        QVERIFY2(exportAs(ExportKind::AnimatedSvg, doc, 0, path, {}, &error), qPrintable(error));
        keep(path);
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray svg = file.readAll();
        QCOMPARE(svg, svgOfAnimation(doc, true));

        QXmlStreamReader xml(svg);
        QVector<QXmlStreamAttributes> animations;
        int paths = 0, hidden = 0;
        while (!xml.atEnd()) {
            if (xml.readNext() != QXmlStreamReader::StartElement)
                continue;
            if (xml.name() == QString("animate"))
                animations.append(xml.attributes());
            if (xml.name() == QString("path"))
                ++paths;
            if (xml.attributes().value("display") == QString("none"))
                ++hidden;
        }
        QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
        QCOMPARE(paths, 1 + 2 + 2 + 1);                     // the still layer is written once
        QCOMPARE(animations.size(), 3);
        QCOMPARE(hidden, 2);
        QCOMPARE(animations[0].value("values").toString(), QString("inline;none"));
        QCOMPARE(animations[0].value("keyTimes").toString(), QString("0;0.2"));
        QCOMPARE(animations[1].value("values").toString(), QString("none;inline;none"));
        QCOMPARE(animations[1].value("keyTimes").toString(), QString("0;0.2;0.8"));
        QCOMPARE(animations[2].value("values").toString(), QString("none;inline"));
        QCOMPARE(animations[2].value("keyTimes").toString(), QString("0;0.8"));
        QCOMPARE(animations[0].value("dur").toString(), QString("0.5s"));
        QCOMPARE(animations[0].value("calcMode").toString(), QString("discrete"));
        QCOMPARE(animations[0].value("repeatCount").toString(), QString("indefinite"));

        // Stopping writes nothing; a single frame needs no animation at all.
        QVERIFY(!exportAs(ExportKind::AnimatedSvg, doc, 0, dir.filePath("stop.svg"), {}, &error,
                          [](int, int) { return false; }));
        QVERIFY(error.isEmpty() && !QFile::exists(dir.filePath("stop.svg")));
        Document one;
        one.strokes() = {box({0, 0, 10, 10}, Red)};
        QVERIFY(!svgOfAnimation(one, false).contains("<animate"));
    }
};
DRIFT_TEST(VideoTests)

class VideoGlideTests : public QObject {
    Q_OBJECT
private slots:
    void glidesAreInTheAnimatedSvgAndTheMp4()
    {
        Document doc;
        doc.strokes() = {box({0, 100, 80, 80}, Red)};
        doc.addFrame(true);
        doc.strokes() = {box({300, 100, 80, 80}, Red)};
        doc.setHold(0, 6);
        doc.setTween(0, 0, true);
        QCOMPARE(moments(doc).size(), 7);
        // Six in-between pictures and the one it arrives at, each written and shown in turn.
        QCOMPARE(svgOfAnimation(doc, true).count("<animate"), 7);
#ifdef Q_OS_WIN
        if (!canMakeVideo(VideoFormat::Mp4))
            QSKIP("This Windows has no video maker.");
        QTemporaryDir dir;
        QString error;
        QVector<int> done;
        QVERIFY2(exportAs(ExportKind::Mp4, doc, 0, dir.filePath("glide.mp4"), {}, &error,
                          [&](int i, int) { done.append(i); return true; }),
                 qPrintable(error));
        QCOMPARE(done.size(), 7);       // one new picture for each moment, not one for each frame
#endif
    }
};
DRIFT_TEST(VideoGlideTests)

class VideoDialogTests : public GuiTest {
    Q_OBJECT
private slots:
    void theNewChoicesAreOffered()
    {
        QSettings().remove("export");
        fillSample(doc);
        ExportDialog dialog(doc, window.get());
        QCheckBox *smoother = nullptr, *clear = nullptr;
        for (QCheckBox *c : dialog.findChildren<QCheckBox *>())
            (c->text().startsWith("Smoother") ? smoother : clear) = c;
        QVERIFY(smoother && clear);
        QVERIFY(smoother->isEnabled() && smoother->isChecked());
        QVERIFY(dialog.options().dither);

        const auto choose = [&dialog](const QString &start) {
            for (QRadioButton *b : dialog.findChildren<QRadioButton *>())
                if (b->text().startsWith(start))
                    b->click();
        };
        if (canMakeVideo(VideoFormat::Mp4)) {
            choose("Video (MP4)");
            QCOMPARE(dialog.kind(), ExportKind::Mp4);
            QVERIFY(!clear->isEnabled() && !smoother->isEnabled() && !dialog.options().dither);
            QVERIFY(dialog.problem().isEmpty());
        }
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        if (!shots.isEmpty())
            dialog.grab().save(shots + "/export-video-choices.png");
        choose("The whole animation");
        QCOMPARE(dialog.kind(), ExportKind::AnimatedSvg);
        QVERIFY(clear->isEnabled());
        choose("Animated GIF");
        smoother->click();
        QVERIFY(!dialog.options().dither);
        dialog.accept();
        ExportDialog again(doc, window.get());
        QVERIFY(!again.options().dither);
        QSettings().remove("export");
    }

    void aPageTooBigForMp4IsExplained()
    {
        if (!canMakeVideo(VideoFormat::Mp4))
            QSKIP("no MP4 maker here");
        QSettings().remove("export");
        doc->setPage({5000, 600}, Qt::white);
        ExportDialog dialog(doc, window.get());
        dialog.setKind(ExportKind::Mp4);
        QVERIFY2(dialog.problem().contains("too big for an MP4"), qPrintable(dialog.problem()));
        for (QPushButton *b : dialog.findChildren<QPushButton *>())
            if (b->text().startsWith("Choose"))
                QVERIFY(!b->isEnabled());
        dialog.setKind(ExportKind::Video);
        QVERIFY(dialog.problem().isEmpty());
    }
};
DRIFT_TEST(VideoDialogTests)
#include "test_video.moc"
