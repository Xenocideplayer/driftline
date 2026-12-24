#include "symbolpanel.h"

#include "icons.h"
#include "palette.h"
#include "render.h"
#include "selection.h"

#include <QAction>
#include <QActionGroup>
#include <QDropEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <numeric>

namespace {

const char *DragType = "application/x-driftline-symbol";
const QSize Thumb(48, 48);

// The list of symbols; a row can be dragged onto the page.
class SymbolList : public QListWidget {
public:
    using QListWidget::QListWidget;

protected:
    QStringList mimeTypes() const override { return {DragType}; }
    QMimeData *mimeData(const QList<QListWidgetItem *> &items) const override
    {
        if (items.isEmpty())
            return nullptr;
        auto *data = new QMimeData;
        data->setData(DragType, QByteArray::number(items.first()->data(Qt::UserRole).toInt()));
        return data;
    }
};

// Enter and Esc finish a name being typed; without this the window's own shortcuts would take them
// (Enter plays the animation).
class NameDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

protected:
    bool eventFilter(QObject *editor, QEvent *event) override
    {
        if (event->type() == QEvent::ShortcutOverride) {
            const int key = static_cast<QKeyEvent *>(event)->key();
            if (key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Escape) {
                event->accept();
                return true;
            }
        }
        return QStyledItemDelegate::eventFilter(editor, event);
    }
};

QPushButton *button(const QString &text, const QString &name, const QString &tip)
{
    auto *b = new QPushButton(text);
    b->setObjectName(name);
    b->setToolTip(tip);
    b->setFocusPolicy(Qt::NoFocus);
    b->setAutoDefault(false);
    return b;
}

} // namespace

// ---------- editing one symbol ----------

