#include "layerlist.h"

#include <QApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

const QColor Ink(38, 50, 66);
const QColor Faint(160, 166, 176);
const QColor Teal(0, 150, 150);
const QColor Coral(240, 110, 90);
const QColor Sun(255, 190, 70);
const int NameWidth = 100;      // room for a layer's name in its row

template <typename F>
QPixmap picture(const QColor &line, F draw)
{
    QPixmap pm(64, 64);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(line, 6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    draw(p);
    return pm;
}

// A switch: one picture while it is on, a fainter one while it is off.
QIcon switchIcon(const QPixmap &on, const QPixmap &off)
{
    QIcon icon;
    icon.addPixmap(on, QIcon::Normal, QIcon::On);
    icon.addPixmap(off, QIcon::Normal, QIcon::Off);
    return icon;
}

QPainterPath eyeOutline()
{
    QPainterPath eye(QPointF(5, 32));
    eye.quadTo(32, 4, 59, 32);
    eye.quadTo(32, 60, 5, 32);
    return eye;
}

QIcon eyeIcon()
{
    return switchIcon(picture(Ink, [](QPainter &p) {
                          p.setBrush(Qt::white);
                          p.drawPath(eyeOutline());
                          p.setBrush(Teal);
                          p.drawEllipse(QPointF(32, 32), 9, 9);
                      }),
                      picture(Faint, [](QPainter &p) {
                          p.drawPath(eyeOutline());
                          p.drawLine(QPointF(12, 54), QPointF(52, 10));
                      }));
}

QIcon lockIcon()
{
    const QRectF body(13, 30, 38, 28);
    return switchIcon(picture(Ink, [&](QPainter &p) {
                          QPainterPath hoop(QPointF(21, 30));
                          hoop.lineTo(21, 20);
                          hoop.cubicTo(21, 4, 43, 4, 43, 20);
                          hoop.lineTo(43, 30);
                          p.drawPath(hoop);
                          p.setBrush(Sun);
                          p.drawRoundedRect(body, 5, 5);
                      }),
                      picture(Faint, [&](QPainter &p) {
                          QPainterPath hoop(QPointF(21, 30));
                          hoop.lineTo(21, 18);
                          hoop.cubicTo(21, 2, 43, 2, 43, 14);
                          p.drawPath(hoop);
                          p.drawRoundedRect(body, 5, 5);
                      }));
}

// A drawing pin seen from the side: the layer is pinned in place.
QIcon stillIcon()
{
    const auto pin = [](QPainter &p, const QBrush &body) {
        p.drawLine(QPointF(32, 38), QPointF(32, 60));
        p.setBrush(body);
        p.drawPolygon(QPolygonF(QVector<QPointF>{{23, 8}, {41, 8}, {45, 38}, {19, 38}}));
        p.drawLine(QPointF(17, 8), QPointF(47, 8));
        p.drawLine(QPointF(10, 38), QPointF(54, 38));
    };
    return switchIcon(picture(Ink, [&](QPainter &p) { pin(p, Coral); }),
                      picture(Faint, [&](QPainter &p) { pin(p, Qt::NoBrush); }));
}

QIcon plusIcon()
{
    return QIcon(picture(Teal, [](QPainter &p) {
        p.setPen(QPen(Teal, 9, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(32, 12), QPointF(32, 52));
        p.drawLine(QPointF(12, 32), QPointF(52, 32));
    }));
}

QIcon binIcon()
{
    return QIcon(picture(Ink, [](QPainter &p) {
        p.drawLine(QPointF(10, 18), QPointF(54, 18));
        p.drawPolyline(QPolygonF(QVector<QPointF>{{25, 18}, {25, 9}, {39, 9}, {39, 18}}));
        p.setBrush(Coral);
        p.drawPolygon(QPolygonF(QVector<QPointF>{{16, 18}, {20, 56}, {44, 56}, {48, 18}}));
    }));
}

QIcon arrowIcon(bool up)
{
    return QIcon(picture(Ink, [up](QPainter &p) {
        if (!up) {
            p.translate(0, 64);
            p.scale(1, -1);
        }
        p.drawLine(QPointF(32, 54), QPointF(32, 14));
        p.drawPolyline(QPolygonF(QVector<QPointF>{{14, 30}, {32, 10}, {50, 30}}));
    }));
}

// A layer that stays still keeps one drawing: is there a different one elsewhere that would go?
bool losesDrawings(const Layer &layer, int keptFrame)
{
    for (int i = 0; i < layer.frames.size(); ++i)
        if (i != keptFrame && !layer.frames[i].isEmpty() && !sameFrame(layer.frames[i], layer.frames[keptFrame]))
            return true;
    return false;
}

QToolButton *iconButton(const QIcon &icon, const QString &name, const QString &tip)
{
    auto *b = new QToolButton;
    b->setObjectName(name);
    b->setIcon(icon);
    b->setIconSize(QSize(16, 16));
    b->setFixedSize(24, 22);
    b->setToolTip(tip);
    b->setFocusPolicy(Qt::NoFocus);
    return b;
}

} // namespace

LayerList::LayerList(Document *doc, Canvas *canvas, QWidget *parent) : QWidget(parent), m_doc(doc), m_canvas(canvas)
{
    setFixedWidth(214);
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(4);

    auto *top = new QHBoxLayout;
    top->setSpacing(3);
    top->addWidget(new QLabel("<b>Layers</b>"));
    top->addStretch();
    auto button = [&](const QIcon &icon, const QString &name, const QString &tip, auto action) {
        QToolButton *b = iconButton(icon, name, tip);
        connect(b, &QToolButton::clicked, this, action);
        top->addWidget(b);
        return b;
    };
    m_add = button(plusIcon(), "addLayer", "Add layer: a new clear sheet on top of this one", [this] {
        const int count = m_doc->layerCount();
        m_doc->addLayer();
        if (m_doc->layerCount() != count)
            emit m_canvas->acted("addlayer");
    });
    m_delete = button(binIcon(), "deleteLayer", "Delete layer (Ctrl+Z brings it back)",
                      [this] { m_doc->removeLayer(m_doc->currentLayer()); });
    m_up = button(arrowIcon(true), "layerUp", "Move up: in front of the layer above",
                  [this] { m_doc->moveLayer(m_doc->currentLayer(), m_doc->currentLayer() + 1); });
    m_down = button(arrowIcon(false), "layerDown", "Move down: behind the layer below",
                    [this] { m_doc->moveLayer(m_doc->currentLayer(), m_doc->currentLayer() - 1); });
    column->addLayout(top);

    // The rows scroll when there are more layers than fit.
    m_scroll = new QScrollArea;
    m_scroll->setWidgetResizable(true);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->setFocusPolicy(Qt::NoFocus);
    auto *rows = new QWidget;
    rows->setObjectName("layerRows");
    // The switches in a row show their state with their picture alone, without a pressed-in look.
    rows->setStyleSheet("#layerRows { background: white; }"
                        "#layerRows QToolButton { border: none; border-radius: 3px; background: transparent; }"
                        "#layerRows QToolButton:hover { background: rgba(0,138,138,40); }");
    m_column = new QVBoxLayout(rows);
    m_column->setContentsMargins(2, 2, 2, 2);
    m_column->setSpacing(1);
    m_column->addStretch();
    m_scroll->setWidget(rows);
    column->addWidget(m_scroll, 1);

    connect(m_doc, &Document::changed, this, &LayerList::refresh);
    refresh();
}

LayerList::Row LayerList::makeRow()
{
    Row row;
    row.box = new QWidget;
    row.box->setObjectName("layerRow");
    row.box->setAttribute(Qt::WA_StyledBackground);
    row.box->installEventFilter(this);
    auto *line = new QHBoxLayout(row.box);
    line->setContentsMargins(2, 1, 2, 1);
    line->setSpacing(1);
    auto toggle = [&](const QIcon &icon, const QString &name, const QString &tip, auto action) {
        QToolButton *b = iconButton(icon, name, tip);
        b->setCheckable(true);
        connect(b, &QToolButton::clicked, this, [this, b, action](bool on) { action(layerOf(b), on); });
        line->addWidget(b);
        return b;
    };
    row.eye = toggle(eyeIcon(), "eye", "Show or hide this layer",
                     [this](int layer, bool on) { m_doc->setLayerVisible(layer, on); });
    row.lock = toggle(lockIcon(), "lock", "Lock this layer so it can't be changed by mistake",
                      [this](int layer, bool on) { m_doc->setLayerLocked(layer, on); });
    row.still = toggle(stillIcon(), "still", "Stays the same on every frame: good for backgrounds",
                       [this](int layer, bool on) { setStill(layer, on); });
    row.name = new QLabel;
    row.name->setObjectName("layerName");
    row.name->setTextFormat(Qt::PlainText);     // a name such as <b> is shown as typed
    row.name->installEventFilter(this);
    line->addSpacing(3);
    line->addWidget(row.name, 1);
    row.edit = new QLineEdit;
    row.edit->setObjectName("layerEdit");
    row.edit->setMaxLength(60);
    row.edit->hide();
    row.edit->installEventFilter(this);
    QLineEdit *edit = row.edit;
    connect(edit, &QLineEdit::editingFinished, this, [this, edit] { finishRename(layerOf(edit), true); });
    line->addWidget(row.edit, 1);
    return row;
}

int LayerList::layerOf(const QObject *part) const
{
    for (int r = 0; r < m_rows.size(); ++r)
        if (part == m_rows[r].box || part->parent() == m_rows[r].box)
            return m_rows.size() - 1 - r;
    return -1;
}

bool LayerList::eventFilter(QObject *watched, QEvent *event)
{
    // A press anywhere else in the window keeps a name being typed, even on a button that takes no focus.
    if (event->type() == QEvent::MouseButtonPress && watched->isWidgetType()
        && static_cast<QWidget *>(watched)->window() == window()) {
        for (int r = 0; r < m_rows.size(); ++r)
            if (watched != m_rows[r].edit)
                finishRename(m_rows.size() - 1 - r, true);
    }
    const int layer = layerOf(watched);
    if (layer < 0)
        return false;
    const Row &row = m_rows[m_rows.size() - 1 - layer];
    if (event->type() == QEvent::MouseButtonPress && watched != row.edit) {
        for (int i = 0; i < m_rows.size(); ++i)     // clicking another row finishes a name being typed
            finishRename(i, true);
        m_doc->setCurrentLayer(layer);
    } else if (event->type() == QEvent::MouseButtonDblClick && watched == row.name) {
        startRename(layer);
        return true;
    } else if (event->type() == QEvent::ShortcutOverride && watched == row.edit) {
        event->accept();    // while a name is being typed, keys such as Enter are not the window's shortcuts
        return true;
    } else if (event->type() == QEvent::KeyPress && watched == row.edit
               && static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
        finishRename(layer, false);
        return true;
    }
    return false;
}

void LayerList::setStill(int layer, bool on)
{
    m_canvas->stopPlayback();   // so "the drawing you can see" is the current frame's
    const Layer &l = m_doc->layers()[layer];
    if (on && losesDrawings(l, m_doc->current())) {
        QMessageBox box(QMessageBox::Question, "Keep this layer still?",
                        QString("\"%1\" has different drawings on other frames.\n\nA layer that stays still shows one "
                                "drawing on every frame. Only the drawing you can see now is kept; the others are "
                                "removed.\n\nYou can bring them back with Undo.").arg(l.name),
                        QMessageBox::NoButton, window());
        box.setTextFormat(Qt::PlainText);
        QPushButton *keep = box.addButton("Keep only this drawing", QMessageBox::AcceptRole);
        box.addButton("Cancel", QMessageBox::RejectRole);
        box.exec();
        if (box.clickedButton() != keep) {
            refresh();      // the switch goes back to off
            return;
        }
    }
    m_doc->setLayerStill(layer, on);
    if (on)
        emit m_canvas->acted("still");
}

void LayerList::startRename(int layer)
{
    const Row &row = m_rows[m_rows.size() - 1 - layer];
    row.edit->setText(m_doc->layers()[layer].name);
    row.name->hide();
    row.edit->show();
    row.edit->setFocus();
    row.edit->selectAll();
    qApp->installEventFilter(this);     // see eventFilter: a press elsewhere finishes the name
}

void LayerList::finishRename(int layer, bool keep)
{
    if (layer < 0)
        return;
    const Row &row = m_rows[m_rows.size() - 1 - layer];
    if (row.edit->isHidden())
        return;             // not being renamed; hiding the box also reports "finished" once more
    qApp->removeEventFilter(this);
    row.edit->hide();
    row.name->show();
    if (keep)
        m_doc->renameLayer(layer, row.edit->text());
    m_canvas->setFocus();
}

void LayerList::refresh()
{
    // A name still being typed was meant for the layers as they were: put it away rather than misplace it.
    for (const Row &row : std::as_const(m_rows)) {
        if (!row.edit->isHidden()) {
            row.edit->hide();
            row.name->show();
            qApp->removeEventFilter(this);
            m_canvas->setFocus();       // not whichever button happens to come next
        }
    }
    const QVector<Layer> &layers = m_doc->layers();
    while (m_rows.size() < layers.size()) {
        m_rows.append(makeRow());
        m_column->insertWidget(m_rows.size() - 1, m_rows.last().box);
    }
    while (m_rows.size() > layers.size())
        delete m_rows.takeLast().box;

    const int current = m_doc->currentLayer();
    for (int r = 0; r < m_rows.size(); ++r) {
        const int index = layers.size() - 1 - r;
        const Layer &layer = layers[index];
        const Row &row = m_rows[r];
        row.eye->setChecked(layer.visible);
        row.lock->setChecked(layer.locked);
        row.still->setChecked(layer.still);
        row.name->setText(row.name->fontMetrics().elidedText(layer.name, Qt::ElideRight, NameWidth));
        row.name->setToolTip(layer.name.toHtmlEscaped() + "<br>Double-click to rename");
        if (row.box->property("current") != QVariant(index == current)) {
            row.box->setProperty("current", index == current);
            row.box->setStyleSheet(index == current ? "#layerRow { background: #d5eeee; border: 1px solid #008a8a; "
                                                      "border-radius: 3px; }"
                                                    : "#layerRow { border: 1px solid transparent; }");
        }
    }
    bool drawn = false;
    for (const Frame &f : layers[0].frames)
        drawn = drawn || !f.isEmpty();
    m_add->setEnabled(layers.size() < Document::MaxLayers);
    m_delete->setEnabled(layers.size() > 1 || drawn);
    m_up->setEnabled(current < layers.size() - 1);
    m_down->setEnabled(current > 0);

    // Bring the current layer into view once its row has been laid out.
    if (m_seen != qMakePair(current, int(layers.size()))) {
        m_seen = qMakePair(current, int(layers.size()));
        QMetaObject::invokeMethod(this, [this] {
            m_scroll->ensureWidgetVisible(m_rows[m_rows.size() - 1 - m_doc->currentLayer()].box, 0, 2);
        }, Qt::QueuedConnection);
    }
}
