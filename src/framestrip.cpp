#include "framestrip.h"

#include "layerlist.h"
#include "soundlane.h"
#include "tween.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollBar>
#include <QSpinBox>
#include <QStyle>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <algorithm>
#include <cstdlib>

namespace {

const QSize Thumb(80, 60);
const int Edge = 3;                                 // the border around a picture
const int CellWidth = Thumb.width() + 2 * Edge + 4;
const int CellHeight = Thumb.height() + 2 * Edge + 15;   // with the frame's number underneath
const int Margin = 3;
const int PaintBudgetMs = 20;                       // time for new pictures per repaint; the rest wait their turn

// Same drawings in the same order. Unchanged drawings still share their memory with the copy taken earlier,
// which is checked first; only "deep" looks shape by shape.
bool sameSheets(const QVector<Frame> &a, const QVector<Frame> &b, bool deep)
{
    if (a.size() != b.size())
        return false;
    for (int i = 0; i < a.size(); ++i)
        if (a[i].constData() != b[i].constData() && !(deep && sameFrame(a[i], b[i])))
            return false;
    return true;
}

} // namespace

// ---------- the row of frames ----------

FrameRow::FrameRow(Document *doc, Canvas *canvas, QWidget *parent)
    : QAbstractScrollArea(parent), m_doc(doc), m_canvas(canvas)
{
    setFocusPolicy(Qt::NoFocus);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOn);   // always there, so the panel never changes height
    horizontalScrollBar()->setSingleStep(CellWidth);
    setFixedHeight(CellHeight + 2 * Margin + style()->pixelMetric(QStyle::PM_ScrollBarExtent) + 2 * frameWidth());
    setMinimumWidth(3 * CellWidth);
}

QVector<Frame> FrameRow::sheets(int frame) const
{
    QVector<Frame> all;
    const QVector<Layer> &layers = m_doc->layers();
    for (int i = 0; i < layers.size(); ++i)
        if (layers[i].visible)
            all.append(m_doc->drawing(i, frame));
    return all;
}

// The whole page, centred, keeping its shape.
QPixmap FrameRow::picture(const QVector<Frame> &sheets) const
{
    const double sharp = devicePixelRatioF();
    QPixmap pm(Thumb * sharp);
    pm.setDevicePixelRatio(sharp);
    pm.fill(QColor(204, 208, 214));
    const double scale = std::min(Thumb.width() / m_page.width(), Thumb.height() / m_page.height());
    const QRectF page(QPointF(), m_page);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.translate((Thumb.width() - m_page.width() * scale) / 2, (Thumb.height() - m_page.height() * scale) / 2);
    p.scale(scale, scale);
    p.fillRect(page, m_background);
    p.setClipRect(page);
    for (const Frame &sheet : sheets)
        Canvas::paintFrame(p, sheet, page, QColor(), 0.75 / scale, m_doc->symbols());
    return pm;
}

void FrameRow::refresh()
{
    const bool newPage = m_page != m_doc->page || m_background != m_doc->background
                         || m_symbols.constData() != m_doc->symbols().constData();
    m_symbols = m_doc->symbols();
    m_page = m_doc->page;
    m_background = m_doc->background;
    QVector<Cell> old;
    old.swap(m_cells);
    m_cells.resize(m_doc->frameCount());
    const auto drawn = [&](int j) { return j >= 0 && j < old.size() && !old[j].picture.isNull(); };
    for (int i = 0; i < m_cells.size() && !newPage; ++i) {
        if (!drawn(i) && !drawn(i - 1) && !drawn(i + 1))
            continue;                   // nothing to keep: most of a long movie has never been in view
        const QVector<Frame> now = sheets(i);
        // Adding, deleting or moving a frame shifts its neighbours one place: their pictures move with them.
        for (int j : {i, i - 1, i + 1}) {
            if (drawn(j) && sameSheets(old[j].sheets, now, false)) {
                m_cells[i] = old[j];
                break;
            }
        }
        if (m_cells[i].picture.isNull() && drawn(i) && sameSheets(old[i].sheets, now, true))
            m_cells[i] = {now, old[i].picture};
    }
    endDrag();                          // the frames changed under a drag: let go rather than move the wrong one
    fitScrollBar();
    showFrame(m_canvas->shownFrame());
}