SymbolEditor::SymbolEditor(Document *doc, int symbol, const ToolSettings &settings, QWidget *parent)
    : QDialog(parent), m_doc(doc), m_symbol(symbol)
{
    setObjectName("symbolEditor");
    const Symbol *found = doc->symbol(symbol);
    const QString name = found ? found->name : QString();
    setWindowTitle("Editing symbol: " + name);
    resize(960, 700);

    // Room around the shapes to add more, with the symbol's middle in the middle of the page.
    const QRectF box = doc->instance(symbol).path.boundingRect();
    const QSizeF page(qBound(doc->page.width(), 3 * qMax(qAbs(box.left()), qAbs(box.right())), 10000.0),
                      qBound(doc->page.height(), 3 * qMax(qAbs(box.top()), qAbs(box.bottom())), 10000.0));
    m_origin = QPointF(page.width() / 2, page.height() / 2);
    Layer layer;
    layer.name = "Symbol";
    Frame shapes;
    if (found)
        for (const Stroke &s : found->shapes)
            shapes.append(transformed(s, QTransform::fromTranslate(m_origin.x(), m_origin.y())));
    layer.frames = {shapes};
    m_edit.adopt({layer}, {1}, page, doc->background, doc->fps(), doc->symbols());
    m_opened = m_edit.drawing(0, 0);

    m_canvas = new Canvas(&m_edit);
    m_canvas->settings = settings;

    auto *column = new QVBoxLayout(this);
    auto *note = new QLabel("Every copy of this symbol will change with what you do here. "
                            "Press <b>Done</b> when you are happy.");
    note->setWordWrap(true);
    column->addWidget(note);

    auto *bar = new QHBoxLayout;
    auto *lineColor = new ColorButton("Line");
    auto *fillColor = new ColorButton("Fill");
    lineColor->setColor(settings.color);
    fillColor->setColor(settings.fillColor);
    lineColor->setFocusPolicy(Qt::NoFocus);
    fillColor->setFocusPolicy(Qt::NoFocus);
    connect(lineColor, &ColorButton::colorChosen, m_canvas, &Canvas::setLineColor);
    connect(fillColor, &ColorButton::colorChosen, m_canvas, &Canvas::setFillColor);
    connect(m_canvas, &Canvas::settingsChanged, this, [this, lineColor, fillColor] {
        lineColor->setColor(m_canvas->settings.color);
        fillColor->setColor(m_canvas->settings.fillColor);
    });
    bar->addWidget(lineColor);
    bar->addWidget(fillColor);
    bar->addWidget(new QLabel("Thickness"));
    auto *width = new QSlider(Qt::Horizontal);
    width->setRange(1, 60);
    width->setValue(qRound(settings.width));
    width->setFixedWidth(130);
    width->setFocusPolicy(Qt::NoFocus);
    connect(width, &QSlider::sliderReleased, this, [this] { sel::endSlide(m_canvas); });
    connect(width, &QSlider::valueChanged, this, [this, width](int value) {
        if (!width->isSliderDown())
            sel::endSlide(m_canvas);
        m_canvas->settings.width = value;
        m_canvas->settingsEdited();
    });
    bar->addWidget(width);
    bar->addStretch(1);
    auto *undo = button("Undo", "editorUndo", "Take back the last change (Ctrl+Z)");
    auto *redo = button("Redo", "editorRedo", "Put it back again (Ctrl+Y)");
    connect(undo, &QPushButton::clicked, m_canvas, &Canvas::undo);
    connect(redo, &QPushButton::clicked, m_canvas, &Canvas::redo);
    bar->addWidget(undo);
    bar->addWidget(redo);
    column->addLayout(bar);

    auto *middle = new QHBoxLayout;
    auto *tools = new QGridLayout;
    tools->setSpacing(2);
    auto *group = new QActionGroup(this);
    int place = 0;
    for (const ToolInfo &info : toolList()) {
        auto *action = new QAction(toolIcon(info.tool), info.name, group);
        action->setCheckable(true);
        action->setShortcut(info.key);
        action->setToolTip(QString("%1 (%2)\n%3").arg(info.name, QKeySequence(info.key).toString(), info.hint));
        const Tool tool = info.tool;
        connect(action, &QAction::triggered, m_canvas, [this, tool] { m_canvas->setTool(tool); });
        connect(m_canvas, &Canvas::toolChanged, action, [action, tool](Tool now) {
            if (now == tool)
                action->setChecked(true);
        });
        addAction(action);
        auto *b = new QToolButton;
        b->setDefaultAction(action);
        b->setMinimumWidth(62);
        b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        b->setIconSize(QSize(24, 24));
        b->setFocusPolicy(Qt::NoFocus);
        tools->addWidget(b, place / 2, place % 2);
        ++place;
    }
    tools->setRowStretch(place / 2 + 1, 1);
    middle->addLayout(tools);
    middle->addWidget(m_canvas, 1);
    column->addLayout(middle, 1);

    auto shortcut = [this](const QList<QKeySequence> &keys, auto slot) {
        auto *a = new QAction(this);
        a->setShortcuts(keys);
        connect(a, &QAction::triggered, this, slot);
        addAction(a);
    };
    shortcut({QKeySequence(QKeySequence::Undo)}, [this] { m_canvas->undo(); });
    shortcut({QKeySequence("Ctrl+Y"), QKeySequence("Ctrl+Shift+Z")}, [this] { m_canvas->redo(); });
    shortcut({QKeySequence("Ctrl+="), QKeySequence("Ctrl++")}, [this] { m_canvas->zoomBy(2); });
    shortcut({QKeySequence("Ctrl+-")}, [this] { m_canvas->zoomBy(0.5); });
    shortcut({QKeySequence("Ctrl+1")}, [this] { m_canvas->setZoom(1); });
    shortcut({QKeySequence("Ctrl+0")}, [this] { m_canvas->fitPage(); });
    const QPair<QKeySequence, const char *> commands[] = {
        {QKeySequence::Cut, "cut"},          {QKeySequence::Copy, "copy"},
        {QKeySequence::Paste, "paste"},      {QKeySequence("Ctrl+D"), "duplicate"},
        {QKeySequence::Delete, "delete"},    {QKeySequence::SelectAll, "selectall"}};
    for (const auto &c : commands) {
        const QString command = c.second;
        shortcut({c.first}, [this, command] {
            if (command == "paste" || command == "selectall")
                m_canvas->setTool(Tool::Select);
            m_canvas->command(command);
        });
    }

    auto *ends = new QHBoxLayout;
    auto *hint = new QLabel;
    connect(m_canvas, &Canvas::notice, hint, &QLabel::setText);
    ends->addWidget(hint, 1);
    auto *cancel = button("Cancel", "editorCancel", "Leave the symbol as it was.");
    auto *done = button("Done", "editorDone", "Keep the changes; every copy follows.");
    connect(cancel, &QPushButton::clicked, this, &SymbolEditor::reject);
    connect(done, &QPushButton::clicked, this, &SymbolEditor::accept);
    ends->addWidget(cancel);
    ends->addWidget(done);
    column->addLayout(ends);

    m_canvas->setTool(Tool::Select);
    m_canvas->setFocus();
}

