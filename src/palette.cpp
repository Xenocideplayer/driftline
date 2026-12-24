#include "palette.h"

#include <QColorDialog>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QSettings>
#include <climits>
#include <cstdlib>

namespace {

const int CellSize = 22, Gap = 5, Margin = 10, LabelHeight = 20, ButtonHeight = 28;
const QColor Teal(0, 138, 138);
const char RecentKey[] = "colors/recent";

const char *const Colors[] = {
    // greys, from paper white to black; the ninth is the pencil's starting ink
    "#ffffff", "#e6e8eb", "#cdd0d5", "#b1b5bc", "#92979f", "#747982", "#575c65", "#3c4048", "#1e222a", "#000000",
    // red, orange, yellow, lime, green, teal, sky, blue, violet, pink: pale, bright, deep, dark
    "#f6b3ae", "#f8c49a", "#f9eba0", "#d3ec9f", "#a8e0b0", "#9fdfd8", "#a6d4f5", "#b0bdf2", "#d0b4ee", "#f4b3d6",
    "#e8483f", "#f28c28", "#f5d327", "#9ccc3a", "#3fb65a", "#1fb0a4", "#2f9be8", "#4060dd", "#8e4fd6", "#e0489a",
    "#b82e27", "#c46a12", "#c9a60f", "#6f9a1f", "#23873c", "#0f827a", "#1670b4", "#2a40a8", "#6532a3", "#ad2a70",
    "#6e1814", "#7a3f0a", "#7a640a", "#415c10", "#124f22", "#084d48", "#0c426b", "#172564", "#3b1c61", "#661642",
};

bool same(const QColor &a, const QColor &b)
{
    return a.isValid() == b.isValid() && (!a.isValid() || a.rgba() == b.rgba());
}

// Grey and white squares, so a see-through colour looks see-through.
QBrush checker(int square)
{
    QPixmap tile(square * 2, square * 2);
    tile.fill(Qt::white);
    QPainter p(&tile);
    p.fillRect(0, 0, square, square, QColor(190, 194, 200));
    p.fillRect(square, square, square, square, QColor(190, 194, 200));
    return QBrush(tile);
}

void paintTick(QPainter &p, const QRectF &box, const QColor &on)
{
    const double shade = on.isValid() ? qGray(on.rgb()) * on.alphaF() + 255 * (1 - on.alphaF()) : 255;
    QPainterPath tick(box.topLeft() + QPointF(box.width() * 0.24, box.height() * 0.54));
    tick.lineTo(box.topLeft() + QPointF(box.width() * 0.43, box.height() * 0.72));
    tick.lineTo(box.topLeft() + QPointF(box.width() * 0.77, box.height() * 0.29));
    p.strokePath(tick, QPen(shade > 150 ? QColor(28, 36, 48) : QColor(Qt::white), box.width() / 8, Qt::SolidLine,
                            Qt::RoundCap, Qt::RoundJoin));
}

QIcon buttonIcon(const QColor &color)
{
    QPixmap pm(64, 64);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    swatches::paint(p, QRectF(6, 6, 52, 52), color);
    p.end();
    return QIcon(pm);
}

} // namespace

QVector<QColor> swatches::colors()
{
    QVector<QColor> all;
    for (const char *name : Colors)
        all.append(QColor(name));
    return all;
}

QVector<QColor> swatches::recent()
{
    QVector<QColor> out;
    const QStringList names = QSettings().value(RecentKey).toStringList();
    for (const QString &name : names) {
        const QColor c(name);
        if (c.isValid() && out.size() < MaxRecent)
            out.append(c);
    }
    return out;
}

void swatches::remember(const QColor &color)
{
    QStringList names{color.name(QColor::HexArgb)};
    const QVector<QColor> before = recent();
    for (const QColor &c : before)
        if (!same(c, color) && names.size() < MaxRecent)
            names.append(c.name(QColor::HexArgb));
    QSettings().setValue(RecentKey, names);
}

