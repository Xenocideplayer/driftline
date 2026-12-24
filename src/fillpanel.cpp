#include "fillpanel.h"

#include "canvas.h"
#include "palette.h"
#include "selection.h"

#include <QButtonGroup>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QVBoxLayout>

// A square showing the fill as it will look. Dragging in it moves the blend or picture.
class FillPreview : public QWidget {
public:
    explicit FillPreview(FillPanel *panel) : QWidget(panel), m_panel(panel)
    {
        setObjectName("fillPreview");
        setFixedSize(180, 180);
        setCursor(Qt::OpenHandCursor);
        setToolTip("Drag to move the colours or picture inside the shape.");
    }

    QRectF box() const { return QRectF(rect()).adjusted(20, 20, -20, -20); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), Qt::white);
        const QBrush brush = m_panel->m_style.brush(box());
        p.fillRect(box(), brush.style() == Qt::NoBrush ? QBrush(m_panel->m_canvas->settings.fillColor) : brush);
        p.setPen(QPen(QColor(90, 94, 102), 1));
        p.drawRect(box());
    }

    void mousePressEvent(QMouseEvent *e) override
    {
        m_from = e->position();
        m_was = m_panel->m_style.shift;
        m_moved = false;
    }

    void mouseMoveEvent(QMouseEvent *e) override
    {
        if (!(e->buttons() & Qt::LeftButton) || m_panel->m_style.kind == FillStyle::Plain)
            return;
        const QPointF d = e->position() - m_from;
        const QPointF shift = m_was + QPointF(d.x() / box().width(), d.y() / box().height());
        m_panel->m_style.shift = QPointF(qBound(-1.5, shift.x(), 1.5), qBound(-1.5, shift.y(), 1.5));
        m_panel->apply(m_moved);
        m_moved = true;
    }

private:
    FillPanel *m_panel;
    QPointF m_from, m_was;
    bool m_moved = false;
};

FillPanel::FillPanel(Canvas *canvas, QWidget *parent) : QWidget(parent), m_canvas(canvas)
{
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(10, 8, 10, 8);

    m_kinds = new QButtonGroup(this);
    const char *const names[] = {"One colour", "Straight blend", "Round blend", "Picture"};
    const char *const tips[] = {"Fill with the colour of the Fill button.",
                                "One colour fades into another across the shape.",
                                "One colour fades into another from the middle outwards.",
                                "Fill the shape with a picture from your computer."};
    for (int i = 0; i < 4; ++i) {
        auto *button = new QPushButton(names[i]);
        button->setCheckable(true);
        button->setToolTip(tips[i]);
        button->setFocusPolicy(Qt::NoFocus);
        button->setStyleSheet("QPushButton:checked { background: rgba(0,138,138,90); border: 2px solid #008a8a; "
                              "border-radius: 4px; padding: 3px; }");
        m_kinds->addButton(button, i);
        column->addWidget(button);
    }
    connect(m_kinds, &QButtonGroup::idClicked, this, &FillPanel::chooseKind);

    m_colours = new QWidget;
    auto *colours = new QHBoxLayout(m_colours);
    colours->setContentsMargins(0, 0, 0, 0);
    m_from = new ColorButton("From");
    m_to = new ColorButton("To");
    m_from->setObjectName("blendFrom");
    m_to->setObjectName("blendTo");
    colours->addWidget(m_from);
    colours->addWidget(m_to);
    column->addWidget(m_colours);
    connect(m_from, &ColorButton::colorChosen, this, [this](const QColor &c) { setEnd(0, c); });
    connect(m_to, &ColorButton::colorChosen, this, [this](const QColor &c) { setEnd(1, c); });

    m_choose = new QPushButton("Choose a picture...");
    m_choose->setFocusPolicy(Qt::NoFocus);
    column->addWidget(m_choose);
    connect(m_choose, &QPushButton::clicked, this, &FillPanel::choosePicture);

    m_place = new QWidget;
    auto *place = new QVBoxLayout(m_place);
    place->setContentsMargins(0, 0, 0, 0);
    place->addWidget(new QLabel("Drag in the square to move it."));
    m_preview = new FillPreview(this);
    place->addWidget(m_preview, 0, Qt::AlignHCenter);
    auto slider = [this](QVBoxLayout *into, const QString &label, const char *name, int low, int high) {
        into->addWidget(new QLabel(label));
        auto *s = new QSlider(Qt::Horizontal);
        s->setObjectName(name);
        s->setRange(low, high);
        s->setFocusPolicy(Qt::NoFocus);
        into->addWidget(s);
        connect(s, &QSlider::sliderReleased, this, [this] { m_sliding = false; });
        connect(s, &QSlider::valueChanged, this, [this, s] {
            // Only the one that moved: the other may hold more than its slider can show (imported fills).
            if (s == m_size)
                m_style.size = s->value() / 100.0;
            else
                m_style.angle = s->value();
            apply(s->isSliderDown() && m_sliding);
            m_sliding = s->isSliderDown();
        });
        return s;
    };
    m_size = slider(place, "Size", "fillSize", 10, 300);
    m_turnRow = new QWidget;
    auto *turn = new QVBoxLayout(m_turnRow);
    turn->setContentsMargins(0, 0, 0, 0);
    m_angle = slider(turn, "Turn", "fillTurn", -180, 180);
    place->addWidget(m_turnRow);
    auto *centre = new QPushButton("Put it back in the middle");
    centre->setFocusPolicy(Qt::NoFocus);
    place->addWidget(centre);
    connect(centre, &QPushButton::clicked, this, [this] {
        m_style.shift = QPointF(0, 0);
        m_style.size = 1;
        m_style.angle = 0;
        showStyle();
        apply(false);
    });
    column->addWidget(m_place);

    m_target = new QLabel;
    m_target->setWordWrap(true);
    column->addWidget(m_target);
    column->addStretch(1);

    connect(canvas, &Canvas::selectionChanged, this, &FillPanel::reload);
    connect(canvas, &Canvas::settingsChanged, this, &FillPanel::reload);
    connect(canvas->document(), &Document::changed, this, &FillPanel::reload);
    reload();
}

