// Sounds: reading files, mixing, the lane under the frames, and playing in step with the animation.
#include "harness.h"
#include "soundlane.h"

#include <QFile>
#include <QMenu>
#include <QPushButton>
#include <QSlider>
#include <QTemporaryDir>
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

// What was asked of the speaker, instead of anything being heard.
struct Heard {
    QVector<qint64> from;       // the byte each play() started at
    QByteArray track;
    int stops = 0;
    bool playing = false;
};

class FakeOutput : public sound::Output {
public:
    FakeOutput(Heard *heard, bool broken) : m_heard(heard), m_broken(broken) {}
    bool play(const QByteArray &track, qint64 from, QString *error) override
    {
        if (m_broken) {
            *error = "Sound can't be played: no speaker or headphones were found.";
            return false;
        }
        m_heard->from.append(from);
        m_heard->track = track;
        m_heard->playing = true;
        return true;
    }
    void stop() override
    {
        ++m_heard->stops;
        m_heard->playing = false;
    }

private:
    Heard *m_heard;
    bool m_broken;
};

sound::Pcm level(int rate, int channels, double seconds, qint16 value)
{
    sound::Pcm pcm{rate, channels, QByteArray()};
    pcm.samples.resize(int(rate * seconds) * channels * 2);
    for (int i = 0; i < pcm.samples.size(); i += 2)
        qToLittleEndian<qint16>(value, pcm.samples.data() + i);
    return pcm;
}

qint16 sampleAt(const QByteArray &track, double seconds, int channel = 0)
{
    const qint64 at = (qint64(seconds * sound::MixRate) * 2 + channel) * 2;
    return at + 2 <= track.size() ? qFromLittleEndian<qint16>(track.constData() + at) : qint16(0);
}

qint64 byteAt(int ms) { return qint64(ms) * sound::MixRate / 1000 * sound::MixFrameBytes; }

void writeFile(const QString &path, const QByteArray &data)
{
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(data);
}

} // namespace

class SoundTests : public GuiTest {
    Q_OBJECT

    SoundLane *lane() const { return window->findChild<SoundLane *>(); }

    Heard heard;    // a member: the window still talks to the speaker while it is closed after a test

    void listenWith(bool broken = false)
    {
        heard = Heard();
        lane()->player()->setOutput(std::make_unique<FakeOutput>(&heard, broken));
    }

    void frames(int count)
    {
        for (int i = 1; i < count; ++i)
            canvas->addFrame(false);
        canvas->goToFrame(0);
    }

    bool add(double seconds, int start = 0, qint16 value = 8000)
    {
        return doc->addSound({"beep", sound::writeWav(level(22050, 1, seconds, value)), start, 1.0});
    }

    void laneMouse(QEvent::Type type, QPoint at, Qt::MouseButton button = Qt::LeftButton)
    {
        QMouseEvent e(type, at, lane()->mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : button,
                      type == QEvent::MouseButtonRelease ? Qt::NoButton : button, Qt::NoModifier);
        QApplication::sendEvent(lane(), &e);
    }

    QMenu *clickBar(int index)
    {
        const QPoint at = lane()->barRect(index).topLeft() + QPoint(8, 8);
        laneMouse(QEvent::MouseButtonPress, at);
        laneMouse(QEvent::MouseButtonRelease, at);
        return lane()->findChild<QMenu *>("soundMenu");
    }