void swatches::paint(QPainter &painter, const QRectF &box, const QColor &color)
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    const double corner = box.width() * 0.16;
    QPainterPath shape;
    shape.addRoundedRect(box, corner, corner);
    painter.fillPath(shape, Qt::white);
    if (!color.isValid()) {
        const QRectF inner = box.adjusted(corner, corner, -corner, -corner);
        painter.setPen(QPen(QColor(222, 48, 48), box.width() / 9, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(inner.bottomLeft(), inner.topRight());
    } else {
        if (color.alpha() < 255) {
            painter.setBrushOrigin(box.topLeft());
            painter.fillPath(shape, checker(qMax(2, qRound(box.width() / 4))));
        }
        painter.fillPath(shape, color);
    }
    painter.strokePath(shape, QPen(QColor(90, 94, 102), box.width() / 20));
    painter.restore();
}

// ---------- the pop-up ----------

ColorPopup::ColorPopup(const QColor &current, bool allowNone, QWidget *parent)
    : QWidget(parent, Qt::Popup), m_current(current)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);

    const int step = CellSize + Gap, across = swatches::Columns * step - Gap;
    auto swatch = [&](const QColor &color, int column, int y) {
        m_cells.append({Swatch, color, QRect(Margin + column * step, y, CellSize, CellSize)});
    };
    const QVector<QColor> all = swatches::colors();
    int y = Margin;
    for (int i = 0; i < all.size(); ++i) {
        if (i > 0 && i % swatches::Columns == 0)
            y += step + (i == swatches::Columns ? Gap : 0);      // a little air between the greys and the colours
        swatch(all[i], i % swatches::Columns, y);
    }
    y += step + Gap;

    const QVector<QColor> used = swatches::recent();
    if (!used.isEmpty()) {
        m_recentLabel = QRect(Margin, y, across, LabelHeight);
        y += LabelHeight;
        for (int i = 0; i < used.size(); ++i)
            swatch(used[i], i, y);
        y += step + Gap;
    }

    const int half = (across - Gap) / 2;
    if (allowNone)
        m_cells.append({NoColor, QColor(), QRect(Margin, y, half, ButtonHeight)});
    m_cells.append({More, QColor(), allowNone ? QRect(Margin + half + Gap, y, across - half - Gap, ButtonHeight)
                                               : QRect(Margin, y, across, ButtonHeight)});
    setFixedSize(across + 2 * Margin, y + ButtonHeight + Margin);

    for (int i = 0; i < m_cells.size() && m_active < 0; ++i)
        if (m_cells[i].kind != More && same(m_cells[i].color, m_current))
            m_active = i;
}

int ColorPopup::cellAt(QPoint point) const
{
    for (int i = 0; i < m_cells.size(); ++i)
        if (m_cells[i].rect.adjusted(-Gap / 2, -Gap / 2, Gap / 2, Gap / 2).contains(point))
            return i;
    return -1;
}

// The closest cell in the next row up (-1) or down (+1). Rows differ in length, so this goes by position.
int ColorPopup::vertical(int cell, int direction) const
{
    const QPoint from = m_cells[cell].rect.center();
    int best = cell, bestScore = INT_MAX;
    for (int i = 0; i < m_cells.size(); ++i) {
        const QPoint to = m_cells[i].rect.center();
        const int rise = (to.y() - from.y()) * direction;
        const int score = rise * 1000 + std::abs(to.x() - from.x());
        if (rise > CellSize / 2 && score < bestScore) {
            best = i;
            bestScore = score;
        }
    }
    return best;
}

void ColorPopup::setActive(int cell)
{
    m_active = cell;
    update();
}

void ColorPopup::choose(int cell)
{
    const Cell chosen = m_cells[cell];
    close();
    if (chosen.kind == More)
        emit moreWanted();
    else
        emit picked(chosen.color);
}

void ColorPopup::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), palette().color(QPalette::Base));
    p.setPen(QColor(150, 155, 165));
    p.drawRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5));

    const QColor ink = palette().color(QPalette::Text);
    p.setPen(ink);
    if (m_recentLabel.isValid())
        p.drawText(m_recentLabel, Qt::AlignLeft | Qt::AlignVCenter, "Used lately");

    for (int i = 0; i < m_cells.size(); ++i) {
        const Cell &cell = m_cells[i];
        const QRectF box(cell.rect);
        const bool current = cell.kind != More && same(cell.color, m_current);
        if (cell.kind == Swatch) {
            swatches::paint(p, box, cell.color);
            if (current)
                paintTick(p, box, cell.color);
            if (i == m_active) {
                p.setPen(QPen(Teal, 2));
                p.setBrush(Qt::NoBrush);
                p.drawRoundedRect(box.adjusted(-2.5, -2.5, 2.5, 2.5), 5, 5);
            }
            continue;
        }
        // "No colour" and "More colours..." look like wide buttons.
        p.setPen(QPen(i == m_active ? Teal : QColor(190, 195, 203), i == m_active ? 2 : 1));
        p.setBrush(i == m_active ? QColor(0, 138, 138, 40) : QColor(Qt::transparent));
        p.drawRoundedRect(box.adjusted(0.5, 0.5, -0.5, -0.5), 5, 5);
        p.setPen(ink);
        if (cell.kind == More) {
            p.drawText(cell.rect, Qt::AlignCenter, "More colours...");
            continue;
        }
        const QRectF mark(box.left() + 6, box.center().y() - 8, 16, 16);
        swatches::paint(p, mark, QColor());
        if (current)
            paintTick(p, mark.translated(box.width() - 28, 0), QColor());
        p.setPen(ink);
        p.drawText(cell.rect.adjusted(28, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, "No colour");
    }
}