SymbolEditor::~SymbolEditor()
{
    delete m_canvas;             // before the drawing it shows
}

bool SymbolEditor::edited() const { return !sameFrame(m_edit.drawing(0, 0), m_opened); }

void SymbolEditor::accept()
{
    if (edited()) {
        Frame shapes;
        for (const Stroke &s : m_edit.drawing(0, 0))
            shapes.append(transformed(s, QTransform::fromTranslate(-m_origin.x(), -m_origin.y())));
        if (shapes.isEmpty()) {
            QMessageBox::information(this, "Nothing left",
                                     "A symbol needs at least one shape. To get rid of it, press Cancel and "
                                     "then Delete in the Symbols panel.");
            return;
        }
        if (!m_doc->setSymbolShapes(m_symbol, shapes, m_edit.symbols())) {
            QMessageBox::information(this, "That can't be done",
                                     "A symbol can't have a copy of itself inside it, or symbols nested too "
                                     "deeply. Remove that copy and try again.");
            return;
        }
    }
    QDialog::accept();
}

void SymbolEditor::reject()
{
    if (edited()
        && QMessageBox::question(this, "Throw the changes away?", "Leave the symbol the way it was before?",
                                 QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
               != QMessageBox::Yes)
        return;
    QDialog::reject();
}

// Esc and Enter are for drawing here; they must not close the window by accident.
void SymbolEditor::keyPressEvent(QKeyEvent *e)
{
    if (e->key() != Qt::Key_Escape && e->key() != Qt::Key_Return && e->key() != Qt::Key_Enter)
        QDialog::keyPressEvent(e);
}

// ---------- the library panel ----------

SymbolPanel::SymbolPanel(Canvas *canvas, QWidget *parent)
    : QDockWidget("Symbols", parent), m_canvas(canvas), m_doc(canvas->document())
{
    setObjectName("symbolPanel");
    setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable);

    auto *body = new QWidget;
    auto *column = new QVBoxLayout(body);
    column->setContentsMargins(6, 4, 6, 6);

    auto *make = button("Make symbol", "symbolMake", "Turn the picked shapes into a symbol you can reuse (F8).");
    column->addWidget(make);

    m_empty = new QLabel("No symbols yet.\nPick some shapes with Select (V), then press Make symbol. "
                         "Draw it once, use it as often as you like.");
    m_empty->setWordWrap(true);
    column->addWidget(m_empty);

    m_list = new SymbolList;
    m_list->setObjectName("symbolList");
    m_list->setItemDelegate(new NameDelegate(m_list));
    m_list->installEventFilter(this);
    // Once a name is typed the keys belong to the page again (arrows nudge the copy just made). Connected
    // after setItemDelegate, so the list has already taken the focus back from the name box.
    connect(m_list->itemDelegate(), &QAbstractItemDelegate::closeEditor, this, [this] {
        if (m_list->hasFocus())
            m_canvas->setFocus();
    });
    m_list->setIconSize(Thumb);
    m_list->setDragEnabled(true);
    m_list->setDragDropMode(QAbstractItemView::DragOnly);
    m_list->setEditTriggers(QAbstractItemView::EditKeyPressed);
    m_list->setToolTip("Drag a symbol onto the page, or double-click to change it.");
    column->addWidget(m_list, 1);

    auto *grid = new QGridLayout;
    m_place = button("Place", "symbolPlace", "Put a copy in the middle of the page.");
    m_edit = button("Edit", "symbolEdit", "Change the symbol; every copy changes with it.");
    m_rename = button("Rename", "symbolRename", "Give the symbol another name.");
    m_delete = button("Delete", "symbolDelete",
                      "Take it out of the library. Its copies stay on the page as ordinary shapes.");
    auto *apart = button("Break apart", "symbolBreak",
                         "Turn the picked copy back into ordinary shapes you can change on their own (Ctrl+B).");
    grid->addWidget(m_place, 0, 0);
    grid->addWidget(m_edit, 0, 1);
    grid->addWidget(m_rename, 1, 0);
    grid->addWidget(m_delete, 1, 1);
    grid->addWidget(apart, 2, 0, 1, 2);
    column->addLayout(grid);
    // Scrolls rather than making a small window grow when other panels are open too.
    auto *scroll = new QScrollArea;
    scroll->setWidget(body);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setMinimumWidth(body->minimumSizeHint().width() + 24);
    setWidget(scroll);

    connect(make, &QPushButton::clicked, this, &SymbolPanel::makeFromPicked);
    connect(m_place, &QPushButton::clicked, this, &SymbolPanel::placeCurrent);
    connect(m_edit, &QPushButton::clicked, this, [this] { edit(currentSymbol()); });
    connect(m_rename, &QPushButton::clicked, this, &SymbolPanel::renameCurrent);
    connect(m_delete, &QPushButton::clicked, this, &SymbolPanel::removeCurrent);
    connect(apart, &QPushButton::clicked, this, &SymbolPanel::breakPicked);
    connect(m_list, &QListWidget::currentRowChanged, this, &SymbolPanel::updateButtons);
    connect(m_list, &QListWidget::itemDoubleClicked, this,
            [this](QListWidgetItem *item) { edit(item->data(Qt::UserRole).toInt()); });
    connect(m_list, &QListWidget::itemChanged, this, [this](QListWidgetItem *item) {
        const int id = item->data(Qt::UserRole).toInt();
        // Renaming moves no shapes, so what is picked on the page stays picked.
        const QVector<int> picked = sel::selection(m_canvas);
        if (m_doc->renameSymbol(id, item->text()))
            sel::select(m_canvas, picked);
        if (const Symbol *s = m_doc->symbol(id)) {          // an empty name is refused: show the old one again
            const QSignalBlocker quiet(m_list);
            item->setText(s->name);
        }
    });
    connect(m_doc, &Document::changed, this, &SymbolPanel::refresh);

    m_canvas->setAcceptDrops(true);
    m_canvas->installEventFilter(this);
    refresh();
    updateButtons();             // an empty library "has not changed", so refresh() leaves them lit
}

