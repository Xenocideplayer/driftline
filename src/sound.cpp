#include "sound.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <cstring>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmreg.h>
#include <mmsystem.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#endif

namespace sound {

namespace {

quint32 u32(const char *p) { return qFromLittleEndian<quint32>(p); }
quint16 u16(const char *p) { return qFromLittleEndian<quint16>(p); }

const char *const TooLong = "That sound is too long for one drawing. Try a shorter one.";
const char *const Unreadable = "That file couldn't be read as a sound.";

#ifdef Q_OS_WIN
// MP3 (and packed kinds of WAV) through Media Foundation, which is part of Windows.
bool decodeWithWindows(const QString &path, qint64 limit, Pcm *pcm, QString *error)
{
    using Microsoft::WRL::ComPtr;
    // Some editions of Windows come without the media parts; they are only loaded when asked for.
    if (!LoadLibraryW(L"mfplat.dll") || !LoadLibraryW(L"mfreadwrite.dll")) {
        *error = "This copy of Windows can't read MP3 files. Save the sound as a WAV file instead.";
        return false;
    }
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool ok = false, tooLong = false;
    if (SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
        [&] {
            const std::wstring file = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath()).toStdWString();
            ComPtr<IMFSourceReader> reader;
            if (FAILED(MFCreateSourceReaderFromURL(file.c_str(), nullptr, &reader)))
                return;
            const DWORD stream = DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
            reader->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE);
            reader->SetStreamSelection(stream, TRUE);
            ComPtr<IMFMediaType> wanted, got;
            if (FAILED(MFCreateMediaType(&wanted)))
                return;
            wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            wanted->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
            wanted->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            UINT32 rate = 0, channels = 0, bits = 0;
            if (FAILED(reader->SetCurrentMediaType(stream, nullptr, wanted.Get()))
                || FAILED(reader->GetCurrentMediaType(stream, &got))
                || FAILED(got->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate))
                || FAILED(got->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels))
                || FAILED(got->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits))
                || bits != 16 || channels < 1 || channels > 8 || rate < 4000 || rate > 192000)
                return;
            const int kept = std::min<int>(2, channels);
            QByteArray samples;
            for (;;) {
                DWORD flags = 0;
                ComPtr<IMFSample> sample;
                if (FAILED(reader->ReadSample(stream, 0, nullptr, &flags, nullptr, &sample))
                    || (flags & MF_SOURCE_READERF_ERROR))
                    return;
                if (sample) {
                    ComPtr<IMFMediaBuffer> buffer;
                    BYTE *bytes = nullptr;
                    DWORD length = 0;
                    if (FAILED(sample->ConvertToContiguousBuffer(&buffer))
                        || FAILED(buffer->Lock(&bytes, nullptr, &length)))
                        return;
                    for (DWORD at = 0; at + 2 * channels <= length; at += 2 * channels)
                        samples.append(reinterpret_cast<const char *>(bytes) + at, 2 * kept);
                    buffer->Unlock();
                    if (samples.size() > limit) {
                        tooLong = true;
                        return;
                    }
                }
                if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
                    break;
            }
            if (samples.isEmpty())
                return;
            *pcm = {int(rate), kept, samples};
            ok = true;
        }();
        MFShutdown();
    }
    if (SUCCEEDED(com))
        CoUninitialize();
    if (!ok)
        *error = tooLong ? TooLong : Unreadable;
    return ok;
}

class WaveOutput : public Output {
public:
    ~WaveOutput() override { stop(); }

    bool play(const QByteArray &track, qint64 from, QString *error) override
    {
        stop();
        if (from < 0 || from >= track.size())
            return true;
        WAVEFORMATEX format = {};
        format.wFormatTag = WAVE_FORMAT_PCM;
        format.nChannels = 2;
        format.nSamplesPerSec = MixRate;
        format.wBitsPerSample = 16;
        format.nBlockAlign = MixFrameBytes;
        format.nAvgBytesPerSec = MixRate * MixFrameBytes;
        m_track = track;
        m_header = {};
        m_header.lpData = const_cast<char *>(m_track.constData() + from);    // only ever read
        m_header.dwBufferLength = DWORD(track.size() - from);
        if (waveOutOpen(&m_device, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
            m_device = nullptr;
        } else if (waveOutPrepareHeader(m_device, &m_header, sizeof m_header) != MMSYSERR_NOERROR
                   || waveOutWrite(m_device, &m_header, sizeof m_header) != MMSYSERR_NOERROR) {
            stop();
        }
        if (m_device)
            return true;
        *error = "Sound can't be played: no speaker or headphones were found.";
        return false;
    }

    void stop() override
    {
        if (!m_device)
            return;
        waveOutReset(m_device);
        waveOutUnprepareHeader(m_device, &m_header, sizeof m_header);
        waveOutClose(m_device);
        m_device = nullptr;
        m_track.clear();        // only after the device has let go of it
    }

private:
    HWAVEOUT m_device = nullptr;
    WAVEHDR m_header = {};
    QByteArray m_track;
};
#else
class CommandOutput : public Output {
public:
    ~CommandOutput() override { stop(); }

