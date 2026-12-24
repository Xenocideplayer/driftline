// Sounds: reading sound files, mixing the drawing's sounds into one track, and playing it in step with
// the animation. Windows uses its own audio APIs; elsewhere an installed player (paplay or aplay) is used.
#pragma once
#include "canvas.h"

#include <QElapsedTimer>
#include <QObject>
#include <functional>
#include <memory>

namespace sound {

// Plain 16-bit sound, one or two channels, samples side by side.
struct Pcm {
    int rate = 0;
    int channels = 0;
    QByteArray samples;
    qint64 count() const { return channels > 0 ? samples.size() / (2 * channels) : 0; }   // per channel
    double seconds() const { return rate > 0 ? double(count()) / rate : 0; }
};

constexpr int MixRate = 44100;            // the mixed track: 16-bit, two channels
constexpr int MixFrameBytes = 4;
constexpr int MaxMixSeconds = 600;

bool readWav(const QByteArray &data, Pcm *pcm);   // false for anything that is not a plain WAV file
QByteArray writeWav(const Pcm &pcm);
// What a clip in a drawing sounds like. Besides WAV, this reads the MP3 sounds of imported Flash movies (Windows).
bool decode(const QByteArray &data, Pcm *pcm);
// Turns a WAV or MP3 file into a clip that every computer can play (MP3 needs Windows).
bool importFile(const QString &path, SoundClip *clip, QString *error);

// Milliseconds one tick of the animation is on screen: the same whole number the canvas's clock uses.
int msPerTick(int fps);
qint64 frameStartMs(const Document &doc, int frame);      // when a frame comes up, counted from the first

// All the drawing's sounds, placed and at their volumes, for one run through the animation.
QByteArray mix(const Document &doc);

// Where the mixed track goes. The tests put their own in, so that nothing is heard.
class Output {
public:
    virtual ~Output() = default;
    // Plays `track` (MixRate, two channels) from byte `from`, instead of anything already playing.
    virtual bool play(const QByteArray &track, qint64 from, QString *error) = 0;
    virtual void stop() = 0;
    std::function<void(const QString &)> trouble;     // for a failure found only after play() returned
};
std::unique_ptr<Output> systemOutput();

// Follows the canvas's playback.
class Player : public QObject {
    Q_OBJECT
public:
    Player(Document *doc, Canvas *canvas, QObject *parent = nullptr);
    ~Player() override;

    void setOutput(std::unique_ptr<Output> output);
    void listen(const SoundClip &clip);               // one sound by itself, without the animation
    void stop();
    void stopListening();                             // the menu's: leaves a playing animation alone

private:
    void playing(bool on);
    void frameShown(int frame);
    void changed();
    void startAt(int frame);
    void send(qint64 ms);
    bool isStale() const;                              // the sounds or the timing differ from the mixed track

    Document *m_doc;
    Canvas *m_canvas;
    std::unique_ptr<Output> m_output;
    QByteArray m_track;
    QVector<SoundClip> m_mixed;                        // what the track was made from
    QVector<int> m_ticks;
    int m_fps = 0;
    QElapsedTimer m_clock;
    qint64 m_from = 0;
    int m_frame = 0;
    bool m_running = false;
    bool m_told = false;                               // one message per run is enough
};

} // namespace sound