QPixmap SymbolPanel::thumbnail(const Symbol &symbol) const
{
    QPixmap pm(Thumb);
    pm.fill(m_doc->background);
    const QRectF box = m_doc->instance(symbol.id).path.boundingRect();
    const double side = qMax(qMax(box.width(), box.height()), 1.0) * 1.15;
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(Thumb.width() / 2.0, Thumb.height() / 2.0);
    p.scale(Thumb.width() / side, Thumb.width() / side);
    p.translate(-box.center());
    // A small budget: every symbol in the library gets one of these pictures at once.
    paintShapes(p, symbol.shapes, box.adjusted(-side, -side, side, side), m_doc->symbols(), QColor(), 0, 2000);
    return pm;
}

void SymbolPanel::refresh()
{
    const QVector<Symbol> &symbols = m_doc->symbols();
    if (symbols.constData() == m_seen.constData() && symbols.size() == m_list->count())
        return;                  // the library has not changed
    m_seen = symbols;
    const int chosen = currentSymbol();
    {
        // Rows are reused: this can run while one of them is being renamed.
        const QSignalBlocker quiet(m_list);
        while (m_list->count() > symbols.size())
            delete m_list->takeItem(m_list->count() - 1);
        while (m_list->count() < symbols.size()) {
            auto *item = new QListWidgetItem(m_list);
            item->setFlags(item->flags() | Qt::ItemIsEditable);
        }
        for (int i = 0; i < symbols.size(); ++i) {
            QListWidgetItem *item = m_list->item(i);
            item->setData(Qt::UserRole, symbols[i].id);
            item->setText(symbols[i].name);
            item->setIcon(QIcon(thumbnail(symbols[i])));
            if (symbols[i].id == chosen)
                m_list->setCurrentRow(i);
        }
    }
    m_empty->setVisible(symbols.isEmpty());
    updateButtons();
}

