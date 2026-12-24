// How drawing tools plug into the page.
//
// A tool is a small class derived from CanvasTool, living in its own file under src/tools/ and made by a
// factory function declared at the bottom of this file. The canvas owns one of each and sends the active one
// the pointer: press, then drag... and release (or cancel), and hover while no button is down.
//
// Writing a tool, in short (src/tools/pencil.cpp and eraser.cpp are worked examples):
//   - Positions arrive as a Pointer: on the page (doc) and in the widget (screen), with pen pressure and tilt.
//     The eraser end of a tablet pen needs nothing from a tool: the canvas hands that drag to the eraser.
//     canvas->pixel() is the size of one screen pixel in page units: use it for anything "n pixels wide".
//   - Change the drawing only like this, so every action is exactly one undo step:
//         doc->checkpoint();  ...change doc->strokes()...  doc->commit();
//     If nothing changed after all, call doc->dropCheckpoint() instead of commit(). For a live preview that
//     edits the real drawing while dragging (the eraser does this), start each step from the untouched
//     drawing with doc->restoreCheckpoint(), change doc->strokes(), and call canvas->update().
//     cancel() must put everything back: doc->restoreCheckpoint(); doc->dropCheckpoint();
//   - doc->strokes() is the current layer's drawing on the current frame, bottom shape first. The canvas
//     has already refused the press (and told the person why) if that layer is locked or hidden, unless the
//     tool says worksOnLockedLayers().
//   - Previews: paint() draws in page coordinates on top of the drawing; paintScreen() draws in widget
//     pixels on top of everything. For outlines that keep their width at any zoom, use a cosmetic pen
//     (QPen::setCosmetic(true)) in paint(). Call canvas->update() whenever the preview changes.
//   - Settings shared by the tools (colours, thickness, sizes) are in canvas->settings. options() lists the
//     controls to show in the bar above the page while the tool is active; each option reads and writes a
//     value through its get/set functions, usually a field of canvas->settings. The option helpers below
//     build the common kinds.
//   - Also on the canvas: toDoc()/toScreen(), zoom(), pointer() (where the pointer was last seen),
//     underMouse(), setLineColor()/setFillColor() (for a tool that picks colours) and usePreviousTool()
//     (hand back to the tool that was active before).
//   - Say what happened for the tutorial with: emit canvas->acted("word");  and show a short message in the
//     status bar with: emit canvas->notice("Plain words.");
//   - documentChanged() arrives whenever the drawing changes for any reason (undo, another frame or layer,
//     a file being opened, and also the tool's own commit()). A tool that remembers shapes by their index
//     must forget them there unless it made the change itself (set a flag around your own commit()).
//   - The tool's name, shortcut, status-bar hint and place in the toolbar are in src/tools/registry.cpp;
//     its icon is drawn in src/icons.cpp.
#pragma once
#include "document.h"
#include "fillstyle.h"

#include <QCursor>
#include <QStringList>
#include <functional>

class Canvas;
class QKeyEvent;
class QMimeData;
class QPainter;

enum class Tool { Select, Pencil, Brush, Line, Rect, Oval, Bucket, Eraser, Eyedropper, Text };   // toolbar order
enum class PencilMode { Tidy, Smooth, AsDrawn };

struct ToolSettings {
    QColor color{30, 34, 42};        // line colour
    QColor fillColor{0, 150, 150};   // fill colour (brush, paint bucket, filled shapes)
    double width = 3;                // line thickness, in page units
    PencilMode pencilMode = PencilMode::Smooth;
    int smoothing = 50;              // 0..100
    double eraserSize = 24;          // screen pixels
    bool eraseWhole = false;
    double brushSize = 18;           // screen pixels
    int brushSmoothing = 50;         // 0..100
    bool brushPressure = true;       // a pen's pressure changes the width of the mark
    bool paintBehind = false;        // brush marks go underneath what is already there
    bool brushTilt = true;           // leaning a pen over widens the mark
    int penFirmness = 50;            // 0..100: how hard a pen has to be pressed; 50 takes it as it comes
    bool shapeFill = true;           // rectangles and ovals are filled in
    double cornerRadius = 0;         // rounded rectangle corners, in page units
    bool shapeLine = true;           // rectangles and ovals have an outline
    FillStyle fillStyle;             // blend or picture fills; Plain uses fillColor
    int closeGaps = 1;               // paint bucket: 0 off, 1 small, 2 medium, 3 large
};

struct Pointer {
    QPointF doc;                     // where on the page
    QPointF screen;                  // where in the canvas widget, in pixels
    double pressure = 1;             // 0..1 from a pen, after penFirmness; always 1 for a mouse
    QPointF tilt;                    // how far a pen leans right (x) and towards you (y), in degrees
    bool pen = false;                // true when this comes from a tablet pen
    Qt::KeyboardModifiers mods;      // Shift, Ctrl, Alt held right now
};