    bool play(const QByteArray &track, qint64 from, QString *error) override
    {
        stop();
        if (from < 0 || from >= track.size())
            return true;
        QString program = QStandardPaths::findExecutable("paplay");
        QStringList args;
        if (program.isEmpty()) {
            program = QStandardPaths::findExecutable("aplay");
            args << "-q";
        }
        if (program.isEmpty())
            program = QStandardPaths::findExecutable("pw-play");
        if (program.isEmpty()) {
            *error = "Sound can't be played on this computer: it has no paplay, aplay or pw-play.";
            return false;
        }
        QFile file(m_dir.filePath("playing.wav"));
        const QByteArray wav = writeWav({MixRate, 2, track.mid(from)});
        if (!file.open(QIODevice::WriteOnly) || file.write(wav) != wav.size()) {
            *error = "Sound can't be played: there is no room for a temporary file.";
            return false;
        }
        file.close();
        m_process = std::make_unique<QProcess>();
        m_process->setStandardOutputFile(QProcess::nullDevice());
        m_process->setStandardErrorFile(QProcess::nullDevice());
        QObject::connect(m_process.get(), &QProcess::finished, m_process.get(),
                         [this](int code, QProcess::ExitStatus status) {
                             if (status == QProcess::NormalExit && code != 0 && trouble)
                                 trouble("Sound can't be played: check that speakers or headphones are set up.");
                         });
        m_process->start(program, args << file.fileName());
        if (m_process->waitForStarted(1000))
            return true;
        m_process.reset();
        *error = "Sound can't be played on this computer.";
        return false;
    }

    void stop() override
    {
        if (!m_process)
            return;
        m_process->disconnect();
        m_process->kill();
        m_process->waitForFinished(500);
        m_process.reset();
    }

private:
    QTemporaryDir m_dir;
    std::unique_ptr<QProcess> m_process;
};
#endif

} // namespace

bool readWav(const QByteArray &data, Pcm *pcm)
{
    const char *d = data.constData();
    const qint64 size = data.size();
    if (size < 12 || std::memcmp(d, "RIFF", 4) != 0 || std::memcmp(d + 8, "WAVE", 4) != 0)
        return false;
    int format = 0, channels = 0, bits = 0;
    qint64 rate = 0;
    const char *body = nullptr;
    qint64 length = 0;
    for (qint64 at = 12; at + 8 <= size;) {
        const qint64 chunk = u32(d + at + 4);
        const qint64 here = std::min(chunk, size - at - 8);
        if (std::memcmp(d + at, "fmt ", 4) == 0 && here >= 16) {
            const char *f = d + at + 8;
            format = u16(f);
            channels = u16(f + 2);
            rate = u32(f + 4);
            bits = u16(f + 14);
            if (format == 0xFFFE && here >= 26)     // "extensible": the real kind is further in
                format = u16(f + 24);
        } else if (std::memcmp(d + at, "data", 4) == 0) {
            body = d + at + 8;
            length = here;
        }
        at += 8 + chunk + (chunk & 1);
    }
    const bool whole = format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32);
    const bool floating = format == 3 && (bits == 32 || bits == 64);
    if (!body || (!whole && !floating) || channels < 1 || channels > 8 || rate < 4000 || rate > 192000)
        return false;
    const int bytes = bits / 8, stride = bytes * channels, kept = std::min(2, channels);
    const qint64 count = length / stride;
    if (count == 0)
        return false;
    QByteArray out;
    if (format == 1 && bits == 16 && kept == channels) {
        out = QByteArray(body, count * stride);
    } else {
        out.resize(count * kept * 2);
        char *to = out.data();
        for (qint64 i = 0; i < count; ++i) {
            for (int c = 0; c < kept; ++c, to += 2) {
                const char *s = body + i * stride + c * bytes;
                int value = 0;
                if (floating) {
                    double v = 0;
                    if (bits == 32) {
                        const quint32 raw = u32(s);
                        float f;
                        std::memcpy(&f, &raw, 4);
                        v = f;
                    } else {
                        const quint64 raw = qFromLittleEndian<quint64>(s);
                        std::memcpy(&v, &raw, 8);
                    }
                    value = std::isfinite(v) ? int(std::lround(qBound(-1.0, v, 1.0) * 32767)) : 0;
                } else if (bits == 8) {
                    value = (int(uchar(*s)) - 128) * 256;
                } else {
                    value = qint16(u16(s + bytes - 2));    // the top two bytes
                }
                qToLittleEndian<qint16>(qint16(value), to);
            }
        }
    }
    *pcm = {int(rate), kept, out};
    return true;
}

