#include "soundlane.h"

#include <QApplication>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QSlider>
#include <QWidgetAction>
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace {

const int LineHeight = 24;
const int MaxLines = 3;
const int PeaksPerSecond = 50;

} // namespace

SoundLane::SoundLane(Document *doc, Canvas *canvas, FrameRow *row, QWidget *parent)
    : QWidget(parent), m_doc(doc), m_canvas(canvas), m_row(row), m_player(new sound::Player(doc, canvas, this))
{
    setObjectName("soundLane");
    setToolTip("Drag a sound to move it. Click it to change the volume, listen or remove it.");
    connect(doc, &Document::changed, this, &SoundLane::refresh);
    connect(canvas, &Canvas::frameShown, this, qOverload<>(&QWidget::update));
    connect(row->horizontalScrollBar(), &QScrollBar::valueChanged, this, qOverload<>(&QWidget::update));
    refresh();
}

void SoundLane::refresh()
{
    m_pressed = m_dragStart = -1;       // the sounds may have changed under a drag: let go
    // Forget the pictures of sounds that are no longer here.
    for (auto it = m_waves.begin(); it != m_waves.end();) {
        const bool used = std::any_of(m_doc->sounds().begin(), m_doc->sounds().end(),
                                      [&](const SoundClip &c) { return c.data.constData() == it.key(); });
        it = used ? std::next(it) : m_waves.erase(it);
    }
    m_ticks = {0};
    for (int i = 0; i < m_doc->frameCount(); ++i)
        m_ticks.append(m_ticks.last() + m_doc->hold(i));
    const QVector<int> on = lines();
    const int count = on.isEmpty() ? 0 : *std::max_element(on.begin(), on.end()) + 1;
    setFixedHeight(count * LineHeight + 2);
    setVisible(count > 0);
    update();
}

const SoundLane::Wave &SoundLane::wave(const SoundClip &clip) const
{
    auto found = m_waves.find(clip.data.constData());
    if (found != m_waves.end())
        return *found;
    Wave w;
    sound::Pcm pcm;
    if (sound::decode(clip.data, &pcm)) {
        w.seconds = pcm.seconds();
        const qint64 step = std::max(1, pcm.rate / PeaksPerSecond);
        const auto *s = reinterpret_cast<const qint16 *>(pcm.samples.constData());
        for (qint64 at = 0; at < pcm.count(); at += step) {
            int top = 0;
            for (qint64 i = at * pcm.channels; i < std::min(at + step, pcm.count()) * pcm.channels; ++i)
                top = std::max(top, std::abs(int(s[i])));
            w.peaks.append(float(top) / 32768);
        }
    }
    return *m_waves.insert(clip.data.constData(), w);
}

double SoundLane::xAt(qint64 ms) const
{
    const double first = m_row->frameWidth() + m_row->cellRect(0).left();
    const double cell = m_row->cellRect(1).left() - m_row->cellRect(0).left();
    const double tick = sound::msPerTick(m_doc->fps());
    const double ticks = ms / tick;
    // The first frame that is not over by then.
    const int frame = int(std::upper_bound(m_ticks.begin() + 1, m_ticks.end(), ticks) - m_ticks.begin()) - 1;
    if (frame + 1 < m_ticks.size())
        return first + (frame + (ticks - m_ticks[frame]) / (m_ticks[frame + 1] - m_ticks[frame])) * cell;
    return first + (frame + ticks - m_ticks.last()) * cell;    // past the end, at one frame for every tick
}

int SoundLane::frameAt(int x) const
{
    const int cell = m_row->cellRect(1).left() - m_row->cellRect(0).left();
    const int along = x - m_row->frameWidth() - m_row->cellRect(0).left();
    return qBound(0, along < 0 ? 0 : along / cell, m_doc->frameCount() - 1);
}

QVector<int> SoundLane::lines() const
{
    QVector<int> on;
    QVector<qint64> freeFrom;           // when each line is clear again
    for (const SoundClip &clip : m_doc->sounds()) {
        const qint64 from = sound::frameStartMs(*m_doc, std::min(clip.start, m_doc->frameCount() - 1));
        const qint64 to = from + qint64(wave(clip).seconds * 1000);
        int line = 0;
        while (line < freeFrom.size() && freeFrom[line] > from)
            ++line;
        line = std::min(line, MaxLines - 1);
        if (line == freeFrom.size())
            freeFrom.append(to);
        else
            freeFrom[line] = std::max(freeFrom[line], to);
        on.append(line);
    }
    return on;
}

