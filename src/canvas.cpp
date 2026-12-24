#include "canvas.h"

#include "clipboard.h"
#include "render.h"
#include "selection.h"
#include "tween.h"

#include <QDropEvent>
#include <QKeyEvent>
#include <QPainter>
#include <QSettings>
#include <QTabletEvent>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace {

double dist(QPointF a, QPointF b) { return std::hypot(a.x() - b.x(), a.y() - b.y()); }

// n points evenly spaced along a polyline, so two lines can be blended point by point.
geo::Poly spread(const geo::Poly &p, int n)
{
    geo::Poly out;
    const double total = geo::polyLength(p);
    int seg = 1;
    double walked = 0;
    for (int i = 0; i < n; ++i) {
        const double want = total * i / (n - 1);
        while (seg < p.size() - 1 && walked + dist(p[seg - 1], p[seg]) < want) {
            walked += dist(p[seg - 1], p[seg]);
            ++seg;
        }
        const double d = dist(p[seg - 1], p[seg]);
        const double t = d > 0 ? qBound(0.0, (want - walked) / d, 1.0) : 0;
        out.append(p[seg - 1] + (p[seg] - p[seg - 1]) * t);
    }
    return out;
}

Qt::KeyboardModifier modifierOf(int key)
{
    switch (key) {
    case Qt::Key_Shift: return Qt::ShiftModifier;
    case Qt::Key_Control: return Qt::ControlModifier;
    case Qt::Key_Alt: return Qt::AltModifier;
    default: return Qt::NoModifier;
    }
}

} // namespace

Canvas::Canvas(Document *doc, QWidget *parent) : QWidget(parent), m_doc(doc)
{
    for (const ToolInfo &info : toolList()) {
        Q_ASSERT(size_t(info.tool) == m_tools.size());      // the list is in the order of the Tool enum
        m_tools.emplace_back(info.make(this));
    }
    bool number = false;
    const int firmness = QSettings().value("pen/firmness").toInt(&number);
    if (number)
        settings.penFirmness = qBound(0, firmness, 100);
    setMouseTracking(true);
    setAcceptDrops(true);       // pictures dragged in from other programs
    // Without this a hovering pen sends no tablet events, only the mouse events Qt makes from them, and a
    // pen turned round would pass for a mouse until it touched.
    setTabletTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(320, 240);
    m_settle.setStartValue(0.0);
    m_settle.setEndValue(1.0);
    m_settle.setDuration(220);
    m_settle.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_settle, &QVariantAnimation::valueChanged, this, qOverload<>(&QWidget::update));
    connect(&m_settle, &QVariantAnimation::finished, this, [this] {
        m_settleStroke = -1;
        update();
    });
    m_play.setTimerType(Qt::PreciseTimer);
    connect(&m_play, &QTimer::timeout, this, &Canvas::advance);
    connect(doc, &Document::changed, this, [this] {
        if (isPlaying()) {
            if (m_doc->fps() != m_clockFps)
                restartClock();
            m_playFrame = std::min(m_playFrame, m_doc->frameCount() - 1);
            if (m_doc->frameCount() < 2)     // a new drawing took its place: one frame cannot play
                stopPlayback();
        }
        stopSettling();
        active()->documentChanged();
        update();
    });
    updateCursor();
}

Canvas::~Canvas() = default;

void Canvas::setTool(Tool tool)
{
    cancelDrag();
    if (tool != m_tool) {
        active()->deactivate();
        m_previousTool = m_tool;
        m_tool = tool;
        active()->activate();
    }
    updateCursor();
    update();
    emit toolChanged(m_tool);
}

void Canvas::usePreviousTool() { setTool(m_previousTool); }

bool Canvas::command(const QString &name)
{
    if (isPlaying() || m_drag != Drag::None)
        return false;
    const bool done = active()->command(name);
    updateCursor();
    update();
    return done;
}

void Canvas::setLineColor(const QColor &color)
{
    settings.color = color;
    settings.shapeLine = true;
    colorChosen = 'L';
    settingsEdited();
    colorChosen = 0;
    emit settingsChanged();
}

void Canvas::setFillColor(const QColor &color)
{
    settings.fillColor = color;
    settings.shapeFill = true;
    settings.fillStyle.kind = FillStyle::Plain;      // picking one colour means one colour
    colorChosen = 'F';
    settingsEdited();
    sel::setFill(this, false);      // also when it is the colour already chosen, but the picked shape is blended
    colorChosen = 0;
    emit settingsChanged();
}