void FrameRow::fitScrollBar()
{
    const int width = m_cells.size() * CellWidth + 2 * Margin;
    horizontalScrollBar()->setPageStep(viewport()->width());
    horizontalScrollBar()->setRange(0, std::max(0, width - viewport()->width()));
}

void FrameRow::resizeEvent(QResizeEvent *)
{
    fitScrollBar();
    showFrame(m_shown);
}

// An ordinary mouse wheel moves along the row too.
void FrameRow::wheelEvent(QWheelEvent *e)
{
    const QPoint turn = e->angleDelta();
    horizontalScrollBar()->setValue(horizontalScrollBar()->value() - (turn.x() != 0 ? turn.x() : turn.y()));
}

QRect FrameRow::cellRect(int index) const
{
    return QRect(Margin + index * CellWidth - horizontalScrollBar()->value(), Margin, CellWidth - 4, CellHeight);
}

int FrameRow::gapAt(int x) const
{
    const int along = x + horizontalScrollBar()->value() - Margin + CellWidth / 2;
    return qBound(0, along / CellWidth, int(m_cells.size()));
}

void FrameRow::showFrame(int index)
{
    m_shown = index;
    const QRect cell = cellRect(index);
    QScrollBar *bar = horizontalScrollBar();
    if (cell.left() < Margin)
        bar->setValue(bar->value() + cell.left() - Margin);
    else if (cell.right() > viewport()->width() - Margin)
        bar->setValue(bar->value() + cell.right() - viewport()->width() + Margin);
    viewport()->update();
}

void FrameRow::paintEvent(QPaintEvent *)
{
    QPainter p(viewport());
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(viewport()->rect(), Qt::white);
    QElapsedTimer clock;
    clock.start();
    int made = 0;
    bool waiting = false;
    const int first = std::max(0, (horizontalScrollBar()->value() - Margin) / CellWidth);
    for (int i = first; i < m_cells.size() && cellRect(i).left() < viewport()->width(); ++i) {
        Cell &cell = m_cells[i];
        if (cell.picture.isNull() && (made == 0 || clock.elapsed() < PaintBudgetMs)) {
            cell.sheets = sheets(i);
            cell.picture = picture(cell.sheets);
            ++made;
            ++m_drawn;
        }
        waiting = waiting || cell.picture.isNull();

        const QRect box = cellRect(i);
        const bool current = i == m_shown;
        p.setPen(current ? QPen(QColor(0, 138, 138), 3) : QPen(QColor(196, 200, 206), 2));
        p.setBrush(current ? QColor(213, 238, 238) : QColor(Qt::white));
        p.drawRoundedRect(QRectF(box).adjusted(1.5, 1.5, -1.5, -1.5), 4, 4);
        const QRect image(box.topLeft() + QPoint(Edge, Edge), Thumb);
        if (!cell.picture.isNull())
            p.drawPixmap(image.topLeft(), cell.picture);
        p.setPen(QColor(28, 36, 48));
        p.drawText(QRect(box.left(), image.bottom() + 1, box.width(), 14), Qt::AlignCenter, QString::number(i + 1));

        bool gliding = false;
        for (int l = 0; l < m_doc->layerCount(); ++l)
            gliding = gliding || (m_doc->layers()[l].visible && glides(*m_doc, l, i));
        if (gliding) {                  // an arrow towards the frame it glides into
            const QRectF badge(image.right() - 22, image.bottom() - 13, 22, 13);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0, 138, 138));
            p.drawRoundedRect(badge, 4, 4);
            p.setPen(QPen(Qt::white, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            const QPointF tip(badge.right() - 4, badge.center().y());
            p.drawLine(QPointF(badge.left() + 4, tip.y()), tip);
            p.drawPolyline(QPolygonF({tip + QPointF(-4, -3.5), tip, tip + QPointF(-4, 3.5)}));
        }

        if (m_doc->hold(i) > 1) {       // a badge on frames that stay up longer
            const QString text = QString("\u00D7%1").arg(m_doc->hold(i));
            const int width = p.fontMetrics().horizontalAdvance(text) + 8;
            const QRect badge(image.right() - width, image.top() + 1, width, 15);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(38, 50, 66));
            p.drawRoundedRect(badge, 4, 4);
            p.setPen(Qt::white);
            p.drawText(badge, Qt::AlignCenter, text);
        }
    }
    if (m_dropGap >= 0) {               // where the dragged frame would land
        const int x = cellRect(m_dropGap).left() - 2;
        p.setPen(QPen(QColor(240, 96, 60), 3, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(x, Margin + 1, x, Margin + CellHeight - 1);
    }
    if (waiting)
        viewport()->update();           // the remaining pictures come in the next repaint
}

void FrameRow::mousePressEvent(QMouseEvent *e)
{
    const int x = e->position().toPoint().x();
    const int index = (x + horizontalScrollBar()->value() - Margin) / CellWidth;
    if (e->button() != Qt::LeftButton || index < 0 || index >= m_cells.size())
        return;
    m_canvas->goToFrame(index);
    m_pressed = index;
    m_pressX = x;
}

void FrameRow::mouseMoveEvent(QMouseEvent *e)
{
    const int x = e->position().toPoint().x();
    if (m_pressed < 0 || (m_dropGap < 0 && std::abs(x - m_pressX) < QApplication::startDragDistance()))
        return;
    m_dragX = x;
    m_dropGap = gapAt(x);
    if (!m_edge.isActive())
        m_edge.start(40, this);
    viewport()->update();
}

// Near either end the row scrolls along, so a frame can be taken further than what is showing.
void FrameRow::timerEvent(QTimerEvent *e)
{
    if (e->timerId() != m_edge.timerId())
        return QAbstractScrollArea::timerEvent(e);
    QScrollBar *bar = horizontalScrollBar();
    if (m_dragX < CellWidth / 4)
        bar->setValue(bar->value() - CellWidth / 4);
    else if (m_dragX > viewport()->width() - CellWidth / 4)
        bar->setValue(bar->value() + CellWidth / 4);
    m_dropGap = gapAt(m_dragX);
    viewport()->update();
}

void FrameRow::endDrag()
{
    m_pressed = m_dropGap = -1;
    m_edge.stop();
    viewport()->update();
}

void FrameRow::mouseReleaseEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton)
        return;
    const int from = m_pressed, gap = m_dropGap;
    endDrag();
    const int to = gap > from ? gap - 1 : gap;
    if (from < 0 || gap < 0 || to == from)
        return;
    m_doc->moveFrame(from, to);
    emit m_canvas->acted("moveframe");
}