QByteArray writeWav(const Pcm &pcm)
{
    QByteArray out(44, '\0');
    char *h = out.data();
    std::memcpy(h, "RIFF", 4);
    qToLittleEndian<quint32>(quint32(36 + pcm.samples.size()), h + 4);
    std::memcpy(h + 8, "WAVEfmt ", 8);
    qToLittleEndian<quint32>(16, h + 16);
    qToLittleEndian<quint16>(1, h + 20);
    qToLittleEndian<quint16>(quint16(pcm.channels), h + 22);
    qToLittleEndian<quint32>(quint32(pcm.rate), h + 24);
    qToLittleEndian<quint32>(quint32(pcm.rate * pcm.channels * 2), h + 28);
    qToLittleEndian<quint16>(quint16(pcm.channels * 2), h + 32);
    qToLittleEndian<quint16>(16, h + 34);
    std::memcpy(h + 36, "data", 4);
    qToLittleEndian<quint32>(quint32(pcm.samples.size()), h + 40);
    return out + pcm.samples;
}

bool decode(const QByteArray &data, Pcm *pcm)
{
    if (readWav(data, pcm))
        return true;
#ifdef Q_OS_WIN
    // Media Foundation reads from a file, and goes by the ending of its name.
    QTemporaryDir dir;
    QFile file(dir.filePath("sound.mp3"));
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size())
        return false;
    file.close();
    QString error;
    // Room for all that can ever be played: a long MP3 is small in the drawing and large once unpacked.
    return decodeWithWindows(file.fileName(), qint64(MaxMixSeconds) * 48000 * 4, pcm, &error);
#else
    return false;
#endif
}

bool importFile(const QString &path, SoundClip *clip, QString *error)
{
    const qint64 limit = Document::MaxSoundBytes - 44;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = "That file couldn't be opened.";
        return false;
    }
    if (file.size() > 4 * limit) {      // even 32-bit sound this big would not fit
        *error = TooLong;
        return false;
    }
    Pcm pcm;
    if (!readWav(file.readAll(), &pcm)) {
        file.close();
#ifdef Q_OS_WIN
        if (!decodeWithWindows(path, limit, &pcm, error))
            return false;
#else
        *error = QFileInfo(path).suffix().compare("mp3", Qt::CaseInsensitive) == 0
                     ? "MP3 files can only be added on Windows. Save the sound as a WAV file first."
                     : Unreadable;
        return false;
#endif
    }
    if (pcm.samples.size() > limit) {
        *error = TooLong;
        return false;
    }
    clip->name = QFileInfo(path).completeBaseName();
    clip->data = writeWav(pcm);
    return true;
}

int msPerTick(int fps) { return 1000 / qBound(1, fps, 1000); }

qint64 frameStartMs(const Document &doc, int frame)
{
    qint64 ticks = 0;
    for (int i = 0; i < frame && i < doc.frameCount(); ++i)
        ticks += doc.hold(i);
    return ticks * msPerTick(doc.fps());
}

QByteArray mix(const Document &doc)
{
    const qint64 end = std::min<qint64>(frameStartMs(doc, doc.frameCount()), MaxMixSeconds * 1000LL);
    const qint64 most = end * MixRate / 1000;
    QVector<qint16> track;      // two per moment
    for (const SoundClip &clip : doc.sounds()) {
        Pcm pcm;
        if (clip.start >= doc.frameCount() || !decode(clip.data, &pcm))
            continue;
        const qint64 from = frameStartMs(doc, clip.start) * MixRate / 1000;
        const qint64 length = std::min<qint64>(qint64(pcm.seconds() * MixRate), most - from);
        if (length <= 0)
            continue;
        if (track.size() < 2 * (from + length))
            track.resize(2 * (from + length));
        const char *in = pcm.samples.constData();
        const qint64 last = pcm.count() - 1;
        const double step = double(pcm.rate) / MixRate;
        const int volume = int(std::lround(qBound(0.0, clip.volume, 1.0) * 256));
        qint16 *out = track.data() + 2 * from;
        for (qint64 i = 0; i < length; ++i) {
            const double at = i * step;
            const qint64 a = std::min(qint64(at), last), b = std::min(a + 1, last);
            const double t = at - double(qint64(at));
            for (int c = 0; c < 2; ++c, ++out) {
                const int k = pcm.channels == 2 ? c : 0;
                const int x = qFromLittleEndian<qint16>(in + 2 * (a * pcm.channels + k));
                const int y = qFromLittleEndian<qint16>(in + 2 * (b * pcm.channels + k));
                *out = qint16(qBound(-32768, *out + int(x + (y - x) * t) * volume / 256, 32767));
            }
        }
    }
    // Both systems this runs on store numbers the low byte first, as the players expect.
    return QByteArray(reinterpret_cast<const char *>(track.constData()), track.size() * 2);
}