void Canvas::settingsEdited()
{
    active()->settingsChanged();
    update();
}

Pointer Canvas::pointerAt(QPointF screen, Qt::KeyboardModifiers mods)
{
    Pointer p;
    p.screen = screen;
    p.doc = toDoc(screen);
    p.pen = m_penDown;
    // Firmness bends the pressure curve: from p^(1/4) (a feather touch is enough) to p^4 (press hard).
    p.pressure = m_penDown ? std::pow(m_penPressure, std::exp2((settings.penFirmness - 50) / 25.0)) : 1;
    p.tilt = m_penDown ? m_penTilt : QPointF();
    p.mods = mods;
    return p;
}

void Canvas::setOnion(const OnionSkin &onion)
{
    const bool turnedOn = onion.on && !m_onion.on;
    m_onion = onion;
    update();
    if (turnedOn)
        emit acted("onion");
}

void Canvas::updateCursor()
{
    if (m_drag == Drag::Pan)
        setCursor(Qt::ClosedHandCursor);
    else if (m_spaceHeld)
        setCursor(Qt::OpenHandCursor);
    else
        setCursor(pointing()->cursor());
}

// ---------- view ----------

void Canvas::zoomAt(QPointF screen, double factor)
{
    const QPointF anchor = toDoc(screen);
    const double before = m_zoom;
    m_zoom = qBound(MinZoom, m_zoom * factor, MaxZoom);
    m_offset = screen - anchor * m_zoom;
    m_userView = true;
    m_pointer.doc = toDoc(m_pointer.screen);
    if (m_zoom != before) {
        if (m_drag == Drag::Tool)
            pointing()->drag(m_pointer);
        emit zoomChanged(m_zoom);
        emit acted("zoom");
    }
    update();
}

void Canvas::zoomBy(double factor) { zoomAt(QPointF(width() / 2.0, height() / 2.0), factor); }

void Canvas::setZoom(double zoom) { zoomBy(zoom / m_zoom); }

void Canvas::fitPage()
{
    const QSizeF page = m_doc->page;
    m_zoom = qBound(MinZoom, std::min((width() - 40) / page.width(), (height() - 40) / page.height()), MaxZoom);
    m_offset = QPointF((width() - page.width() * m_zoom) / 2, (height() - page.height() * m_zoom) / 2);
    m_userView = false;
    emit zoomChanged(m_zoom);
    update();
}

void Canvas::resizeEvent(QResizeEvent *)
{
    if (!m_userView)
        fitPage();
}

// ---------- painting ----------

void Canvas::paintFrame(QPainter &painter, const Frame &frame, const QRectF &visible, const QColor &tint,
                        double minWidth, const QVector<Symbol> &symbols)
{
    paintShapes(painter, frame, visible, symbols, tint, minWidth);
}

// Everything that makes up the picture of the drawing, bottom first.
QVector<Canvas::Item> Canvas::scene() const
{
    QVector<Item> items;
    for (int l = 0; l < m_doc->layerCount(); ++l) {
        const Layer &layer = m_doc->layers()[l];
        if (!layer.visible)
            continue;
        const bool mine = l == m_doc->currentLayer();
        // Onion skin: this layer's neighbouring frames underneath, red for earlier and blue for later.
        if (mine && m_onion.on && !isPlaying() && !layer.still) {
            for (int side : {-1, 1}) {
                const int reach = side < 0 ? m_onion.before : m_onion.after;
                for (int step = reach; step >= 1; --step) {
                    const int i = m_doc->current() + side * step;
                    if (i < 0 || i >= m_doc->frameCount())
                        continue;
                    QColor tint = side < 0 ? QColor(226, 74, 60) : QColor(40, 120, 230);
                    tint.setAlphaF(0.45f / step);
                    items.append({m_doc->drawing(l, i), tint});
                }
            }
        }
        // Onion skin also shows the way a glide goes: a few in-between places, closer together where it is slow.
        if (mine && m_onion.on && !isPlaying()) {
            for (int side : {-1, 1}) {
                const int from = m_doc->current() - (side < 0 ? 1 : 0);
                if ((side < 0 ? m_onion.before : m_onion.after) < 1 || from < 0 || !glides(*m_doc, l, from))
                    continue;
                QColor tint = side < 0 ? QColor(226, 74, 60) : QColor(40, 120, 230);
                tint.setAlphaF(0.2f);
                for (double part : {0.25, 0.5, 0.75})
                    items.append({between(m_doc->drawing(l, from), m_doc->drawing(l, from + 1),
                                          eased(part, m_doc->tween(l, from).ease)), tint});
            }
        }
        Frame frame = isPlaying() ? drawingAt(*m_doc, l, m_playFrame, m_doc->hold(m_playFrame) - m_ticksLeft)
                                  : m_doc->drawing(l, shownFrame());
        // A line that is still settling is painted on its own, on top (see paintEvent).
        if (mine && isSettling() && m_settleStroke < frame.size())
            frame.removeAt(m_settleStroke);
        items.append({frame, QColor()});
    }
    return items;
}