    static QAction *item(QMenu *menu, const QString &text)
    {
        for (QAction *a : menu->actions())
            if (a->text() == text)
                return a;
        return nullptr;
    }

private slots:
    void wavFilesOfEveryPlainKindAreRead()
    {
        // 8-bit, mono.
        QByteArray wav = sound::writeWav({8000, 1, QByteArray(4, '\0')});
        qToLittleEndian<quint16>(1, wav.data() + 32);
        qToLittleEndian<quint16>(8, wav.data() + 34);
        wav = wav.left(44) + QByteArray("\x80\xff\x00\x80", 4);
        sound::Pcm pcm;
        QVERIFY(sound::readWav(wav, &pcm));
        QCOMPARE(pcm.count(), qint64(4));
        QCOMPARE(qFromLittleEndian<qint16>(pcm.samples.constData() + 2), qint16(127 * 256));
        QCOMPARE(qFromLittleEndian<qint16>(pcm.samples.constData() + 4), qint16(-32768));

        // 32-bit floating point.
        wav = sound::writeWav({8000, 1, QByteArray(8, '\0')});
        qToLittleEndian<quint16>(3, wav.data() + 20);
        qToLittleEndian<quint16>(4, wav.data() + 32);
        qToLittleEndian<quint16>(32, wav.data() + 34);
        const float values[2] = {1.0f, -0.5f};
        memcpy(wav.data() + 44, values, 8);
        QVERIFY(sound::readWav(wav, &pcm));
        QCOMPARE(qFromLittleEndian<qint16>(pcm.samples.constData()), qint16(32767));

        // Rubbish is refused and nothing falls over.
        QVERIFY(!sound::readWav("not a sound at all", &pcm));
        const QByteArray good = sound::writeWav(level(8000, 2, 0.01, 5));
        for (int n = 0; n < 48; ++n)
            QVERIFY(!sound::readWav(good.left(n), &pcm));
    }