QRect SoundLane::barRect(int index) const
{
    if (index < 0 || index >= m_doc->sounds().size())
        return QRect();
    const SoundClip &clip = m_doc->sounds()[index];
    const int start = index == m_pressed && m_dragStart >= 0 ? m_dragStart
                                                             : std::min(clip.start, m_doc->frameCount() - 1);
    const qint64 from = sound::frameStartMs(*m_doc, start);
    const double left = xAt(from), right = xAt(from + qint64(wave(clip).seconds * 1000));
    // Never so narrow that it can't be grabbed or read.
    return QRect(int(left), lines()[index] * LineHeight + 1, std::max(70, int(right - left)), LineHeight - 2);
}

void SoundLane::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const qint64 end = sound::frameStartMs(*m_doc, m_doc->frameCount());
    const int endX = int(xAt(end));
    for (int i = 0; i < m_doc->sounds().size(); ++i) {
        const SoundClip &clip = m_doc->sounds()[i];
        const QRect bar = barRect(i);
        if (!bar.intersects(rect()))
            continue;
        p.setPen(QPen(QColor(0, 138, 138), 1));
        p.setBrush(QColor(213, 238, 238));
        p.drawRoundedRect(QRectF(bar).adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);

        const Wave &w = wave(clip);
        const int start = i == m_pressed && m_dragStart >= 0 ? m_dragStart
                                                             : std::min(clip.start, m_doc->frameCount() - 1);
        const qint64 from = sound::frameStartMs(*m_doc, start);
        p.save();
        p.setClipRect(bar.adjusted(1, 1, -1, -1));
        p.setPen(QPen(QColor(150, 205, 205), 1));
        double x = xAt(from);
        for (int k = 0; k < w.peaks.size() && x < width(); ++k) {
            const double next = xAt(from + (k + 1) * 1000 / PeaksPerSecond);
            const double half = w.peaks[k] * clip.volume * (bar.height() / 2 - 2);
            for (int column = int(x); column < int(next); ++column)
                if (column >= 0 && column < width())
                    p.drawLine(QPointF(column + 0.5, bar.center().y() + 0.5 - half),
                               QPointF(column + 0.5, bar.center().y() + 0.5 + half));
            x = next;
        }
        p.restore();
        // The part that runs on after the last frame is not heard: show it greyed.
        if (endX < bar.right()) {
            p.fillRect(QRect(QPoint(std::max(endX, bar.left()), bar.top()), bar.bottomRight()),
                       QColor(150, 155, 165, 110));
        }
        QString text = clip.name;
        if (clip.volume < 0.995)
            text += QString("  (%1%)").arg(qRound(clip.volume * 100));
        p.setPen(QColor(28, 36, 48));
        const QRect words = bar.adjusted(6, 0, -4, 0);
        p.drawText(words, Qt::AlignVCenter | Qt::AlignLeft,
                   p.fontMetrics().elidedText(text, Qt::ElideRight, words.width()));
    }
    if (m_doc->frameCount() > 1) {      // where the animation is now
        const int x = int(xAt(sound::frameStartMs(*m_doc, m_canvas->shownFrame())));
        p.setPen(QPen(QColor(240, 96, 60), 2));
        p.drawLine(x, 0, x, height());
    }
}

void SoundLane::mousePressEvent(QMouseEvent *e)
{
    const QPoint at = e->position().toPoint();
    int found = -1;
    for (int i = m_doc->sounds().size() - 1; i >= 0 && found < 0; --i)
        if (barRect(i).contains(at))
            found = i;
    if (found < 0)
        return;
    if (e->button() == Qt::RightButton) {
        showMenu(found, at);
    } else if (e->button() == Qt::LeftButton) {
        m_pressed = found;
        m_pressX = at.x();
        m_dragStart = -1;
    }
}

void SoundLane::mouseMoveEvent(QMouseEvent *e)
{
    if (m_pressed < 0 || m_pressed >= m_doc->sounds().size())
        return;
    const int x = e->position().toPoint().x();
    if (m_dragStart < 0 && std::abs(x - m_pressX) < QApplication::startDragDistance())
        return;
    const int cell = m_row->cellRect(1).left() - m_row->cellRect(0).left();
    const int start = std::min(m_doc->sounds()[m_pressed].start, m_doc->frameCount() - 1);
    m_dragStart = qBound(0, start + int(std::lround(double(x - m_pressX) / cell)), m_doc->frameCount() - 1);
    update();
}

