// The timeline under the page: the layer list, the row of frames and the playback and onion skin controls.
#pragma once
#include "canvas.h"

#include <QAbstractScrollArea>
#include <QBasicTimer>
#include <QPixmap>

class LayerList;
class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QSpinBox;

// The row of frame pictures. A picture is only drawn when it scrolls into view, and only redrawn when what
// it shows has changed, so a 500-frame movie stays quick.
class FrameRow : public QAbstractScrollArea {
    Q_OBJECT
public:
    FrameRow(Document *doc, Canvas *canvas, QWidget *parent = nullptr);

    void refresh();                     // the drawing changed: work out which pictures are out of date
    void showFrame(int index);          // mark it as the one on the page and scroll to it
    QRect cellRect(int index) const;    // where a frame sits in the viewport
    int picturesDrawn() const { return m_drawn; }   // how many pictures have been drawn so far, for the tests

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override { mousePressEvent(e); }   // quick clicks all count
    void timerEvent(QTimerEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void wheelEvent(QWheelEvent *) override;

private:
    struct Cell {
        QVector<Frame> sheets;          // the visible layers' drawings the picture shows, bottom first
        QPixmap picture;                // null until it is needed, and again once it is out of date
    };
    QVector<Frame> sheets(int frame) const;
    QPixmap picture(const QVector<Frame> &sheets) const;
    void fitScrollBar();
    int gapAt(int x) const;             // which gap between frames is nearest, 0 = before the first
    void endDrag();

    Document *m_doc;
    Canvas *m_canvas;
    QVector<Cell> m_cells;
    QSizeF m_page;
    QColor m_background;
    QVector<Symbol> m_symbols;          // the library the pictures were drawn with
    int m_shown = 0;
    int m_drawn = 0;
    // Dragging a frame to a new place.
    int m_pressed = -1;                 // the frame the mouse went down on
    int m_pressX = 0, m_dragX = 0;
    int m_dropGap = -1;                 // where it would land; -1 until the mouse has really moved
    QBasicTimer m_edge;                 // keeps the row moving while a drag waits at either end
};

class FrameStrip : public QWidget {
    Q_OBJECT
public:
    FrameStrip(Document *doc, Canvas *canvas, QWidget *parent = nullptr);

    void toggleOnion();
    void setPointing(bool on);      // outline the strip while the tutorial talks about it

protected:
    void resizeEvent(QResizeEvent *) override;

private:
    void setCompact(bool compact);  // leaves out a few words when there is no room for them
    void refresh();
    void applyOnion();
    void moveFrame(int by);
    void setHold(int ticks);
    void setGlide();
    void refreshGlide();

    Document *m_doc;
    Canvas *m_canvas;
    FrameRow *m_row;
    QCheckBox *m_onion;
    QSpinBox *m_before, *m_after;
    QPushButton *m_delete, *m_play, *m_earlier, *m_later;
    QSpinBox *m_fps, *m_hold;
    QCheckBox *m_glide;
    QComboBox *m_ease;
    QLabel *m_length, *m_title, *m_earlierWord, *m_laterWord;
    bool m_compact = false;
    int m_fullWidth = 0;            // the least width the two rows of controls take with all their words
    int m_holdRun = -1;             // the frame whose "Show for" change is still the newest undo step
};