void Canvas::paintScene(QPainter &p, const QVector<Item> &items) const
{
    p.fillRect(rect(), QColor(204, 208, 214));
    p.setRenderHint(QPainter::Antialiasing);

    // The page is intersected with the window in screen space so huge zooms stay exact.
    const QRectF page(toScreen(QPointF(0, 0)), m_doc->page * m_zoom);
    p.fillRect(page.intersected(QRectF(rect()).adjusted(-4, -4, 4, 4)), m_doc->background);

    p.translate(m_offset);
    p.scale(m_zoom, m_zoom);
    const QRectF visible(toDoc(QPointF(0, 0)), toDoc(QPointF(width(), height())));
    for (const Item &item : items)
        paintFrame(p, item.frame, visible, item.tint, 0, m_doc->symbols());
}

// Comparing drawings is quick: shapes that were not touched share their data with the copy kept here.
bool Canvas::cacheHolds(const QVector<Item> &items) const
{
    if (m_cache.isNull() || m_cacheSize != size() || m_cache.devicePixelRatio() != devicePixelRatioF()
        || m_cacheZoom != m_zoom || m_cacheOffset != m_offset || m_cachePage != m_doc->page
        || m_cacheBackground != m_doc->background || m_cacheItems.size() != items.size()
        || m_cacheSymbols.constData() != m_doc->symbols().constData())
        return false;
    for (int i = 0; i < items.size(); ++i)
        if (items[i].tint != m_cacheItems[i].tint || !sameFrame(items[i].frame, m_cacheItems[i].frame))
            return false;
    return true;
}

void Canvas::paintEvent(QPaintEvent *)
{
    if (size().isEmpty())
        return;
    const QVector<Item> items = scene();
    if (!cacheHolds(items)) {
        m_cache = QPixmap(size() * devicePixelRatioF());
        m_cache.setDevicePixelRatio(devicePixelRatioF());
        QPainter fresh(&m_cache);
        paintScene(fresh, items);
        m_cacheItems = items;
        m_cacheSymbols = m_doc->symbols();
        m_cacheSize = size();
        m_cacheZoom = m_zoom;
        m_cacheOffset = m_offset;
        m_cachePage = m_doc->page;
        m_cacheBackground = m_doc->background;
    }
    QPainter p(this);
    p.drawPixmap(0, 0, m_cache);
    p.setRenderHint(QPainter::Antialiasing);

    p.save();
    p.translate(m_offset);
    p.scale(m_zoom, m_zoom);
    const QRectF visible(toDoc(QPointF(0, 0)), toDoc(QPointF(width(), height())));
    const Frame &current = std::as_const(*m_doc).strokes();
    if (isSettling() && m_settleStroke < current.size()) {
        const double t = m_settle.currentValue().toDouble();
        QPainterPath blend;
        for (int k = 0; k < m_settleFrom.size(); ++k) {
            const QPointF q = m_settleFrom[k] * (1 - t) + m_settleTo[k] * t;
            k ? blend.lineTo(q) : blend.moveTo(q);
        }
        const Stroke &moving = current[m_settleStroke];
        p.strokePath(blend, linePen(moving));
    }
    if (!isPlaying())
        active()->paint(p, visible);
    p.restore();

    if (!isPlaying() && !m_spaceHeld) {
        p.save();
        pointing()->paintScreen(p);
        p.restore();
    }
    if (isPlaying()) {
        p.setPen(QColor(90, 96, 108));
        p.drawText(rect().adjusted(12, 8, -12, -8), Qt::AlignTop | Qt::AlignLeft,
                   QString("\u25B6 Playing frame %1 of %2").arg(m_playFrame + 1).arg(m_doc->frameCount()));
    }
    if (m_doc->isBlank() && m_drag == Drag::None && !isPlaying()) {
        p.setPen(QColor(150, 155, 165));
        QFont f = p.font();
        f.setPointSize(13);
        p.setFont(f);
        p.drawText(rect(), Qt::AlignCenter,
                   "Your page is empty.\nHold the mouse button and drag to draw.\n"
                   "Want a guided start? Help \u2192 Tutorial");
    }
}