int SymbolPanel::currentSymbol() const
{
    const QListWidgetItem *item = m_list->currentItem();
    return item ? item->data(Qt::UserRole).toInt() : 0;
}

void SymbolPanel::updateButtons()
{
    const bool chosen = currentSymbol() != 0;
    for (QPushButton *b : {m_place, m_edit, m_rename, m_delete})
        b->setEnabled(chosen);
}

bool SymbolPanel::ready()
{
    if (m_canvas->isDragging())
        return false;
    m_canvas->setFocus();        // first, so that a name still being typed is kept
    m_canvas->stopPlayback();
    if (m_doc->canDraw())
        return true;
    emit m_canvas->notice("This layer is locked or hidden. Pick another layer first.");
    return false;
}

void SymbolPanel::makeFromPicked()
{
    if (!ready())
        return;
    const QVector<int> picked = m_canvas->tool() == Tool::Select ? sel::selection(m_canvas) : QVector<int>();
    if (picked.isEmpty()) {
        emit m_canvas->notice("Pick one or more shapes with the Select tool first.");
        return;
    }
    const int id = m_doc->convertToSymbol(picked, QString());
    if (!id) {
        emit m_canvas->notice("That could not be made into a symbol.");
        return;
    }
    const Frame &frame = std::as_const(*m_doc).strokes();
    for (int i = 0; i < frame.size(); ++i)
        if (frame[i].isInstance() && frame[i].use->symbol == id)
            sel::select(m_canvas, {i});
    emit m_canvas->acted("symbol");
    show();
    for (int i = 0; i < m_list->count(); ++i)
        if (m_list->item(i)->data(Qt::UserRole).toInt() == id)
            m_list->setCurrentRow(i);
    renameCurrent();             // ready to type a name; Enter or clicking elsewhere keeps the one shown
}

void SymbolPanel::place(int symbol, QPointF at)
{
    if (!m_doc->symbol(symbol) || !ready())
        return;
    const QRectF box = m_doc->instance(symbol).path.boundingRect();
    // Never exactly on top of another copy, where it could not be seen.
    const Frame &frame = std::as_const(*m_doc).strokes();
    const double same = m_canvas->pixel(), step = 20 * m_canvas->pixel();
    for (bool moved = true; moved;) {
        moved = false;
        for (const Stroke &s : frame)
            if (s.isInstance() && s.use->symbol == symbol
                && (s.path.boundingRect().center() - at).manhattanLength() < same) {
                at += QPointF(step, step);
                moved = true;
            }
    }
    const QPointF shift = at - box.center();
    const Stroke copy = m_doc->instance(symbol, QTransform::fromTranslate(shift.x(), shift.y()));
    m_doc->checkpoint();
    m_doc->strokes().append(copy);
    m_doc->commit();
    m_canvas->setTool(Tool::Select);
    sel::select(m_canvas, {int(std::as_const(*m_doc).strokes().size()) - 1});
    m_canvas->setFocus();
}

void SymbolPanel::placeCurrent()
{
    const QPointF middle = m_canvas->toDoc(QPointF(m_canvas->width() / 2.0, m_canvas->height() / 2.0));
    place(currentSymbol(), QPointF(qBound(0.0, middle.x(), m_doc->page.width()),
                                   qBound(0.0, middle.y(), m_doc->page.height())));
}

void SymbolPanel::edit(int symbol)
{
    if (!m_doc->symbol(symbol) || m_canvas->isDragging())
        return;
    m_canvas->stopPlayback();
    SymbolEditor editor(m_doc, symbol, m_canvas->settings, window());
    editor.exec();
    m_canvas->setFocus();
}

void SymbolPanel::renameCurrent()
{
    if (QListWidgetItem *item = m_list->currentItem()) {
        show();
        m_list->setFocus();
        m_list->editItem(item);
    }
}