std::unique_ptr<Output> systemOutput()
{
#ifdef Q_OS_WIN
    return std::make_unique<WaveOutput>();
#else
    return std::make_unique<CommandOutput>();
#endif
}

Player::Player(Document *doc, Canvas *canvas, QObject *parent) : QObject(parent), m_doc(doc), m_canvas(canvas)
{
    setOutput(systemOutput());
    connect(canvas, &Canvas::playingChanged, this, &Player::playing);
    connect(canvas, &Canvas::frameShown, this, &Player::frameShown);
    connect(doc, &Document::changed, this, &Player::changed);
}

Player::~Player() = default;

void Player::setOutput(std::unique_ptr<Output> output)
{
    m_output = std::move(output);
    m_output->trouble = [this](const QString &text) { emit m_canvas->notice(text); };
}

void Player::playing(bool on)
{
    if (!on) {
        stop();
        return;
    }
    m_output->stop();
    m_running = true;
    m_told = false;
    m_track.clear();
    m_mixed.clear();
    m_ticks.clear();
    startAt(m_canvas->shownFrame());
}

void Player::stop()
{
    m_running = false;
    m_output->stop();
    m_track.clear();
    m_mixed.clear();
}

bool Player::isStale() const
{
    const QVector<SoundClip> &now = m_doc->sounds();
    if (m_fps != m_doc->fps() || now.size() != m_mixed.size() || m_ticks.size() != m_doc->frameCount())
        return true;
    for (int i = 0; i < now.size(); ++i)
        if (now[i].data.constData() != m_mixed[i].data.constData() || now[i].start != m_mixed[i].start
            || now[i].volume != m_mixed[i].volume)
            return true;
    for (int i = 0; i < m_ticks.size(); ++i)
        if (m_ticks[i] != m_doc->hold(i))
            return true;
    return false;
}

void Player::startAt(int frame)
{
    m_frame = frame;
    if (m_doc->sounds().isEmpty()) {
        m_output->stop();
        m_track.clear();
        m_mixed.clear();
        return;
    }
    if (isStale()) {
        m_mixed = m_doc->sounds();
        m_fps = m_doc->fps();
        m_ticks.resize(m_doc->frameCount());
        for (int i = 0; i < m_ticks.size(); ++i)
            m_ticks[i] = m_doc->hold(i);
        m_track = mix(*m_doc);
    }
    send(frameStartMs(*m_doc, frame));
}

void Player::send(qint64 ms)
{
    m_from = ms;
    m_clock.restart();
    const qint64 from = ms * MixRate / 1000 * MixFrameBytes;
    if (from >= m_track.size()) {
        m_output->stop();
        return;
    }
    QString error;
    if (!m_output->play(m_track, from, &error) && !m_told) {
        m_told = true;
        emit m_canvas->notice(error);
    }
}

void Player::frameShown(int frame)
{
    if (!m_running || !m_canvas->isPlaying() || m_doc->sounds().isEmpty())
        return;
    // Round to the start again, or the picture has fallen behind (a slow computer): put the sound in step.
    const bool wrapped = frame < m_frame;
    const bool apart = frame != m_frame
                       && std::llabs(frameStartMs(*m_doc, frame) - (m_from + m_clock.elapsed())) > 250;
    m_frame = frame;
    if (wrapped || apart)
        startAt(frame);
}

void Player::changed()
{
    if (m_doc->sounds().isEmpty())
        m_output->stop();
    if (!m_running || !m_canvas->isPlaying())
        return;
    if (isStale() && (!m_doc->sounds().isEmpty() || !m_mixed.isEmpty()))
        startAt(std::min(m_canvas->shownFrame(), m_doc->frameCount() - 1));
}

void Player::stopListening()
{
    if (!m_canvas->isPlaying())      // while the animation runs, its own sounds carry on
        stop();
}

void Player::listen(const SoundClip &clip)
{
    m_canvas->stopPlayback();
    Pcm pcm;
    if (!decode(clip.data, &pcm)) {
        emit m_canvas->notice(Unreadable);
        return;
    }
    Document alone;     // very long frames with only this sound on them
    alone.setFps(1);
    alone.setHold(0, Document::MaxHold);
    while (alone.totalTicks() < MaxMixSeconds) {
        alone.addFrame(false);
        alone.setHold(alone.current(), Document::MaxHold);
    }
    SoundClip first = clip;
    first.start = 0;
    alone.addSound(first);
    QString error;
    if (!m_output->play(mix(alone), 0, &error))
        emit m_canvas->notice(error);
}

} // namespace sound