// ---------- input ----------

void Canvas::mousePressEvent(QMouseEvent *e)
{
    setFocus();
    if (m_drag != Drag::None)
        return;
    if (isPlaying() && e->button() == Qt::LeftButton && !m_spaceHeld) {
        stopPlayback();
        return;
    }
    notePointerSource();
    stopSettling();
    m_button = e->button();
    m_lastScreen = e->position();
    m_pointer = pointerAt(e->position(), e->modifiers());

    if (e->button() == Qt::MiddleButton || (e->button() == Qt::LeftButton && m_spaceHeld)) {
        m_drag = Drag::Pan;
    } else if (e->button() == Qt::LeftButton && !m_doc->canDraw() && !pointing()->worksOnLockedLayers()) {
        emit notice(m_doc->layers()[m_doc->currentLayer()].locked
                        ? "This layer is locked. Unlock it, or pick another layer, to draw."
                        : "This layer is hidden. Show it, or pick another layer, to draw.");
    } else if (e->button() == Qt::LeftButton) {
        // A tool may switch to another tool while handling the press; then no drag follows.
        CanvasTool *tool = pointing();
        if (penBorrowsEraser())
            active()->deactivate();      // shapes may go, so the chosen tool lets go of what it had picked
        if (tool->press(m_pointer) && tool == pointing())
            m_drag = Drag::Tool;
    }
    updateCursor();
    update();
}

void Canvas::mouseMoveEvent(QMouseEvent *e)
{
    const QPointF screen = e->position();
    if (m_drag == Drag::None)
        notePointerSource();
    m_penEvent = false;
    m_pointer = pointerAt(screen, e->modifiers());
    switch (m_drag) {
    case Drag::Tool:
        pointing()->drag(m_pointer);
        break;
    case Drag::Pan:
        m_offset += screen - m_lastScreen;
        m_userView = true;
        break;
    case Drag::None:
        if (!isPlaying())
            pointing()->hover(m_pointer);
        break;
    }
    m_lastScreen = screen;
    updateCursor();
    update();
}

void Canvas::mouseReleaseEvent(QMouseEvent *e)
{
    m_penEvent = false;
    if (m_drag == Drag::None)
        m_penDown = false;       // the press was turned down, or the drag was cancelled
    if (m_drag == Drag::None || e->button() != m_button)
        return;
    const Drag drag = m_drag;
    m_drag = Drag::None;
    m_pointer = pointerAt(e->position(), e->modifiers());
    if (drag == Drag::Tool) {
        pointing()->release(m_pointer);
        if (penBorrowsEraser())
            active()->activate();
    } else {
        emit acted("pan");
    }
    m_penDown = false;
    updateCursor();
    update();
}

void Canvas::tabletEvent(QTabletEvent *e)
{
    // Remember what only a pen can tell, then let Qt turn the event into the mouse event the tools receive.
    m_penEvent = true;
    if (m_drag == Drag::None)        // which end of the pen it is stays settled for the whole drag
        m_eraserEnd = e->pointerType() == QPointingDevice::PointerType::Eraser;
    if (e->type() == QEvent::TabletPress)
        m_penDown = true;
    if (m_penDown && e->type() != QEvent::TabletRelease) {
        m_penPressure = qBound(0.0, double(e->pressure()), 1.0);
        m_penTilt = QPointF(e->xTilt(), e->yTilt());
    }
    e->ignore();
}

// A mouse event with no tablet event before it comes from a real mouse.
void Canvas::notePointerSource()
{
    if (!m_penEvent)
        m_penDown = m_eraserEnd = false;
    m_penEvent = false;
}

