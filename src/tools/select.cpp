// The Select tool: pick shapes, move them about, and reshape lines by simply dragging them: the middle
// of a line bends, a corner or a loose end moves, with no handles to find first. What is picked gets a
// box with eight small squares that stretch or squeeze it, a round knob that turns it and two slanted
// knobs that lean it over. Shapes on other layers can be picked straight away: the page moves to their layer.
#include "canvas.h"
#include "clipboard.h"
#include "selection.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMimeData>
#include <QPainter>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

namespace {

const QColor Ink(38, 50, 66);
const QColor Teal(0, 150, 150);
const double Reach = 5;          // screen pixels within which a press takes hold of a line
const double DragStart = 3;      // screen pixels the pointer travels before a press becomes a drag
const double CopyShift = 12;     // screen pixels between a copy and what it was copied from
const double BoxPad = 4;         // screen pixels between the picked shapes and the box drawn around them
const double HandleSize = 7;     // screen pixels across one of the squares on that box
const QPointF NoHandle(0.5, 0.5);
const double TurnOut = 24;       // screen pixels from the box to the round turning knob
const double SlantOut = 18;      // screen pixels from the box to a slanting knob
const double KnobGrip = 8;       // screen pixels from a knob's middle that still take hold of it
const double Step = 15;          // degrees a turn goes in with Shift held

// The curved arrow shown while the pointer can turn what is picked.
// An arrow going most of the way round a circle.
QPainterPath curvedArrow(QPointF middle, double radius)
{
    QPainterPath arrow;
    const QRectF ring(middle.x() - radius, middle.y() - radius, 2 * radius, 2 * radius);
    arrow.arcMoveTo(ring, 60);
    arrow.arcTo(ring, 60, 270);
    const QPointF tip = arrow.currentPosition();
    arrow.moveTo(tip + QPointF(-0.7, -0.15) * radius);
    arrow.lineTo(tip);
    arrow.lineTo(tip + QPointF(-0.15, 0.7) * radius);
    return arrow;
}

// The pointer shown while it can turn what is picked.
QCursor makeTurnCursor()
{
    QPixmap image(24, 24);
    image.fill(Qt::transparent);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    for (const QPen &pen : {QPen(Qt::white, 4.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin),
                            QPen(Ink, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)})
        p.strokePath(curvedArrow({12, 12}, 7), pen);
    p.end();
    return QCursor(image, 12, 12);
}

QPen thin(const QColor &color, double width, Qt::PenStyle style = Qt::SolidLine)
{
    QPen pen(color, width, style, Qt::RoundCap, Qt::RoundJoin);
    pen.setCosmetic(true);       // the same width on screen at any zoom
    return pen;
}

// Where a square sits on a box, given how far across and down it is (0, 0.5 or 1 each).
QPointF spotOn(const QRectF &box, QPointF handle)
{
    return {box.left() + handle.x() * box.width(), box.top() + handle.y() * box.height()};
}

class SelectTool : public CanvasTool {
public:
    using CanvasTool::CanvasTool;

    const QVector<int> &selected() const { return m_selected; }
    void applyFill(bool join);
    void endSlide() { m_sliding = false; }
    void pick(const QVector<int> &shapes) { select(shapes); }

    QVector<ToolOption> options() override { return {thicknessOption(canvas)}; }
    void activate() override { m_seen = canvas->settings; }
    void deactivate() override;
    bool press(const Pointer &p) override;
    void drag(const Pointer &p) override;
    void release(const Pointer &p) override;
    void cancel() override;
    void hover(const Pointer &p) override;
    bool wantsKey(const QKeyEvent *e) const override;
    bool key(QKeyEvent *e) override;
    bool command(const QString &name) override;
    bool drop(const QMimeData *data, QPointF at) override;
    bool worksOnLockedLayers() const override { return true; }    // it can reach shapes on other layers
    void paint(QPainter &p, const QRectF &visible) override;
    void paintScreen(QPainter &p) override;
    QCursor cursor() const override;
    void documentChanged() override;
    void settingsChanged() override;

private:
    enum class Gesture { None, Box, Move, Reshape, Scale, Turn, Slant };
    enum class Badge { None, Bend, Corner, Move };
    enum class Knob { None, Turn, SlantAcross, SlantDown };
    struct Hit {
        int layer = -1, shape = -1;
    };