void SoundLane::mouseReleaseEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton || m_pressed < 0 || m_pressed >= m_doc->sounds().size())
        return;
    const int index = m_pressed, start = m_dragStart;
    m_pressed = m_dragStart = -1;
    if (start < 0) {
        showMenu(index, e->position().toPoint());
    } else {
        SoundClip clip = m_doc->sounds()[index];
        clip.start = start;
        m_doc->setSound(index, clip);
    }
    update();
}

void SoundLane::showMenu(int index, const QPoint &at)
{
    const SoundClip clip = m_doc->sounds()[index];
    auto *menu = new QMenu(this);
    menu->setObjectName("soundMenu");
    menu->setAttribute(Qt::WA_DeleteOnClose);
    // The sound this menu is about, even if the list has changed while it was open.
    const auto current = [this, clip] {
        for (int i = 0; i < m_doc->sounds().size(); ++i) {
            const SoundClip &c = m_doc->sounds()[i];
            if (c.data.constData() == clip.data.constData() && c.start == clip.start)
                return i;
        }
        return -1;
    };
    menu->addSection(clip.name);

    auto *box = new QWidget;
    auto *line = new QHBoxLayout(box);
    line->setContentsMargins(12, 4, 12, 4);
    line->addWidget(new QLabel("Volume"));
    auto *slider = new QSlider(Qt::Horizontal);
    slider->setObjectName("volume");
    slider->setRange(0, 100);
    slider->setValue(qRound(clip.volume * 100));
    slider->setFixedWidth(130);
    line->addWidget(slider);
    auto *volume = new QWidgetAction(menu);
    volume->setDefaultWidget(box);
    menu->addAction(volume);

    menu->addAction("Listen", this, [this, current, slider] {
        const int i = current();
        if (i < 0)
            return;
        SoundClip heard = m_doc->sounds()[i];
        heard.volume = slider->value() / 100.0;     // as just set, before the drawing has it
        m_player->listen(heard);
    });
    menu->addAction("Stop listening", this, [this] { m_player->stopListening(); });
    menu->addAction("Start at this frame", this, [this, current, slider] {
        const int i = current();
        if (i < 0)
            return;
        SoundClip moved = m_doc->sounds()[i];
        moved.start = m_canvas->shownFrame();
        moved.volume = slider->value() / 100.0;
        m_canvas->stopPlayback();
        m_doc->setSound(i, moved);
    });
    menu->addSeparator();
    menu->addAction("Remove sound", this, [this, current] {
        const int i = current();
        if (i < 0)
            return;
        m_doc->removeSound(i);       // the player hears of it and remixes what is left
        emit m_canvas->notice("Sound removed. Undo brings it back.");
    });
    // The volume is applied once, when the menu closes, so that it is a single step to undo.
    connect(menu, &QMenu::aboutToHide, this, [this, slider, data = clip.data, was = slider->value()] {
        const int now = slider->value();
        if (now == was)
            return;
        // Later, so that an item picked from the menu runs first. By then the sound may have moved or
        // gone, so look for it again and change nothing but its volume.
        QMetaObject::invokeMethod(this, [this, data, now] {
            for (int i = 0; i < m_doc->sounds().size(); ++i) {
                if (m_doc->sounds()[i].data.constData() != data.constData())
                    continue;
                SoundClip changed = m_doc->sounds()[i];
                changed.volume = now / 100.0;
                m_doc->setSound(i, changed);
                return;
            }
        }, Qt::QueuedConnection);
    });
    menu->popup(mapToGlobal(at));
}

bool SoundLane::addFile(const QString &path, QString *error)
{
    SoundClip clip{QString(), QByteArray(), 0, 1.0};
    if (!sound::importFile(path, &clip, error))
        return false;
    m_canvas->stopPlayback();
    clip.start = m_doc->current();
    if (!m_doc->addSound(clip)) {
        *error = "There is no room for another sound in this drawing. Remove one first, or use a shorter one.";
        return false;
    }
    emit m_canvas->notice(m_doc->frameCount() > 1
                              ? "Sound added under the frames. Press Play to hear it with your animation."
                              : "Sound added. Add some frames, then press Play. Click the sound to listen to it.");
    emit m_canvas->acted("sound");
    return true;
}

void SoundLane::chooseSound()
{
    m_canvas->stopPlayback();
#ifdef Q_OS_WIN
    const QString kinds = "Sounds (*.wav *.mp3);;All files (*)";
#else
    const QString kinds = "Sounds (*.wav);;All files (*)";
#endif
    const QString path = QFileDialog::getOpenFileName(window(), "Add a sound", QString(), kinds);
    QString error;
    if (!path.isEmpty() && !addFile(path, &error))
        QMessageBox::warning(window(), "Couldn't add that sound", error);
}