void Canvas::wheelEvent(QWheelEvent *e)
{
    if (e->modifiers() & Qt::ShiftModifier) {
        m_offset += QPointF(e->angleDelta().y() + e->angleDelta().x(), 0) / 2;
        // The page slid along under a pointer that stayed put: a drag in progress is now somewhere else on it.
        if (m_drag == Drag::Tool) {
            m_pointer = pointerAt(m_pointer.screen, m_pointer.mods);
            pointing()->drag(m_pointer);
        }
        m_userView = true;      // as with dragging the page: a resized window must not snap it back
        update();
    } else if (e->angleDelta().y() != 0) {
        zoomAt(e->position(), std::pow(1.0015, e->angleDelta().y()));
    } else if (e->angleDelta().x() != 0) {
        m_offset.rx() += e->angleDelta().x() / 2.0;
        m_userView = true;
        update();
    }
    e->accept();
}

bool Canvas::event(QEvent *e)
{
    // Let the active tool claim keys that would otherwise be menu shortcuts (arrow keys, Delete...).
    // In the middle of a drag no menu shortcut fires.
    if (e->type() == QEvent::ShortcutOverride
        && (m_drag != Drag::None || (!isPlaying() && active()->wantsKey(static_cast<QKeyEvent *>(e))))) {
        e->accept();
        return true;
    }
    // Alt pressed and let go during a drag reshapes what is being drawn; it must not also open the menu bar,
    // which would take the keyboard away from the page.
    if (e->type() == QEvent::ShortcutOverride && m_drag == Drag::Tool
        && static_cast<QKeyEvent *>(e)->key() == Qt::Key_Alt) {
        e->accept();
        return true;
    }
    if (e->type() == QEvent::DragEnter || e->type() == QEvent::DragMove || e->type() == QEvent::Drop) {
        auto *carried = static_cast<QDropEvent *>(e);
        if (clip::mayHoldPictures(carried->mimeData())) {
            // Always a copy: the file or picture stays where it came from.
            carried->setDropAction(Qt::CopyAction);
            carried->accept();
            if (e->type() == QEvent::Drop)
                dropPictures(carried->mimeData(), carried->position());
            return true;
        }
    }
    return QWidget::event(e);
}

void Canvas::dropPictures(const QMimeData *data, QPointF screen)
{
    stopPlayback();
    cancelDrag();
    stopSettling();
    if (!m_doc->canDraw()) {
        emit notice("This layer is locked or hidden, so nothing can be dropped here.");
        return;
    }
    setTool(Tool::Select);
    active()->drop(data, toDoc(screen));
    updateCursor();
    update();
}

void Canvas::keyPressEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_Space && !e->isAutoRepeat()) {
        m_spaceHeld = true;
        updateCursor();
        update();
    } else if (e->key() == Qt::Key_Escape && (isPlaying() || m_drag != Drag::None)) {
        stopPlayback();
        cancelDrag();
    } else if (const Qt::KeyboardModifier modifier = modifierOf(e->key())) {
        m_pointer.mods.setFlag(modifier, true);
        if (!isPlaying())
            active()->modifiersChanged(m_pointer);
        updateCursor();
        update();
    } else if (isPlaying() || m_drag != Drag::None || !active()->key(e)) {
        QWidget::keyPressEvent(e);
    } else {
        updateCursor();
        update();
    }
}

void Canvas::keyReleaseEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_Space && !e->isAutoRepeat()) {
        m_spaceHeld = false;
        updateCursor();
        update();
    } else if (const Qt::KeyboardModifier modifier = modifierOf(e->key())) {
        m_pointer.mods.setFlag(modifier, false);
        if (!isPlaying())
            active()->modifiersChanged(m_pointer);
        updateCursor();
        update();
    }
    QWidget::keyReleaseEvent(e);
}

void Canvas::focusOutEvent(QFocusEvent *e)
{
    m_spaceHeld = false;
    m_pointer.mods = Qt::NoModifier;
    updateCursor();
    QWidget::focusOutEvent(e);
}

// ---------- tools ----------

void Canvas::stopSettling()
{
    m_settle.stop();
    m_settleStroke = -1;
}

void Canvas::cancelDrag()
{
    if (m_drag == Drag::Tool) {
        m_drag = Drag::None;
        pointing()->cancel();
        if (penBorrowsEraser())
            active()->activate();
    }
    m_drag = Drag::None;
    updateCursor();
    update();
}