    // For looking only: asking the document for a drawing to change makes it copy what undo still shares.
    const Frame &drawing() const { return std::as_const(*doc).strokes(); }
    double reach() const { return Reach * canvas->pixel(); }
    sel::Grab grabOn(int layer, int shape, QPointF point) const;
    Hit hitAt(QPointF point) const;
    void goToLayer(int layer);
    void explainLocked(QPointF point) const;
    bool knobSpot(Knob knob, QPointF *at) const;
    Knob knobAt(QPointF point) const;
    void turnTo(const Pointer &p);
    void slantTo(const Pointer &p);
    void copy();
    bool paste(const QMimeData *data);
    bool addPictures(const QMimeData *data, QPointF centre);
    QVector<QPointF> handles() const;
    QRectF pickedBox() const;
    QPointF handleAt(QPointF point) const;
    void scaleTo(const Pointer &p);
    void select(QVector<int> shapes);
    Frame picked() const;
    Frame shifted(const Frame &shapes) const;
    void commitOwn();
    void add(const Frame &shapes);
    void removePicked();
    bool nudge(QPointF by, bool join);

    QVector<int> m_selected;     // places in the current drawing, lowest first
    bool m_own = false;          // the drawing is changing because of this tool, so the selection stays
    ToolSettings m_seen;         // the colours and thickness as last seen, to tell which one was just changed
    bool m_sliding = false;      // the last change was to the thickness; the slider's next step joins it
    bool m_nudging = false;      // the last change was a nudge; a held arrow key's repeats join it
    bool m_filling = false;      // the last change was to a fill; a drag in the fill panel joins it

    Gesture m_gesture = Gesture::None;
    Pointer m_press;
    bool m_moved = false;        // the pointer went far enough for the press to count as a drag
    Frame m_before;              // the drawing as it was when the drag began
    int m_shape = -1;            // the shape that was pressed, or -1 for empty page
    sel::Grab m_grab;            // Reshape: what was taken hold of
    QRectF m_box;                // Box: the selection box so far
    // The square on the box under the pointer or being dragged: 0, 0.5 or 1 across and down the box.
    QPointF m_handle = NoHandle;
    Knob m_knob = Knob::None;    // the turning or slanting knob under the pointer or being dragged
    const QCursor m_turnCursor = makeTurnCursor();
    QRectF m_startBox;           // Turn, Slant: the box as it was when the drag began
    QTransform m_carried;        // Turn, Slant: how far the drag has carried the shapes
    QByteArray m_pasted;         // what was last copied or pasted...
    int m_pastes = 0;            // ...and how many steps along its next copy goes