void FillPanel::reload()
{
    if (m_applying)
        return;
    const QVector<int> picked = sel::selection(m_canvas);
    const Frame &drawing = std::as_const(*m_canvas->document()).strokes();
    const Stroke *fill = nullptr;
    for (int i : picked)
        if (i >= 0 && i < drawing.size() && drawing[i].fill && !drawing[i].isInstance())
            fill = &drawing[i];          // the topmost picked one
    if (fill) {
        const QImage keep = m_style.picture;
        const QGradientStops stops = m_style.stops;
        m_style = FillStyle::of(fill->brush, fill->path.boundingRect());
        if (m_style.kind == FillStyle::Plain) {
            const QColor c = fill->color;
            m_style.stops = {{0, c}, {1, c.lightness() > 200 ? QColor(Qt::black) : QColor(Qt::white)}};
        } else if (m_style.kind == FillStyle::Picture) {
            m_style.stops = stops;
        }
        if (m_style.picture.isNull())
            m_style.picture = keep;
    } else {
        const QImage keep = m_style.picture;
        m_style = m_canvas->settings.fillStyle;
        if (m_style.picture.isNull())
            m_style.picture = keep;
        if (!m_ownColours && m_style.kind == FillStyle::Plain && m_canvas->settings.fillColor.isValid()) {
            const QColor c = m_canvas->settings.fillColor;
            m_style.stops = {{0, c}, {1, c.lightness() > 200 ? QColor(Qt::black) : QColor(Qt::white)}};
        }
    }
    m_target->setText(fill ? "Changes the shape you picked."
                           : "Used for the next shape you make. To change one you already have, pick it with Select.");
    showStyle();
}

void FillPanel::showStyle()
{
    const QSignalBlocker quietSize(m_size), quietAngle(m_angle);
    m_kinds->button(m_style.kind)->setChecked(true);
    const bool blend = m_style.kind == FillStyle::Straight || m_style.kind == FillStyle::Round;
    m_colours->setVisible(blend);
    m_choose->setVisible(m_style.kind == FillStyle::Picture);
    m_place->setVisible(m_style.kind != FillStyle::Plain);
    m_turnRow->setVisible(m_style.kind != FillStyle::Round);
    if (!m_style.stops.isEmpty()) {
        m_from->setColor(m_style.stops.first().second);
        m_to->setColor(m_style.stops.last().second);
    }
    m_size->setValue(qRound(m_style.size * 100));
    m_angle->setValue(qRound(m_style.angle));
    m_preview->update();
}

void FillPanel::chooseKind(int kind)
{
    m_style.kind = FillStyle::Kind(kind);
    m_style.shift = QPointF(0, 0);
    m_style.size = 1;
    m_style.angle = 0;
    showStyle();
    if (kind == FillStyle::Picture && m_style.picture.isNull())
        choosePicture();
    else
        apply(false);
}

void FillPanel::choosePicture()
{
    const QString path = QFileDialog::getOpenFileName(this, "Choose a picture", QString(),
                                                      "Pictures (*.png *.jpg *.jpeg *.bmp *.gif);;All files (*)");
    if (!path.isEmpty())
        loadPicture(path);
    else if (m_style.picture.isNull())
        reload();
}

bool FillPanel::loadPicture(const QString &path)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    constexpr int Largest = 1600;
    const QSize full = reader.size();
    if (qint64(full.width()) * full.height() > 64 * 1000 * 1000) {
        m_target->setText("That picture is too big. Make it smaller first.");
        return false;
    }
    QImage image = reader.read();
    if (image.isNull()) {
        m_target->setText("That file couldn't be read as a picture. Try a PNG or JPG.");
        return false;
    }
    // Big photos would make the drawing file huge, and nobody can see the difference.
    if (image.width() > Largest || image.height() > Largest)
        image = image.scaled(Largest, Largest, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    m_style.kind = FillStyle::Picture;
    m_style.picture = image;
    showStyle();
    apply(false);
    return true;
}

void FillPanel::setEnd(int end, const QColor &color)
{
    if (!color.isValid() || m_style.stops.isEmpty())
        return;
    m_ownColours = true;
    if (m_style.stops.size() < 2)
        m_style.stops = {{0, m_style.stops.first().second}, {1, m_style.stops.first().second}};
    (end ? m_style.stops.last() : m_style.stops.first()).second = color;
    showStyle();
    apply(false);
}

void FillPanel::apply(bool join)
{
    // "Picture" with no picture yet (it could not be read) must not strip the fill a shape already has.
    if (m_style.kind == FillStyle::Picture && m_style.picture.isNull())
        return;
    m_applying = true;
    ToolSettings &set = m_canvas->settings;
    set.fillStyle = m_style;
    set.shapeFill = true;          // choosing how to fill means wanting a fill
    sel::setFill(m_canvas, join);
    m_canvas->settingsEdited();
    emit m_canvas->settingsChanged();
    emit m_canvas->acted("fillstyle");
    m_applying = false;
    m_preview->update();
}