// One control in the bar above the page. Values are ints: a slider's position, 0/1 for a tick box, the index
// of a choice.
struct ToolOption {
    enum Kind { Slider, Check, Choice };
    Kind kind = Slider;
    QString label;
    std::function<int()> get;
    std::function<void(int)> set;
    int low = 0, high = 100;         // Slider range
    QStringList choices;             // Choice entries
    QString tip;                     // tooltip, in plain words
};

class CanvasTool {
public:
    explicit CanvasTool(Canvas *canvas);
    virtual ~CanvasTool() = default;

    virtual QVector<ToolOption> options() { return {}; }
    virtual bool worksOnLockedLayers() const { return false; }   // true for tools that only look

    virtual void activate() {}                       // the tool was picked
    virtual void deactivate() {}                     // another tool was picked: forget selections and previews
    virtual bool press(const Pointer &) { return false; }   // true: a drag began; drag/release or cancel follow
    virtual void drag(const Pointer &) {}
    virtual void release(const Pointer &) {}
    virtual void cancel() {}                         // a drag was interrupted (Esc and others): put everything back
    virtual void hover(const Pointer &) {}           // the pointer moved with no button held
    virtual void modifiersChanged(const Pointer &) {}   // Shift/Ctrl/Alt went down or up (pointer did not move)

    // Keys. wantsKey() is asked first, so that a tool can claim a key that is normally a menu shortcut
    // (arrow keys, Delete...); key() then gets the key press and says whether it used it. Esc reaches key()
    // only when no drag is in progress (during a drag it cancels the drag).
    virtual bool wantsKey(const QKeyEvent *) const { return false; }
    virtual bool key(QKeyEvent *) { return false; }
    // Edit-menu commands: "cut", "copy", "paste", "duplicate", "delete", "selectall". True if done.
    virtual bool command(const QString &) { return false; }
    // Something from another program was dragged onto the page at this point. True if it was taken.
    virtual bool drop(const QMimeData *, QPointF /*at*/) { return false; }

    virtual void paint(QPainter &, const QRectF & /*visible*/) {}   // page coordinates, over the drawing
    virtual void paintScreen(QPainter &) {}                          // widget pixels, over everything
    virtual QCursor cursor() const { return Qt::CrossCursor; }

    virtual void documentChanged() {}                // see the note at the top of this file
    virtual void settingsChanged() {}                // a colour or an option was changed by the person

protected:
    Canvas *const canvas;
    Document *const doc;
};

// Ready-made options for the bar above the page.
ToolOption sliderOption(const QString &label, int low, int high, std::function<int()> get,
                        std::function<void(int)> set, const QString &tip = QString());
ToolOption checkOption(const QString &label, std::function<int()> get, std::function<void(int)> set,
                       const QString &tip = QString());
ToolOption choiceOption(const QString &label, const QStringList &choices, std::function<int()> get,
                        std::function<void(int)> set, const QString &tip = QString());
ToolOption thicknessOption(Canvas *canvas);          // the shared line thickness (settings.width)

// What the toolbar, the shortcuts and the status bar need to know about each tool (src/tools/registry.cpp).
struct ToolInfo {
    Tool tool;
    const char *name;
    Qt::Key key;
    const char *hint;                // shown in the status bar while the tool is active
    bool usesLine, usesFill;         // which colour buttons matter to this tool
    CanvasTool *(*make)(Canvas *);
};
const QVector<ToolInfo> &toolList();                 // in toolbar order
const ToolInfo &toolInfo(Tool tool);

// One factory per tool, each defined in its own file under src/tools/.
CanvasTool *makeSelectTool(Canvas *canvas);          // tools/select.cpp
CanvasTool *makePencilTool(Canvas *canvas);          // tools/pencil.cpp
CanvasTool *makeBrushTool(Canvas *canvas);           // tools/brush.cpp
CanvasTool *makeLineTool(Canvas *canvas);            // tools/shapes.cpp
CanvasTool *makeRectTool(Canvas *canvas);            // tools/shapes.cpp
CanvasTool *makeOvalTool(Canvas *canvas);            // tools/shapes.cpp
CanvasTool *makeBucketTool(Canvas *canvas);          // tools/bucket.cpp
CanvasTool *makeEraserTool(Canvas *canvas);          // tools/eraser.cpp
CanvasTool *makeEyedropperTool(Canvas *canvas);      // tools/eyedropper.cpp
CanvasTool *makeTextTool(Canvas *canvas);            // tools/text.cpp