void Canvas::interrupt()
{
    stopPlayback();
    cancelDrag();
    stopSettling();
}

void Canvas::settle(int index, const geo::Poly &rough)
{
    stopSettling();
    const Frame &frame = std::as_const(*m_doc).strokes();
    if (index < 0 || index >= frame.size())
        return;
    const geo::Poly raw = geo::resample(rough, 3 * pixel());
    const QVector<geo::Poly> flat = geo::flatten(frame[index].path, 0.5 * pixel());
    if (raw.size() <= 2 || flat.size() != 1)
        return;
    const int n = std::max(raw.size(), flat.first().size());
    m_settleFrom = spread(raw, n);
    m_settleTo = spread(flat.first(), n);
    // A recognised shape may start somewhere else, so only animate when the ends agree.
    if (dist(m_settleFrom.first(), m_settleTo.first()) < 20 * pixel()) {
        m_settleStroke = index;
        m_settle.start();
    }
}

// ---------- playback ----------

void Canvas::play()
{
    if (isPlaying() || m_doc->frameCount() < 2)
        return;
    cancelDrag();
    stopSettling();
    // The tool lets go of what it had picked: nothing shows as picked while the frames go by, so a colour
    // chosen meanwhile must not quietly change a shape on a frame that is not on the page.
    active()->deactivate();
    active()->activate();
    // Play from the frame you are on; from the start if you are at the end.
    m_playFrame = m_doc->current() == m_doc->frameCount() - 1 ? 0 : m_doc->current();
    m_ticksLeft = m_doc->hold(m_playFrame);
    restartClock();
    emit playingChanged(true);
    emit frameShown(m_playFrame);
    emit acted("play");
    update();
}

void Canvas::stopPlayback()
{
    if (!isPlaying())
        return;
    m_play.stop();
    m_doc->setCurrent(m_playFrame);
    emit playingChanged(false);
    emit frameShown(m_playFrame);
    update();
}

void Canvas::togglePlayback() { isPlaying() ? stopPlayback() : play(); }

// Ticks are timed from when the clock started, so whole-millisecond timers do not add up to a faster film.
void Canvas::restartClock()
{
    m_clock.restart();
    m_ticked = 0;
    m_clockFps = m_doc->fps();
    m_play.setTimerType(Qt::PreciseTimer);
    m_play.start(1000 / m_clockFps);
}

void Canvas::advance()
{
    ++m_ticked;
    qint64 wait = (m_ticked + 1) * 1000 / m_clockFps - m_clock.elapsed();
    if (wait < -250) {              // far behind: carry on from here rather than rushing to catch up
        restartClock();
        wait = 1000 / m_clockFps;
    }
    m_play.setInterval(int(qMax<qint64>(1, wait)));
    if (--m_ticksLeft > 0) {     // this frame is held for longer
        if (frameMoves(*m_doc, m_playFrame))
            update();
        return;
    }
    if (m_playFrame + 1 < m_doc->frameCount()) {
        ++m_playFrame;
    } else if (m_loop) {
        m_playFrame = 0;
    } else {
        stopPlayback();
        return;
    }
    m_ticksLeft = m_doc->hold(m_playFrame);
    emit frameShown(m_playFrame);
    update();
}

// ---------- commands ----------

void Canvas::undo()
{
    stopPlayback();
    cancelDrag();
    stopSettling();
    if (m_doc->undo())
        emit acted("undo");
}

void Canvas::redo()
{
    stopPlayback();
    cancelDrag();
    stopSettling();
    if (m_doc->redo())
        emit acted("redo");
}

void Canvas::goToFrame(int index)
{
    stopPlayback();
    if (index == m_doc->current() || index < 0 || index >= m_doc->frameCount())
        return;
    cancelDrag();
    stopSettling();
    m_doc->setCurrent(index);
    emit acted("flip");
}

void Canvas::addFrame(bool copy)
{
    stopPlayback();
    cancelDrag();
    stopSettling();
    const int count = m_doc->frameCount();
    m_doc->addFrame(copy);
    if (m_doc->frameCount() != count)
        emit acted("addframe");
}

void Canvas::removeFrame()
{
    stopPlayback();
    cancelDrag();
    stopSettling();
    m_doc->removeFrame();
}