// ---------- the panel ----------

FrameStrip::FrameStrip(Document *doc, Canvas *canvas, QWidget *parent)
    : QWidget(parent), m_doc(doc), m_canvas(canvas)
{
    setObjectName("strip");
    setAttribute(Qt::WA_StyledBackground);
    setPointing(false);
    auto *panel = new QHBoxLayout(this);
    panel->setContentsMargins(8, 5, 8, 5);
    panel->setSpacing(10);
    panel->addWidget(new LayerList(m_doc, m_canvas));
    auto *column = new QVBoxLayout;
    column->setSpacing(4);
    panel->addLayout(column, 1);

    QHBoxLayout *row = new QHBoxLayout;
    auto button = [&](const QString &text, const QString &tip, auto action) {
        auto *b = new QPushButton(text);
        b->setToolTip(tip);
        b->setFocusPolicy(Qt::NoFocus);
        connect(b, &QPushButton::clicked, this, action);
        row->addWidget(b);
        return b;
    };
    auto number = [&](int from, int to, const QString &tip) {
        auto *s = new QSpinBox;
        s->setRange(from, to);
        s->setToolTip(tip);
        s->setFocusPolicy(Qt::NoFocus);
        row->addWidget(s);
        return s;
    };
    m_title = new QLabel("<b>Frames</b>");
    row->addWidget(m_title);
    button("New frame", "A blank frame after this one (N)", [this] { m_canvas->addFrame(false); });
    button("Copy frame", "Repeat this frame so you can change it (D)", [this] { m_canvas->addFrame(true); });
    m_delete = button("Delete frame", "Remove this frame (Ctrl+Z brings it back)",
                      [this] { m_canvas->removeFrame(); });
    row->addSpacing(4);
    m_earlier = button("\u2190 Move", "Swap this frame with the one before it (or drag it along the row)",
                       [this] { moveFrame(-1); });
    m_later = button("Move \u2192", "Swap this frame with the one after it (or drag it along the row)",
                     [this] { moveFrame(1); });
    for (QPushButton *b : {m_earlier, m_later}) {                // no wider than their words need, and no
        b->setMaximumWidth(b->fontMetrics().horizontalAdvance(b->text()) + 24);   // taller than the others
        b->setFixedHeight(m_delete->sizeHint().height());       // (an arrow from another font can be tall)
    }
    row->addSpacing(4);
    row->addWidget(new QLabel("Show for"));
    m_hold = number(1, Document::MaxHold, "How long this frame stays up: 1 is normal, 2 is twice as long, and so on");
    m_hold->setObjectName("hold");
    m_hold->setPrefix("\u00D7");
    connect(m_hold, &QSpinBox::valueChanged, this, &FrameStrip::setHold);
    auto *addSound = button("Add sound", "Put a WAV or MP3 sound on the timeline, starting at this frame",
                            [this] { findChild<SoundLane *>()->chooseSound(); });
    addSound->setObjectName("addSound");
    row->addStretch();
    column->addLayout(row);

    row = new QHBoxLayout;
    m_play = button("\u25B6 Play", "Watch your frames move (Enter)", [this] { m_canvas->togglePlayback(); });
    m_play->setMinimumWidth(80);
    m_fps = number(1, 60, "Frames per second: higher is faster");
    m_fps->setSuffix(" fps");
    connect(m_fps, &QSpinBox::valueChanged, m_doc, &Document::setFps);
    auto *loop = new QCheckBox("Loop");
    loop->setChecked(true);
    loop->setFocusPolicy(Qt::NoFocus);
    row->addWidget(loop);
    connect(loop, &QCheckBox::toggled, m_canvas, &Canvas::setLooping);
    m_glide = new QCheckBox("Glide");
    m_glide->setObjectName("glide");
    m_glide->setFocusPolicy(Qt::NoFocus);
    row->addWidget(m_glide);
    m_ease = new QComboBox;
    m_ease->setObjectName("ease");
    m_ease->setFocusPolicy(Qt::NoFocus);
    m_ease->setToolTip("How the glide moves");
    m_ease->addItem("Steady", 0);
    m_ease->addItem("Speed up", -100);
    m_ease->addItem("Slow down", 100);
    row->addWidget(m_ease);
    connect(m_glide, &QCheckBox::clicked, this, &FrameStrip::setGlide);
    connect(m_ease, &QComboBox::activated, this, &FrameStrip::setGlide);
    m_length = new QLabel;
    m_length->setObjectName("length");
    m_length->setToolTip("How long the whole animation takes to play");
    // The first thing to give way in a narrow window: it takes the spare room, never asks for any.
    m_length->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    row->addWidget(m_length, 1);
    m_onion = new QCheckBox("Onion skin");
    m_onion->setToolTip("See neighbouring frames faintly through the page (K)");
    m_onion->setFocusPolicy(Qt::NoFocus);
    row->addWidget(m_onion);
    auto spin = [&](const QString &label, int value, QLabel **word) {
        *word = new QLabel(label);
        row->addWidget(*word);
        QSpinBox *s = number(0, 5, "How many frames show through");
        s->setValue(value);
        connect(s, &QSpinBox::valueChanged, this, &FrameStrip::applyOnion);
        return s;
    };
    m_before = spin(QString(), m_canvas->onion().before, &m_earlierWord);
    m_after = spin(QString(), m_canvas->onion().after, &m_laterWord);
    setCompact(false);
    column->addLayout(row);

    m_row = new FrameRow(m_doc, m_canvas);
    column->addWidget(m_row);
    column->addWidget(new SoundLane(m_doc, m_canvas, m_row));

    connect(m_onion, &QCheckBox::toggled, this, &FrameStrip::applyOnion);
    connect(m_doc, &Document::changed, this, &FrameStrip::refresh);
    connect(m_canvas, &Canvas::playingChanged, this, [this](bool on) {
        m_play->setText(on ? "\u25A0 Stop" : "\u25B6 Play");
        m_hold->setEnabled(!on);        // while it plays there is no one frame the box could be about
        refreshGlide();
    });
    connect(m_canvas, &Canvas::frameShown, m_row, &FrameRow::showFrame);
    refresh();
    // Narrower than its words need is allowed: resizeEvent then drops some of them.
    setMinimumWidth(830);
}