    void addingAFileStartsAtTheCurrentFrameAndShowsOnTheTimeline()
    {
        frames(6);
        canvas->goToFrame(2);
        QVERIFY(!lane()->isVisible());
        QVERIFY(window->findChild<QPushButton *>("addSound"));
        QTemporaryDir dir;
        writeFile(dir.filePath("drum roll.wav"), sound::writeWav(level(44100, 2, 0.25, 9000)));
        writeFile(dir.filePath("broken.wav"), "nothing here");
        QString error;
        QVERIFY(!lane()->addFile(dir.filePath("broken.wav"), &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!lane()->addFile(dir.filePath("missing.wav"), &error));
        QVERIFY(doc->sounds().isEmpty());

        QVERIFY2(lane()->addFile(dir.filePath("drum roll.wav"), &error), qPrintable(error));
        QCOMPARE(doc->sounds().size(), 1);
        QCOMPARE(doc->sounds()[0].name, QString("drum roll"));
        QCOMPARE(doc->sounds()[0].start, 2);
        QVERIFY(lane()->isVisible());
        QApplication::processEvents();

        // The bar starts under its frame and is as long as the frames it plays over (a quarter second at
        // 83 ms a frame: three frames).
        const FrameRow *row = window->findChild<FrameRow *>();
        const QRect bar = lane()->barRect(0);
        const int left = row->mapTo(window.get(), QPoint()).x() + row->frameWidth() + row->cellRect(2).left();
        QVERIFY(qAbs(lane()->mapTo(window.get(), bar.topLeft()).x() - left) <= 1);
        const int cell = row->cellRect(1).left() - row->cellRect(0).left();
        QVERIFY(qAbs(bar.width() - 3 * cell) <= 3);
        shot("sound_lane");

        canvas->undo();
        QVERIFY(doc->sounds().isEmpty());
        QVERIFY(!lane()->isVisible());
    }

    void aBarCoversTheFramesItPlaysOverHoweverLongEachIsHeld()
    {
        frames(6);
        doc->setHold(1, 3);
        QVERIFY(add(4 * 0.083, 1));             // the held frame and the one after it
        QApplication::processEvents();
        const FrameRow *row = window->findChild<FrameRow *>();
        const int cell = row->cellRect(1).left() - row->cellRect(0).left();
        QVERIFY(qAbs(lane()->barRect(0).width() - 2 * cell) <= 3);
        doc->setHold(1, 1);                     // now it runs over four frames
        QVERIFY(qAbs(lane()->barRect(0).width() - 4 * cell) <= 3);
    }

    void theMixPutsEachSoundAtItsFrameAndVolume()
    {
        frames(12);                             // 12 frames at 12 a second, 83 ms each
        doc->setHold(1, 3);
        QVERIFY(add(0.1, 2));                   // comes in after four ticks
        QVERIFY(doc->addSound({"quiet", sound::writeWav(level(8000, 2, 5.0, 4000)), 6, 0.5}));
        const QByteArray track = sound::mix(*doc);
        QCOMPARE(sampleAt(track, 0.30), qint16(0));
        QCOMPARE(sampleAt(track, 0.35), qint16(8000));
        QCOMPARE(sampleAt(track, 0.35, 1), qint16(8000));     // mono comes out of both sides
        QCOMPARE(sampleAt(track, 0.50), qint16(0));
        QCOMPARE(sampleAt(track, 0.80), qint16(2000 * 1));    // half volume
        // The long one is cut off where the animation ends (14 ticks).
        QCOMPARE(track.size(), int(byteAt(14 * 83) / 4 * 4));
    }

    void playingStartsStopsAndComesRoundWithTheAnimation()
    {
        listenWith();
        frames(4);
        QVERIFY(add(1.0));
        canvas->goToFrame(2);
        canvas->play();
        QCOMPARE(heard.from.size(), 1);
        QCOMPARE(heard.from[0], byteAt(2 * 83));             // from where the picture is
        QCOMPARE(sampleAt(heard.track, 0.1), qint16(8000));
        QTRY_VERIFY_WITH_TIMEOUT(heard.from.contains(0), 2000);   // round to the start again
        canvas->stopPlayback();
        QVERIFY(!heard.playing);
        const int plays = heard.from.size();
        canvas->goToFrame(0);
        QCOMPARE(heard.from.size(), plays);                  // nothing sounds while flipping through

        // Without looping, the sound ends with the animation.
        canvas->setLooping(false);
        canvas->play();
        QTRY_VERIFY_WITH_TIMEOUT(!canvas->isPlaying(), 2000);
        QVERIFY(!heard.playing);
    }

    void changesWhilePlayingAreHeard()
    {
        listenWith();
        frames(40);
        QVERIFY(add(3.0));
        canvas->play();
        SoundClip clip = doc->sounds()[0];
        clip.volume = 0.25;
        QVERIFY(doc->setSound(0, clip));
        QCOMPARE(heard.from.size(), 2);
        QCOMPARE(sampleAt(heard.track, 1.0), qint16(2000));
        doc->removeSound(0);
        QVERIFY(!heard.playing);
        canvas->stopPlayback();
    }

    void aComputerWithNoSpeakerGetsAPlainMessage()
    {
        listenWith(true);
        frames(3);
        QVERIFY(add(0.5));
        QSignalSpy said(canvas, &Canvas::notice);
        canvas->play();
        QVERIFY(canvas->isPlaying());                        // the pictures still play
        QTest::qWait(600);                                   // two times round
        QCOMPARE(said.size(), 1);
        QVERIFY(said[0][0].toString().contains("Sound can't be played"));
        canvas->stopPlayback();
    }

    void theMenuListensChangesVolumeAndRemoves()
    {
        listenWith();
        frames(5);
        QVERIFY(add(0.3, 1));
        QApplication::processEvents();

        QMenu *menu = clickBar(0);
        QVERIFY(menu);
        item(menu, "Listen")->trigger();
        QCOMPARE(heard.from.size(), 1);
        QCOMPARE(heard.from[0], qint64(0));
        QCOMPARE(sampleAt(heard.track, 0.1), qint16(8000));  // by itself, without waiting for its frame
        menu->findChild<QSlider *>("volume")->setValue(40);
        menu->close();
        QTRY_COMPARE(doc->sounds()[0].volume, 0.4);
        QTRY_VERIFY(!lane()->findChild<QMenu *>("soundMenu"));

        canvas->goToFrame(3);
        menu = clickBar(0);
        item(menu, "Start at this frame")->trigger();
        menu->close();
        QCOMPARE(doc->sounds()[0].start, 3);
        QTRY_VERIFY(!lane()->findChild<QMenu *>("soundMenu"));

        menu = clickBar(0);
        item(menu, "Remove sound")->trigger();
        menu->close();
        QVERIFY(doc->sounds().isEmpty());
        canvas->undo();
        QCOMPARE(doc->sounds().size(), 1);
    }

    void removingAfterAVolumeChangeKeepsTheOtherSound()
    {
        frames(6);
        QVERIFY(add(0.1, 0, 8000));
        QVERIFY(add(0.1, 3, 4000));
        QApplication::processEvents();
        const QByteArray other = doc->sounds()[1].data;
        QMenu *menu = clickBar(0);
        menu->findChild<QSlider *>("volume")->setValue(40);
        item(menu, "Remove sound")->trigger();
        menu->close();
        QApplication::processEvents();
        QCOMPARE(doc->sounds().size(), 1);
        QCOMPARE(doc->sounds()[0].data, other);
        QCOMPARE(doc->sounds()[0].volume, 1.0);
    }

    // The slider is applied after the menu has closed, by which time the item picked has done its work.
    void volumeChangedInTheMenuDoesNotUndoTheItemPickedWithIt()
    {
        frames(5);
        QVERIFY(add(0.3, 0));
        QVERIFY(add(0.3, 1, 4000));
        QApplication::processEvents();

        canvas->goToFrame(3);
        QMenu *menu = clickBar(0);
        menu->findChild<QSlider *>("volume")->setValue(40);
        menu->close();                                       // as picking an item does: close, then act
        item(menu, "Start at this frame")->trigger();
        QTRY_COMPARE(doc->sounds()[0].volume, 0.4);
        QCOMPARE(doc->sounds()[0].start, 3);                 // still moved
        QTRY_VERIFY(!lane()->findChild<QMenu *>("soundMenu"));

        menu = clickBar(0);
        menu->findChild<QSlider *>("volume")->setValue(70);
        menu->close();
        item(menu, "Remove sound")->trigger();
        QTest::qWait(50);
        QCOMPARE(doc->sounds().size(), 1);
        QCOMPARE(doc->sounds()[0].start, 1);                 // the other sound is left as it was
    }

    void draggingABarMovesTheSoundInOneStep()
    {
        frames(6);
        QVERIFY(add(0.2, 1));
        QApplication::processEvents();
        const FrameRow *row = window->findChild<FrameRow *>();
        const int cell = row->cellRect(1).left() - row->cellRect(0).left();
        const QPoint from = lane()->barRect(0).topLeft() + QPoint(10, 8);
        laneMouse(QEvent::MouseButtonPress, from);
        laneMouse(QEvent::MouseMove, from + QPoint(cell, 0));
        laneMouse(QEvent::MouseMove, from + QPoint(2 * cell + 5, 0));
        laneMouse(QEvent::MouseButtonRelease, from + QPoint(2 * cell + 5, 0));
        QCOMPARE(doc->sounds()[0].start, 3);
        QVERIFY(!lane()->findChild<QMenu *>("soundMenu"));
        canvas->undo();
        QCOMPARE(doc->sounds()[0].start, 1);
    }

    // Picking something else after moving the volume must not undo it, or land on another sound.
    void theVolumeGoesToTheRightSound()
    {
        listenWith();
        frames(6);
        QVERIFY(add(0.3, 1));
        QVERIFY(doc->addSound({"other", sound::writeWav(level(22050, 1, 0.2, 100)), 4, 1.0}));
        QApplication::processEvents();
        const auto pick = [&](const QString &text) {
            QMenu *menu = clickBar(0);
            QVERIFY(menu);
            menu->findChild<QSlider *>("volume")->setValue(50);
            QAction *action = item(menu, text);
            menu->setActiveAction(action);
            QTest::keyClick(menu, Qt::Key_Return);      // closes the menu, then does it, as a click does
            QTRY_VERIFY(!lane()->findChild<QMenu *>("soundMenu"));
        };
        pick("Listen");
        QCOMPARE(sampleAt(heard.track, 0.1), qint16(4000));
        QCOMPARE(doc->sounds()[0].volume, 0.5);
        canvas->undo();

        canvas->goToFrame(3);
        pick("Start at this frame");
        QCOMPARE(doc->sounds()[0].start, 3);
        QCOMPARE(doc->sounds()[0].volume, 0.5);
        canvas->undo();

        pick("Remove sound");
        QCOMPARE(doc->sounds().size(), 1);
        QCOMPARE(doc->sounds()[0].name, QString("other"));
        QCOMPARE(doc->sounds()[0].volume, 1.0);
    }

    void aSongLongerThanFourMinutesCanBeListenedTo()
    {
        listenWith();
        lane()->player()->listen({"song", sound::writeWav(level(8000, 1, 300, 1000)), 0, 1.0});
        QCOMPARE(sampleAt(heard.track, 299), qint16(1000));
    }

    // The real device, given silence: it must take it and let go again, or say why not.
    void theSystemPlayerCopesWithSilence()
    {
        std::unique_ptr<sound::Output> out = sound::systemOutput();
        QString error;
        const QByteArray silence(sound::MixRate / 10 * sound::MixFrameBytes, '\0');
        const bool ok = out->play(silence, 0, &error);
        QVERIFY(ok || !error.isEmpty());
        QVERIFY(out->play(silence, 400, &error) == ok);
        out->stop();
        out->stop();
    }

#ifdef Q_OS_WIN
    void mp3FilesAreTurnedIntoSoundEveryComputerCanPlay()
    {
        // Made here with the encoder Windows has, so no sound file needs to be kept with the tests.
        using Microsoft::WRL::ComPtr;
        QTemporaryDir dir;
        const QString path = dir.filePath("tone.mp3");
        const sound::Pcm tone = level(44100, 2, 0.5, 6000);
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        QVERIFY(SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE)));
        bool made = false;
        [&] {
            ComPtr<IMFSinkWriter> writer;
            ComPtr<IMFMediaType> out, in;
            const std::wstring file = QDir::toNativeSeparators(path).toStdWString();
            if (FAILED(MFCreateSinkWriterFromURL(file.c_str(), nullptr, nullptr, &writer))
                || FAILED(MFCreateMediaType(&out)) || FAILED(MFCreateMediaType(&in)))
                return;
            for (IMFMediaType *type : {out.Get(), in.Get()}) {
                type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
                type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 44100);
                type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
            }
            out->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_MP3);
            out->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 16000);
            in->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
            in->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            in->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
            in->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 44100 * 4);
            DWORD stream = 0;
            ComPtr<IMFSample> sample;
            ComPtr<IMFMediaBuffer> buffer;
            BYTE *to = nullptr;
            const DWORD size = DWORD(tone.samples.size());
            if (FAILED(writer->AddStream(out.Get(), &stream))
                || FAILED(writer->SetInputMediaType(stream, in.Get(), nullptr)) || FAILED(writer->BeginWriting())
                || FAILED(MFCreateSample(&sample)) || FAILED(MFCreateMemoryBuffer(size, &buffer))
                || FAILED(buffer->Lock(&to, nullptr, nullptr)))
                return;
            memcpy(to, tone.samples.constData(), size);
            buffer->Unlock();
            buffer->SetCurrentLength(size);
            sample->AddBuffer(buffer.Get());
            sample->SetSampleTime(0);
            sample->SetSampleDuration(5000000);
            made = SUCCEEDED(writer->WriteSample(stream, sample.Get())) && SUCCEEDED(writer->Finalize());
        }();
        MFShutdown();
        if (SUCCEEDED(com))
            CoUninitialize();
        if (!made)
            QSKIP("This copy of Windows cannot make an MP3 to test with");

        QString error;
        QVERIFY2(lane()->addFile(path, &error), qPrintable(error));
        sound::Pcm pcm;
        QVERIFY(sound::readWav(doc->sounds()[0].data, &pcm));
        QCOMPARE(pcm.rate, 44100);
        QCOMPARE(pcm.channels, 2);
        QVERIFY(pcm.seconds() > 0.45 && pcm.seconds() < 0.7);
        const qint16 middle = qFromLittleEndian<qint16>(pcm.samples.constData() + pcm.samples.size() / 4 * 2);
        QVERIFY(qAbs(middle - 6000) < 1500);

        // An imported Flash movie keeps its MP3 sounds as they are: those play too.
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray mp3 = file.readAll();
        QVERIFY(sound::decode(mp3, &pcm));
        // A long one is small as MP3 and past 64 MB unpacked: it still plays.
        QVERIFY(sound::decode(mp3.repeated(900), &pcm));
        QVERIFY(pcm.seconds() > 400);
        Document movie;
        movie.setHold(0, 24);
        QVERIFY(movie.addSound({"from a movie", mp3, 0, 1.0}));
        QVERIFY(!sound::mix(movie).isEmpty());
    }
#endif
};

DRIFT_TEST(SoundTests)
#include "test_sound.moc"