void ColorPopup::mouseMoveEvent(QMouseEvent *e) { setActive(cellAt(e->pos())); }

void ColorPopup::leaveEvent(QEvent *) { setActive(-1); }

void ColorPopup::mousePressEvent(QMouseEvent *e)
{
    // A press outside closes the pop-up and is then passed on to whatever is there. Not to the button it
    // belongs to, though: that would open it straight back up.
    const QWidget *button = parentWidget();
    if (button->rect().contains(button->mapFromGlobal(e->globalPosition().toPoint())))
        setAttribute(Qt::WA_NoMouseReplay);
    QWidget::mousePressEvent(e);
}

void ColorPopup::mouseReleaseEvent(QMouseEvent *e)
{
    const int cell = cellAt(e->pos());
    if (cell >= 0)
        choose(cell);
}

void ColorPopup::keyPressEvent(QKeyEvent *e)
{
    const int last = m_cells.size() - 1;
    switch (e->key()) {
    case Qt::Key_Left:
        setActive(qMax(m_active - 1, 0));
        break;
    case Qt::Key_Right:
        setActive(qMin(m_active + 1, last));
        break;
    case Qt::Key_Up:
    case Qt::Key_Down:
        setActive(m_active < 0 ? 0 : vertical(m_active, e->key() == Qt::Key_Up ? -1 : 1));
        break;
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_Space:
        if (m_active >= 0)
            choose(m_active);
        break;
    case Qt::Key_Escape:
        close();
        break;
    default:
        QWidget::keyPressEvent(e);
    }
}

// ---------- the button ----------

ColorButton::ColorButton(const QString &label, bool allowNone, QWidget *parent)
    : QToolButton(parent), m_allowNone(allowNone)
{
    setText(label);
    setToolTip(label + " colour: click to pick another");
    setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    setFocusPolicy(Qt::NoFocus);        // keys keep going to the page
    setColor(QColor(Qt::black));
    connect(this, &QToolButton::clicked, this, &ColorButton::openPopup);
}

void ColorButton::setColor(const QColor &color)
{
    m_color = color;
    setIcon(buttonIcon(color));
}

void ColorButton::openPopup()
{
    auto *popup = new ColorPopup(m_color, m_allowNone, this);
    connect(popup, &ColorPopup::picked, this, &ColorButton::choose);
    // Queued, so the pop-up is gone before the dialog opens.
    connect(popup, &ColorPopup::moreWanted, this, &ColorButton::askForMore, Qt::QueuedConnection);

    // Under the button, or above it and nudged sideways when it would hang off the screen.
    const QRect room = screen()->availableGeometry();
    QPoint at = mapToGlobal(QPoint(0, height() + 2));
    if (at.y() + popup->height() > room.bottom())
        at.setY(mapToGlobal(QPoint(0, 0)).y() - popup->height() - 2);
    at.setX(qMax(room.left(), qMin(at.x(), room.right() - popup->width())));
    popup->move(at);
    popup->show();
    popup->setFocus();
}

void ColorButton::askForMore()
{
    QColorDialog dialog(m_color.isValid() ? m_color : QColor(Qt::white), window());
    dialog.setWindowTitle(text() + " colour");
    // Qt's own dialog on every system: the built-in ones cannot make a colour see-through.
    dialog.setOptions(QColorDialog::ShowAlphaChannel | QColorDialog::DontUseNativeDialog);
    if (dialog.exec() == QDialog::Accepted)
        choose(dialog.currentColor());
}

void ColorButton::choose(const QColor &color)
{
    setColor(color);
    if (color.isValid())
        swatches::remember(color);
    emit colorChosen(color);
}