void FrameStrip::setCompact(bool compact)
{
    m_compact = compact;
    m_title->setVisible(!compact);
    m_earlierWord->setText(QString("<span style='color:#c8382a'>\u25CF</span>") + (compact ? "" : " earlier"));
    m_laterWord->setText(QString("<span style='color:#2060c8'>\u25CF</span>") + (compact ? "" : " later"));
    for (QBoxLayout *row : findChildren<QBoxLayout *>())
        if (row->indexOf(m_title) >= 0 || row->indexOf(m_earlierWord) >= 0)
            row->setSpacing(compact ? 3 : -1);      // -1: the usual space
}

void FrameStrip::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    if (!m_compact)
        m_fullWidth = layout()->totalMinimumSize().width();
    if (m_compact != (width() < m_fullWidth))
        setCompact(width() < m_fullWidth);
}

void FrameStrip::setPointing(bool on)
{
    setStyleSheet(on ? "#strip { border: 3px solid #f0603c; }" : "#strip { border: 3px solid transparent; }");
}

void FrameStrip::toggleOnion() { m_onion->toggle(); }

void FrameStrip::applyOnion()
{
    m_canvas->setOnion({m_onion->isChecked(), m_before->value(), m_after->value()});
}

void FrameStrip::moveFrame(int by)
{
    m_canvas->stopPlayback();
    const int from = m_doc->current(), to = from + by;
    if (to < 0 || to >= m_doc->frameCount())
        return;
    m_doc->moveFrame(from, to);
    emit m_canvas->acted("moveframe");
}