    Badge m_badge = Badge::None; // what a press would do here, shown beside the pointer
    QPointF m_hover;
};

void SelectTool::deactivate()
{
    select({});
    m_badge = Badge::None;
}

sel::Grab SelectTool::grabOn(int layer, int shape, QPointF point) const
{
    const Stroke &s = doc->drawing(layer, doc->current())[shape];
    return sel::grabAt(s.path, point, reach() + (s.fill ? 0 : s.width / 2));
}

void SelectTool::select(QVector<int> shapes)
{
    std::sort(shapes.begin(), shapes.end());
    const bool fresh = !shapes.isEmpty() && shapes != m_selected;
    m_selected = shapes;
    m_sliding = false;
    m_filling = false;
    m_nudging = false;
    m_handle = NoHandle;
    m_knob = Knob::None;
    if (fresh)
        emit canvas->acted("select");
    emit canvas->selectionChanged();
}

// What you see is what you pick: the topmost shape on any layer that is showing and not locked.
SelectTool::Hit SelectTool::hitAt(QPointF point) const
{
    for (int l = doc->layerCount() - 1; l >= 0; --l) {
        const Layer &layer = doc->layers()[l];
        if (!layer.visible || layer.locked)
            continue;
        const int shape = sel::shapeAt(doc->drawing(l, doc->current()), point, reach());
        if (shape >= 0)
            return {l, shape};
    }
    return {};
}

void SelectTool::goToLayer(int layer)
{
    select({});
    doc->setCurrentLayer(layer);
    emit canvas->notice(QString("Now on the layer \"%1\".").arg(doc->layers()[layer].name));
}

// A beginner who clicks a shape on a locked layer is told why nothing was picked.
void SelectTool::explainLocked(QPointF point) const
{
    for (int l = doc->layerCount() - 1; l >= 0; --l) {
        const Layer &layer = doc->layers()[l];
        if (layer.visible && layer.locked
            && sel::shapeAt(doc->drawing(l, doc->current()), point, reach()) >= 0) {
            emit canvas->notice(QString("That shape is on the layer \"%1\", which is locked. Unlock it to change it.")
                                    .arg(layer.name));
            return;
        }
    }
}

bool SelectTool::press(const Pointer &p)
{
    m_press = p;
    m_moved = false;
    m_badge = Badge::None;
    m_shape = -1;
    m_carried = QTransform();
    m_knob = knobAt(p.doc);
    if (m_knob != Knob::None) {
        m_handle = NoHandle;
        m_startBox = pickedBox();
        m_gesture = m_knob == Knob::Turn ? Gesture::Turn : Gesture::Slant;
        return true;
    }
    m_gesture = Gesture::Box;
    m_handle = handleAt(p.doc);
    if (m_handle != NoHandle) {
        m_gesture = Gesture::Scale;
        return true;
    }
    const Hit hit = hitAt(p.doc);
    if (hit.layer < 0)
        return true;
    if (hit.layer != doc->currentLayer()) {
        if ((p.mods & Qt::ShiftModifier) && !m_selected.isEmpty()) {
            emit canvas->notice("Shapes on different layers can't be picked together.");
            m_gesture = Gesture::None;
            return true;
        }
        goToLayer(hit.layer);
    }
    m_shape = hit.shape;
    if (p.mods & Qt::ShiftModifier) {
        QVector<int> shapes = m_selected;
        if (!shapes.removeOne(m_shape))
            shapes.append(m_shape);
        select(shapes);
        m_gesture = m_selected.contains(m_shape) ? Gesture::Move : Gesture::None;
    } else if (m_selected.contains(m_shape)) {
        m_gesture = Gesture::Move;
    } else if (m_grab = grabOn(hit.layer, m_shape, p.doc);
               m_grab.kind != sel::Grab::None && !drawing()[m_shape].words && !drawing()[m_shape].isInstance()) {
        m_gesture = Gesture::Reshape;
    } else {                     // the inside of a fill, or typed words: pick it up and carry it in one go
        select({m_shape});
        m_gesture = Gesture::Move;
    }
    return true;
}

// Turns about the middle of what is picked. Shift goes in even steps.
void SelectTool::turnTo(const Pointer &p)
{
    const QPointF middle = sel::bounds(m_before, m_selected).center();
    const auto angle = [middle](QPointF at) { return std::atan2(at.y() - middle.y(), at.x() - middle.x()); };
    double degrees = std::remainder(qRadiansToDegrees(angle(p.doc) - angle(m_press.doc)), 360.0);
    if (p.mods & Qt::ShiftModifier)
        degrees = std::round(degrees / Step) * Step;
    m_carried = QTransform::fromTranslate(-middle.x(), -middle.y()) * QTransform().rotate(degrees)
                * QTransform::fromTranslate(middle.x(), middle.y());
    doc->strokes() = sel::mapped(m_before, m_selected, m_carried);
    emit canvas->notice(QString("Turned %1 degrees.").arg(qRound(degrees)));
}

// Leans what is picked over: the bottom knob slides the bottom edge while the top stays, the side knob
// slides the left edge while the right stays.
void SelectTool::slantTo(const Pointer &p)
{
    const QRectF bounds = sel::bounds(m_before, m_selected);
    const QPointF by = p.doc - m_press.doc;
    const bool across = m_knob == Knob::SlantAcross;
    const QPointF fixed = across ? bounds.topLeft() : bounds.topRight();
    const double lean = qBound(-10.0, across ? by.x() / bounds.height() : -by.y() / bounds.width(), 10.0);
    m_carried = QTransform::fromTranslate(-fixed.x(), -fixed.y())
                * QTransform().shear(across ? lean : 0, across ? 0 : lean)
                * QTransform::fromTranslate(fixed.x(), fixed.y());
    doc->strokes() = sel::mapped(m_before, m_selected, m_carried);
}

void SelectTool::drag(const Pointer &p)
{
    const QPointF travel = p.screen - m_press.screen;
    if (!m_moved && std::hypot(travel.x(), travel.y()) < DragStart)
        return;
    if (!m_moved && m_gesture != Gesture::Box && m_gesture != Gesture::None) {
        doc->checkpoint();
        m_before = drawing();
    }
    m_moved = true;
    if (m_gesture == Gesture::Box)
        m_box = QRectF(m_press.doc, p.doc).normalized();
    else if (m_gesture == Gesture::Move)
        doc->strokes() = sel::moved(m_before, m_selected, p.doc - m_press.doc);
    else if (m_gesture == Gesture::Reshape)
        doc->strokes()[m_shape].path = sel::reshaped(m_before[m_shape].path, m_grab, p.doc);
    else if (m_gesture == Gesture::Scale)
        scaleTo(p);
    else if (m_gesture == Gesture::Turn)
        turnTo(p);
    else if (m_gesture == Gesture::Slant)
        slantTo(p);
}

// The squares on the box, each as 0, 0.5 or 1 across and down it. A selection with no width (or no
// height) cannot be stretched that way, so it gets no squares for it.
QVector<QPointF> SelectTool::handles() const
{
    QVector<QPointF> spots;
    if (m_selected.isEmpty() || !doc->canDraw())
        return spots;
    const QRectF bounds = sel::bounds(drawing(), m_selected);
    const bool wide = bounds.width() > 1e-9, tall = bounds.height() > 1e-9;
    for (double down : {0.0, 0.5, 1.0})
        for (double across : {0.0, 0.5, 1.0})
            if (QPointF(across, down) != NoHandle && (wide || across == 0.5) && (tall || down == 0.5))
                spots.append({across, down});
    return spots;
}

// The box drawn around what is picked, a little clear of it.
QRectF SelectTool::pickedBox() const
{
    const double pad = BoxPad * canvas->pixel();
    return sel::bounds(drawing(), m_selected).adjusted(-pad, -pad, pad, pad);
}

QPointF SelectTool::handleAt(QPointF point) const
{
    const double grip = (HandleSize / 2 + 2) * canvas->pixel();     // a little generous, they are small
    for (QPointF handle : handles()) {
        const QPointF off = spotOn(pickedBox(), handle) - point;
        if (std::max(std::abs(off.x()), std::abs(off.y())) <= grip)
            return handle;
    }
    return NoHandle;
}

// The dragged square follows the pointer while the opposite side of the selection stays where it is.
// Shift on a corner keeps the proportions.
void SelectTool::scaleTo(const Pointer &p)
{
    const QRectF bounds = sel::bounds(m_before, m_selected);
    const QPointF fixed = spotOn(bounds, QPointF(1, 1) - m_handle);
    const QPointF held = spotOn(bounds, m_handle), to = held + p.doc - m_press.doc;
    double sx = m_handle.x() == 0.5 ? 1 : (to.x() - fixed.x()) / (held.x() - fixed.x());
    double sy = m_handle.y() == 0.5 ? 1 : (to.y() - fixed.y()) / (held.y() - fixed.y());
    if ((p.mods & Qt::ShiftModifier) && m_handle.x() != 0.5 && m_handle.y() != 0.5) {
        const double both = std::max(std::abs(sx), std::abs(sy));
        sx = std::copysign(both, sx);
        sy = std::copysign(both, sy);
    }
    // Squeezed to nothing a shape could never be stretched out again, so a sliver is always kept.
    const auto kept = [](double s) { return std::copysign(std::max(std::abs(s), 0.01), s); };
    doc->strokes() = sel::scaled(m_before, m_selected, fixed, kept(sx), kept(sy));
}

void SelectTool::release(const Pointer &p)
{
    drag(p);
    const Gesture gesture = std::exchange(m_gesture, Gesture::None);
    const bool adding = m_press.mods & Qt::ShiftModifier;
    if (!m_moved) {              // a click: on empty page it lets go, on a shape it picks just that one
        if (gesture == Gesture::Box)
            explainLocked(p.doc);
        if ((gesture == Gesture::Box || gesture == Gesture::Move || gesture == Gesture::Reshape) && !adding)
            select(gesture == Gesture::Box ? QVector<int>() : QVector<int>{m_shape});
    } else if (gesture == Gesture::Box) {
        QVector<int> shapes;
        if (doc->canDraw())
            shapes = sel::shapesTouching(drawing(), m_box);
        // Nothing here on this layer: the box takes hold of the topmost layer that has something in it.
        for (int l = doc->layerCount() - 1; l >= 0 && shapes.isEmpty() && !adding; --l) {
            const Layer &layer = doc->layers()[l];
            if (l == doc->currentLayer() || !layer.visible || layer.locked)
                continue;
            shapes = sel::shapesTouching(doc->drawing(l, doc->current()), m_box);
            if (!shapes.isEmpty())
                goToLayer(l);
        }
        for (int i : m_selected)
            if (adding && !shapes.contains(i))
                shapes.append(i);
        select(shapes);
    } else if (gesture != Gesture::None) {
        if (gesture == Gesture::Reshape)                // only now, so that Esc could still bring it back
            select({});
        if (sameFrame(m_before, drawing())) {           // dragged back to where it started
            doc->dropCheckpoint();
        } else {
            commitOwn();
            emit canvas->acted(gesture == Gesture::Move    ? "move"
                               : gesture == Gesture::Scale ? "scale"
                               : gesture == Gesture::Turn  ? "turn"
                               : gesture == Gesture::Slant ? "slant"
                                                           : "bend");
        }
    }
}

void SelectTool::cancel()
{
    if (m_moved && m_gesture != Gesture::Box && m_gesture != Gesture::None) {
        doc->restoreCheckpoint();
        doc->dropCheckpoint();
    }
    m_gesture = Gesture::None;
}

// Where a knob sits, a little way off the box. False when there is none: nothing picked, or a selection
// with no height (or width) to lean.
bool SelectTool::knobSpot(Knob knob, QPointF *at) const
{
    if (m_selected.isEmpty() || !doc->canDraw() || knob == Knob::None)
        return false;
    const QRectF bounds = sel::bounds(drawing(), m_selected), box = pickedBox();
    const double px = canvas->pixel();
    if (knob == Knob::Turn) {
        *at = {box.center().x(), box.top() - TurnOut * px};
        if (canvas->toScreen(*at).y() < KnobGrip)      // off the top of the window: underneath instead
            *at = {box.center().x(), box.bottom() + (SlantOut + TurnOut) * px};
        return true;
    }
    if (knob == Knob::SlantAcross) {
        *at = {box.center().x(), box.bottom() + SlantOut * px};
        return bounds.height() > 1e-9;
    }
    *at = {box.left() - SlantOut * px, box.center().y()};
    return bounds.width() > 1e-9;
}

SelectTool::Knob SelectTool::knobAt(QPointF point) const
{
    for (Knob knob : {Knob::Turn, Knob::SlantAcross, Knob::SlantDown}) {
        QPointF at;
        if (knobSpot(knob, &at) && std::hypot(at.x() - point.x(), at.y() - point.y()) <= KnobGrip * canvas->pixel())
            return knob;
    }
    return Knob::None;
}

QCursor SelectTool::cursor() const
{
    if (m_knob == Knob::Turn)
        return m_turnCursor;
    if (m_knob == Knob::SlantAcross)
        return Qt::SizeHorCursor;
    if (m_knob == Knob::SlantDown)
        return Qt::SizeVerCursor;
    if (m_handle == NoHandle)
        return Qt::ArrowCursor;
    if (m_handle.x() == 0.5)
        return Qt::SizeVerCursor;
    if (m_handle.y() == 0.5)
        return Qt::SizeHorCursor;
    return m_handle.x() == m_handle.y() ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor;
}

void SelectTool::hover(const Pointer &p)
{
    const Knob knob = knobAt(p.doc);
    if (knob != m_knob && knob != Knob::None)
        emit canvas->notice(knob == Knob::Turn ? "Drag to turn. Hold Shift to turn in even steps."
                                               : "Drag to slant.");
    m_knob = knob;
    m_handle = knob == Knob::None ? handleAt(p.doc) : NoHandle;
    const Hit hit = knob == Knob::None && m_handle == NoHandle ? hitAt(p.doc) : Hit();
    Badge badge = hit.layer < 0 ? Badge::None : Badge::Move;
    // Words and symbols move as a whole, so they never offer to bend.
    const Stroke *under = hit.layer < 0 ? nullptr : &doc->drawing(hit.layer, doc->current())[hit.shape];
    if (under && !under->words && !under->isInstance()
        && !(hit.layer == doc->currentLayer() && m_selected.contains(hit.shape))) {
        const sel::Grab::Kind kind = grabOn(hit.layer, hit.shape, p.doc).kind;
        if (kind != sel::Grab::None)
            badge = kind == sel::Grab::Bend ? Badge::Bend : Badge::Corner;
    }
    m_badge = badge;
    m_hover = p.screen;
}

// With something picked these keys act on it; otherwise they stay menu shortcuts (the arrows step
// through frames). Cut, copy, paste and the like arrive from the Edit menu as commands.
bool SelectTool::wantsKey(const QKeyEvent *e) const
{
    if (e->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
        return false;
    switch (e->key()) {
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
    case Qt::Key_Escape:
    case Qt::Key_Left:
    case Qt::Key_Right:
    case Qt::Key_Up:
    case Qt::Key_Down:
        return !m_selected.isEmpty();
    default:
        return false;
    }
}

bool SelectTool::key(QKeyEvent *e)
{
    if (!wantsKey(e))
        return false;
    const double step = (e->modifiers() & Qt::ShiftModifier ? 10 : 1) * canvas->pixel();
    switch (e->key()) {
    case Qt::Key_Escape:
        select({});
        return true;
    case Qt::Key_Left:
        return nudge({-step, 0}, e->isAutoRepeat());
    case Qt::Key_Right:
        return nudge({step, 0}, e->isAutoRepeat());
    case Qt::Key_Up:
        return nudge({0, -step}, e->isAutoRepeat());
    case Qt::Key_Down:
        return nudge({0, step}, e->isAutoRepeat());
    default:
        return command("delete");
    }
}

bool SelectTool::command(const QString &name)
{
    if (!doc->canDraw()) {
        if (name == "paste")
            emit canvas->notice("This layer is locked or hidden, so nothing can be pasted here.");
        return false;
    }
    if (name == "selectall") {
        QVector<int> all(drawing().size());
        std::iota(all.begin(), all.end(), 0);
        select(all);
    } else if (name == "paste") {
        return paste(QGuiApplication::clipboard()->mimeData());
    } else if (m_selected.isEmpty()) {
        return false;
    } else if (name == "copy") {
        copy();
    } else if (name == "cut") {
        copy();
        removePicked();
    } else if (name == "delete") {
        removePicked();
    } else if (name == "duplicate") {
        add(shifted(picked()));
    } else {
        return false;
    }
    return true;
}

void SelectTool::copy()
{
    QMimeData *data = clip::pack(*doc, picked());
    m_pasted = data->data(clip::ShapesType);
    m_pastes = 0;
    QGuiApplication::clipboard()->setMimeData(data);
}

// Shapes from Driftline (this one or another) come back as shapes; a picture from another program becomes a
// box filled with it, in the middle of what can be seen of the page.
bool SelectTool::paste(const QMimeData *data)
{
    Frame shapes;
    QVector<Symbol> symbols;
    if (data && data->hasFormat(clip::ShapesType)) {
        const QByteArray bytes = data->data(clip::ShapesType);
        if (!Document::unpack(bytes, &shapes, &symbols) || shapes.isEmpty()) {
            emit canvas->notice("What was copied couldn't be read.");
            return false;
        }
        if (bytes != m_pasted) {            // copied somewhere else: start counting steps afresh
            m_pasted = bytes;
            m_pastes = 0;
        }
        const double step = CopyShift * canvas->pixel() * ++m_pastes;   // never hiding the last
        for (Stroke &s : shapes)
            s = transformed(s, QTransform::fromTranslate(step, step));
        const int first = drawing().size();
        m_own = true;
        const int count = doc->pasteShapes(shapes, symbols);
        m_own = false;
        if (!count) {
            emit canvas->notice("That copy's symbol is not in this drawing, so it can't be pasted.");
            return true;
        }
        QVector<int> added(count);
        std::iota(added.begin(), added.end(), first);
        select(added);
        return true;
    }
    const QRectF page(QPointF(0, 0), doc->page);
    const QRectF seen = page.intersected(QRectF(canvas->toDoc({0, 0}),
                                                canvas->toDoc(QPointF(canvas->width(), canvas->height()))));
    return addPictures(data, (seen.isEmpty() ? page : seen).center());
}

bool SelectTool::addPictures(const QMimeData *data, QPointF centre)
{
    QString problem;
    const QVector<QImage> images = clip::pictures(data, &problem);
    Frame shapes;
    for (int i = 0; i < images.size(); ++i) {
        const double step = CopyShift * canvas->pixel() * i;
        shapes.append(clip::pictureShape(images[i], centre + QPointF(step, step), doc->page));
    }
    if (!shapes.isEmpty()) {
        doc->sharePictures(&shapes);
        add(shapes);
        emit canvas->acted("picture");
    }
    if (!problem.isEmpty())
        emit canvas->notice(problem);
    else if (shapes.isEmpty())
        emit canvas->notice("There is nothing to paste. Copy a shape or a picture first.");
    return !shapes.isEmpty();
}

bool SelectTool::drop(const QMimeData *data, QPointF at) { return addPictures(data, at); }

Frame SelectTool::picked() const
{
    Frame shapes;
    for (int i : m_selected)
        shapes.append(drawing()[i]);
    return shapes;
}

Frame SelectTool::shifted(const Frame &shapes) const
{
    QVector<int> all(shapes.size());
    std::iota(all.begin(), all.end(), 0);
    const double step = CopyShift * canvas->pixel();
    return sel::moved(shapes, all, {step, step});
}

// Our own changes keep the selection; anyone else's drop it (see documentChanged).
void SelectTool::commitOwn()
{
    m_sliding = false;
    m_filling = false;
    m_nudging = false;
    m_own = true;
    doc->commit();
    m_own = false;
}

void SelectTool::add(const Frame &shapes)
{
    const int first = drawing().size();
    doc->checkpoint();
    doc->strokes() += shapes;
    commitOwn();
    QVector<int> added(shapes.size());
    std::iota(added.begin(), added.end(), first);
    select(added);
}

void SelectTool::removePicked()
{
    const QVector<int> gone = std::exchange(m_selected, {});
    doc->checkpoint();
    for (int i = gone.size() - 1; i >= 0; --i)
        doc->strokes().removeAt(gone[i]);
    doc->commit();
}

bool SelectTool::nudge(QPointF by, bool join)
{
    if (!(join && m_nudging))
        doc->checkpoint();
    doc->strokes() = sel::moved(drawing(), m_selected, by);
    commitOwn();
    m_nudging = true;
    emit canvas->acted("move");
    return true;
}

void SelectTool::documentChanged()
{
    if (m_own)
        return;
    select({});
    m_badge = Badge::None;
}

// Picked shapes take on a colour or thickness as soon as it is chosen: lines the line colour and
// thickness, fills the fill colour (a plain colour then replaces a gradient or picture).
void SelectTool::settingsChanged()
{
    const ToolSettings was = std::exchange(m_seen, canvas->settings);
    // Choosing the colour a button already shows counts too: what is picked may be another colour.
    const bool line = was.color != m_seen.color || canvas->colorChosen == 'L';
    const bool fill = was.fillColor != m_seen.fillColor || canvas->colorChosen == 'F';
    const bool width = was.width != m_seen.width;
    if (m_selected.isEmpty() || !doc->canDraw())
        return;
    Frame shapes = drawing();
    for (int i : m_selected) {
        Stroke &s = shapes[i];
        if (s.isInstance())
            continue;                   // a placed symbol keeps the colours it was drawn with
        if (s.fill && fill) {
            s.color = m_seen.fillColor;
            s.brush = QBrush();
        } else if (!s.fill) {
            s.color = line ? m_seen.color : s.color;
            s.width = width ? m_seen.width : s.width;
            if (line)
                s.brush = QBrush();     // a plain colour replaces a gradient or picture line
        }
    }
    if (sameFrame(shapes, drawing()))
        return;
    // Dragging the thickness slider sends many small changes; together they are one undo step.
    const bool joins = width && m_sliding;
    if (!joins)
        doc->checkpoint();
    doc->strokes() = shapes;
    commitOwn();
    m_sliding = width;
}

void SelectTool::applyFill(bool join)
{
    if (m_selected.isEmpty() || !doc->canDraw())
        return;
    const ToolSettings &set = canvas->settings;
    Frame shapes = drawing();
    for (int i : m_selected) {
        Stroke &s = shapes[i];
        if (!s.fill || s.isInstance())
            continue;
        s.brush = set.fillStyle.brush(s.path.boundingRect());
        if (set.fillStyle.kind == FillStyle::Plain)
            s.color = set.fillColor;
    }
    if (sameFrame(shapes, drawing()))
        return;
    const bool joins = join && m_filling;
    if (!joins)
        doc->checkpoint();
    doc->strokes() = shapes;
    commitOwn();
    m_filling = true;
}

void SelectTool::paint(QPainter &p, const QRectF &)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setBrush(Qt::NoBrush);
    const Frame &frame = drawing();
    // With a great many picked, tracing each on every mouse move drags; the box says enough.
    const bool trace = m_selected.size() <= 300;
    for (int i : trace ? m_selected : QVector<int>()) {
        p.setPen(thin(Qt::white, 3));        // a pale edge first, so the dashes show on dark shapes too
        p.drawPath(frame[i].path);
        p.setPen(thin(Teal, 1.5, Qt::DashLine));
        p.drawPath(frame[i].path);
    }
    const bool carrying = m_moved && (m_gesture == Gesture::Turn || m_gesture == Gesture::Slant);
    if (carrying) {                              // the box itself turns or leans with the drag
        p.setPen(thin(Teal, 1));
        p.drawPolygon(m_carried.map(QPolygonF(m_startBox)));
    } else if (!m_selected.isEmpty()) {
        const double half = HandleSize / 2 * canvas->pixel();
        p.setPen(thin(QColor(0, 150, 150, 90), 1));
        p.drawRect(pickedBox());
        p.setPen(thin(Teal, 1.2));
        p.setBrush(Qt::white);
        for (QPointF handle : handles()) {
            const QPointF at = spotOn(pickedBox(), handle);
            p.drawRect(QRectF(at.x() - half, at.y() - half, 2 * half, 2 * half));
        }
        const double px = canvas->pixel();
        QPointF at;
        if (knobSpot(Knob::Turn, &at)) {         // a round knob on a stalk, with a curved arrow in it
            const QRectF box = pickedBox();
            const bool above = at.y() < box.top();
            p.drawLine(QPointF(at.x(), above ? box.top() - half : box.bottom() + half),
                       QPointF(at.x(), at.y() + (above ? 7 : -7) * px));
            p.drawEllipse(at, 7 * px, 7 * px);
            p.strokePath(curvedArrow(at, 3.5 * px), thin(Ink, 1.2));
        }
        if (knobSpot(Knob::SlantAcross, &at))    // leaning boxes, showing which way each one slides
            p.drawPolygon(QPolygonF{at + QPointF(-4, -4) * px, at + QPointF(9, -4) * px, at + QPointF(4, 4) * px,
                                    at + QPointF(-9, 4) * px});
        if (knobSpot(Knob::SlantDown, &at))
            p.drawPolygon(QPolygonF{at + QPointF(-4, -9) * px, at + QPointF(4, -4) * px, at + QPointF(4, 9) * px,
                                    at + QPointF(-4, 4) * px});
        p.setBrush(Qt::NoBrush);
    }
    if (m_gesture == Gesture::Box && m_moved) {
        p.setPen(thin(Teal, 1, Qt::DashLine));
        p.setBrush(QColor(0, 150, 150, 28));
        p.drawRect(m_box);
    }
    p.restore();
}

void SelectTool::paintScreen(QPainter &p)
{
    if (m_badge == Badge::None)
        return;
    QPainterPath mark;
    if (m_badge == Badge::Bend) {                    // a little arc
        mark.moveTo(1, 12);
        mark.quadTo(7, -6, 13, 12);
    } else if (m_badge == Badge::Corner) {           // a little right angle
        mark.moveTo(2, 1);
        mark.lineTo(2, 12);
        mark.lineTo(13, 12);
    } else {                                         // a four-way arrow
        QPainterPath arm;
        arm.moveTo(0, 0);
        arm.lineTo(0, -7);
        arm.moveTo(-2.5, -4.5);
        arm.lineTo(0, -7);
        arm.lineTo(2.5, -4.5);
        for (int quarter = 0; quarter < 4; ++quarter)
            mark.addPath(QTransform().translate(7, 7).rotate(90 * quarter).map(arm));
    }
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(m_hover + QPointF(14, 16));
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(Qt::white, 4.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPath(mark);
    p.setPen(QPen(Ink, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPath(mark);
    p.restore();
}

} // namespace

CanvasTool *makeSelectTool(Canvas *canvas) { return new SelectTool(canvas); }

void sel::endSlide(Canvas *canvas)
{
    static_cast<SelectTool *>(canvas->toolObject(Tool::Select))->endSlide();
}

void sel::setFill(Canvas *canvas, bool join)
{
    if (canvas->tool() == Tool::Select)
        static_cast<SelectTool *>(canvas->toolObject(Tool::Select))->applyFill(join);
}

QVector<int> sel::selection(const Canvas *canvas)
{
    return static_cast<const SelectTool *>(canvas->toolObject(Tool::Select))->selected();
}

void sel::select(Canvas *canvas, const QVector<int> &shapes)
{
    if (canvas->tool() != Tool::Select)
        return;
    static_cast<SelectTool *>(canvas->toolObject(Tool::Select))->pick(shapes);
    canvas->update();
}
