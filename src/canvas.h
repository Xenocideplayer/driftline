// The drawing pad: the view (zoom/pan), painting, onion skin and playback. The tools themselves plug in
// through tool.h.
#pragma once
#include "document.h"
#include "geometry.h"
#include "tool.h"

#include <QElapsedTimer>
#include <QPixmap>
#include <QTimer>
#include <QVariantAnimation>
#include <QWidget>
#include <memory>
#include <vector>

struct OnionSkin {
    bool on = false;
    int before = 2;
    int after = 0;
};

class Canvas : public QWidget {
    Q_OBJECT
public:
    static constexpr double MinZoom = 0.01;     // small enough for Fit page to show the largest page whole
    static constexpr double MaxZoom = 10000;

    explicit Canvas(Document *doc, QWidget *parent = nullptr);
    ~Canvas() override;

    Document *document() const { return m_doc; }
    ToolSettings settings;
    void setLineColor(const QColor &color);    // these two also tell the active tool and the window
    void setFillColor(const QColor &color);
    // 'L' or 'F' while one of those two is telling the tool, 0 otherwise: that colour was chosen just now,
    // even when it is the colour that was set already.
    char colorChosen = 0;
    void settingsEdited();                     // call after changing `settings` on the person's behalf

    const OnionSkin &onion() const { return m_onion; }
    void setOnion(const OnionSkin &onion);
    Tool tool() const { return m_tool; }
    void setTool(Tool tool);
    void usePreviousTool();                    // back to the tool that was active before this one
    CanvasTool *toolObject(Tool tool) const { return m_tools[size_t(tool)].get(); }
    bool command(const QString &name);         // an Edit-menu command for the active tool; true if done
    bool isDragging() const { return m_drag != Drag::None; }
    const Pointer &pointer() const { return m_pointer; }   // where the pointer was last seen

    double zoom() const { return m_zoom; }
    double pixel() const { return 1.0 / m_zoom; }          // one screen pixel, in page units
    void zoomAt(QPointF screen, double factor);
    void zoomBy(double factor);
    void setZoom(double zoom);
    void fitPage();
    QPointF toDoc(QPointF screen) const { return (screen - m_offset) / m_zoom; }
    QPointF toScreen(QPointF doc) const { return doc * m_zoom + m_offset; }

    bool isPlaying() const { return m_play.isActive(); }
    int shownFrame() const { return isPlaying() ? m_playFrame : m_doc->current(); }
    void setLooping(bool on) { m_loop = on; }
    void play();
    void stopPlayback();            // stays on the frame that was showing
    void togglePlayback();

    void undo();
    void redo();
    void goToFrame(int index);
    void addFrame(bool copy);
    void removeFrame();

    // Lets the eye see a rough hand-drawn line settle into shape `index` of the current drawing.
    void settle(int index, const geo::Poly &rough);

    // tint: when valid, every line is drawn in that colour (used for onion skins).
    // Placed symbols are only drawn when their library (Document::symbols()) is passed.
    static void paintFrame(QPainter &painter, const Frame &frame, const QRectF &visible,
                           const QColor &tint = QColor(), double minWidth = 0, const QVector<Symbol> &symbols = {});

    // Ends playback and any half-done drag. Call before saving or replacing the drawing.
    void interrupt();

signals:
    void acted(const QString &what);       // something the person did, for the tutorial
    void zoomChanged(double zoom);
    void playingChanged(bool playing);
    void frameShown(int index);            // during playback
    void notice(const QString &text);      // a short message for the status bar
    void toolChanged(Tool tool);
    void settingsChanged();                // a colour was changed from the page (the eyedropper)
    void selectionChanged();               // the Select tool picked up or let go of shapes

protected:
    bool event(QEvent *) override;
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override { mousePressEvent(e); }
    void tabletEvent(QTabletEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void keyReleaseEvent(QKeyEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void focusOutEvent(QFocusEvent *) override;
    void leaveEvent(QEvent *) override { update(); }

private:
    enum class Drag { None, Tool, Pan };
    struct Item {                // one drawing to paint: a layer's frame, or an onion skin of one
        Frame frame;
        QColor tint;             // valid for onion skins
    };

    QVector<Item> scene() const;
    void paintScene(QPainter &painter, const QVector<Item> &items) const;
    bool cacheHolds(const QVector<Item> &items) const;
    bool isSettling() const { return m_settleStroke >= 0 && m_settle.state() == QAbstractAnimation::Running; }

    CanvasTool *active() const { return toolObject(m_tool); }
    // The tool the pointer works with: the chosen one, except that the eraser end of a pen always erases.
    CanvasTool *pointing() const { return toolObject(m_eraserEnd ? Tool::Eraser : m_tool); }
    bool penBorrowsEraser() const { return m_eraserEnd && m_tool != Tool::Eraser; }
    void notePointerSource();
    Pointer pointerAt(QPointF screen, Qt::KeyboardModifiers mods);
    void updateCursor();
    void cancelDrag();
    void dropPictures(const QMimeData *data, QPointF screen);
    void stopSettling();
    void advance();
    void restartClock();

    Document *m_doc;
    std::vector<std::unique_ptr<CanvasTool>> m_tools;    // one per Tool, in enum order
    Tool m_tool = Tool::Pencil, m_previousTool = Tool::Pencil;
    OnionSkin m_onion;
    double m_zoom = 1;
    QPointF m_offset{20, 20};
    bool m_userView = false;     // until the person zooms or pans, keep the page fitted

    // Playback only changes what is shown; the drawing itself is left alone.
    QTimer m_play;
    QElapsedTimer m_clock;       // since playback started (or the speed changed)
    qint64 m_ticked = 0;         // ticks shown since then
    int m_clockFps = 12;
    int m_playFrame = 0;
    int m_ticksLeft = 1;         // how much longer the playing frame is held
    bool m_loop = true;

    Drag m_drag = Drag::None;
    Qt::MouseButton m_button = Qt::NoButton;
    QPointF m_lastScreen;
    Pointer m_pointer;
    bool m_spaceHeld = false;
    bool m_penDown = false;      // a tablet pen is drawing; its pressure goes with the mouse events Qt makes
    double m_penPressure = 1;
    QPointF m_penTilt;
    bool m_eraserEnd = false;    // the pen is turned round: what it touches is rubbed out
    bool m_penEvent = false;     // a tablet event just came, so the next mouse event is the pen's

    // The drawing as it was last painted. While only the pointer or a tool's preview moves, this picture
    // is shown again instead of painting thousands of shapes afresh.
    QPixmap m_cache;
    QVector<Item> m_cacheItems;
    QVector<Symbol> m_cacheSymbols;    // the library as it was then: any change to it makes a new block
    double m_cacheZoom = 0;
    QPointF m_cacheOffset;
    QSize m_cacheSize;
    QSizeF m_cachePage;
    QColor m_cacheBackground;

    // The short "settling" animation from the hand-drawn line to the smoothed one.
    QVariantAnimation m_settle;
    int m_settleStroke = -1;
    geo::Poly m_settleFrom, m_settleTo;
};