// A run of clicks on the arrows is one undo step, not one for every click.
void FrameStrip::setHold(int ticks)
{
    const int frame = m_doc->current();
    if (m_holdRun == frame) {           // nothing else happened since: start again from before the run
        m_doc->restoreCheckpoint();
        m_doc->dropCheckpoint();
    }
    if (m_doc->hold(frame) == ticks) {
        emit m_doc->changed();          // back where the run began, so nothing is left to undo
        m_holdRun = -1;
    } else {
        m_doc->setHold(frame, ticks);
        m_holdRun = m_doc->hold(frame) == ticks ? frame : -1;
    }
    emit m_canvas->acted("hold");
}

// Switching a glide on also gives it a second to happen in, if the frame is only up for a moment.
void FrameStrip::setGlide()
{
    const bool on = m_glide->isChecked();
    const int longEnough = on && m_doc->hold(m_doc->current()) < 2 ? std::max(2, m_doc->fps()) : 1;
    m_doc->setTween(m_doc->currentLayer(), m_doc->current(), on, m_ease->currentData().toInt(), longEnough);
    emit m_canvas->acted("glide");
}

void FrameStrip::refreshGlide()
{
    const int layer = m_doc->currentLayer(), frame = m_doc->current();
    const Tween tween = m_doc->tween(layer, frame);
    const bool still = m_doc->layers()[layer].still, last = frame + 1 >= m_doc->frameCount();
    const bool possible = !still && !last && !m_canvas->isPlaying();
    m_glide->setChecked(tween.on);
    m_glide->setEnabled(possible);
    m_glide->setToolTip(still ? "This layer stays still, so there is nothing to glide"
                        : last ? "Add a frame after this one, change the drawing there, then switch this on"
                               : "Glide to the next frame: Driftline draws the in-between pictures.\n"
                                 "\"Show for\" sets how long the glide takes.");
    m_ease->setCurrentIndex(tween.ease < -33 ? 1 : tween.ease > 33 ? 2 : 0);
    m_ease->setEnabled(possible && tween.on);
    m_ease->setVisible(tween.on);       // a greyed "Steady" on its own says nothing
}

void FrameStrip::refresh()
{
    m_holdRun = -1;                     // whatever changed, the next "Show for" click is a new undo step
    m_row->refresh();
    const int count = m_doc->frameCount(), current = m_doc->current();
    m_play->setEnabled(count > 1);
    m_delete->setEnabled(!m_doc->isBlank());
    m_earlier->setEnabled(current > 0);
    m_later->setEnabled(current < count - 1);
    const QSignalBlocker quiet(m_fps), still(m_hold);
    m_fps->setValue(m_doc->fps());
    m_hold->setValue(m_doc->hold(current));
    refreshGlide();
    m_length->setText(QString("Lasts %1 seconds").arg(double(m_doc->totalTicks()) / m_doc->fps(), 0, 'f', 1));
}