void SymbolPanel::removeCurrent()
{
    if (m_canvas->isDragging())
        return;
    m_canvas->stopPlayback();
    if (m_doc->removeSymbol(currentSymbol()))
        emit m_canvas->notice("Symbol deleted. Its copies are now ordinary shapes. Undo brings it back.");
    else
        emit m_canvas->notice("That symbol has too many copies to turn into shapes. Delete some copies first.");
}

void SymbolPanel::breakPicked()
{
    if (!ready())
        return;
    const QVector<int> picked = m_canvas->tool() == Tool::Select ? sel::selection(m_canvas) : QVector<int>();
    const Frame before = std::as_const(*m_doc).strokes();
    Frame after;
    QVector<int> parts;
    bool any = false;
    for (int i = 0; i < before.size(); ++i) {
        const bool mine = picked.contains(i);
        const Symbol *found = mine && before[i].isInstance() ? m_doc->symbol(before[i].use->symbol) : nullptr;
        if (found) {
            any = true;
            for (const Stroke &part : found->shapes) {
                parts.append(after.size());
                after.append(transformed(part, before[i].use->place));
            }
        } else {
            if (mine)
                parts.append(after.size());
            after.append(before[i]);
        }
    }
    if (!any) {
        emit m_canvas->notice("Pick a copy of a symbol with the Select tool first.");
        return;
    }
    m_doc->checkpoint();
    m_doc->strokes() = after;    // one undo step, however many copies were picked
    m_doc->commit();
    sel::select(m_canvas, parts);
}

// Symbols dropped on the page, and a double-click on a copy to change its symbol.
bool SymbolPanel::eventFilter(QObject *watched, QEvent *event)
{
    // With the library in use, Delete means the chosen symbol, not whatever is picked out on the page.
    if (watched == m_list && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        if ((key == Qt::Key_Delete || key == Qt::Key_Backspace) && currentSymbol()) {
            if (event->type() == QEvent::KeyPress)
                removeCurrent();
            event->accept();
            return true;
        }
    }
    if (watched == m_canvas) {
        if (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove
            || event->type() == QEvent::Drop) {
            auto *drop = static_cast<QDropEvent *>(event);
            if (drop->mimeData()->hasFormat(DragType)) {
                drop->setDropAction(Qt::CopyAction);
                drop->accept();
                if (event->type() == QEvent::Drop)
                    place(drop->mimeData()->data(DragType).toInt(), m_canvas->toDoc(drop->position()));
                return true;
            }
        } else if (event->type() == QEvent::MouseButtonDblClick && m_canvas->tool() == Tool::Select
                   && static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton && m_doc->canDraw()) {
            const QVector<int> picked = sel::selection(m_canvas);
            const Frame &frame = std::as_const(*m_doc).strokes();
            const QPointF at = m_canvas->toDoc(static_cast<QMouseEvent *>(event)->position());
            if (picked.size() == 1 && frame[picked[0]].isInstance() && frame[picked[0]].path.contains(at)) {
                const int symbol = frame[picked[0]].use->symbol;
                QTimer::singleShot(0, this, [this, symbol] { edit(symbol); });
                return true;
            }
        }
    }
    return QDockWidget::eventFilter(watched, event);
}

void addSymbolLibrary(QMainWindow *window, Canvas *canvas)
{
    auto *panel = new SymbolPanel(canvas, window);
    window->addDockWidget(Qt::RightDockWidgetArea, panel);
    panel->hide();

    QMenu *menu = window->menuBar()->addMenu("S&ymbols");
    QAction *make = menu->addAction("&Make a symbol from what is picked");
    make->setShortcut(QKeySequence("F8"));
    QObject::connect(make, &QAction::triggered, panel, &SymbolPanel::makeFromPicked);
    QAction *apart = menu->addAction("&Break apart the picked copy");
    apart->setShortcut(QKeySequence("Ctrl+B"));
    QObject::connect(apart, &QAction::triggered, panel, &SymbolPanel::breakPicked);
    menu->addSeparator();
    QAction *showIt = panel->toggleViewAction();
    showIt->setText("Show the symbol &library");
    showIt->setShortcut(QKeySequence("Ctrl+L"));
    menu->addAction(showIt);
}
