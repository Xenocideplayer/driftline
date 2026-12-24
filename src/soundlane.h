// The sounds on the timeline: a bar for each one under the row of frames, lined up with the frames it
// plays over. Drag a bar to move it, click it for volume, listening and removing.
#pragma once
#include "framestrip.h"
#include "sound.h"

#include <QHash>
#include <QWidget>

class SoundLane : public QWidget {
    Q_OBJECT
public:
    SoundLane(Document *doc, Canvas *canvas, FrameRow *row, QWidget *parent = nullptr);

    sound::Player *player() const { return m_player; }
    void chooseSound();                              // asks for a file and adds it at the current frame
    bool addFile(const QString &path, QString *error);
    QRect barRect(int index) const;                  // where a sound's bar is; empty if it is not shown

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;

private:
    struct Wave {
        double seconds = 0;
        QVector<float> peaks;                        // 0..1, fifty to the second
    };
    const Wave &wave(const SoundClip &clip) const;
    void refresh();
    double xAt(qint64 ms) const;                     // where a moment of the animation is along the lane
    int frameAt(int x) const;
    QVector<int> lines() const;                      // which line of the lane each sound is drawn on
    void showMenu(int index, const QPoint &at);

    Document *m_doc;
    Canvas *m_canvas;
    FrameRow *m_row;
    sound::Player *m_player;
    QVector<qint64> m_ticks{0};                     // the ticks before each frame, then all of them
    mutable QHash<const char *, Wave> m_waves;       // by the sound's data, which never changes in place
    int m_pressed = -1;                              // the sound the mouse went down on
    int m_pressX = 0;
    int m_dragStart = -1;                            // the frame it would move to; -1 until really dragged
};
