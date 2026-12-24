// The Words tool: click the page and type, and the words are added as shapes in the fill colour. Each word
// shape remembers what was typed, so clicking it again opens the box with everything as it was.
#include "canvas.h"
#include "textshape.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFontComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>

#include <cmath>
#include <utility>

namespace {

constexpr int MaxLetters = 4000;        // the most a saved drawing keeps of one piece of words
constexpr double MaxOwnSize = 10000;    // and the tallest lettering it keeps

// Everything the box for typing shows.
struct Lettering {
    QString text;
    QFont font;
    int size = 48;       // page units
    QColor color;
};

class TextDialog : public QDialog {
public:
    TextDialog(const Lettering &start, bool changing, int maxSize, QWidget *parent)
        : QDialog(parent), m_color(start.color)
    {
        setWindowTitle(changing ? "Change words" : "Add words");
        auto *form = new QFormLayout(this);
        m_text = new QPlainTextEdit;
        m_text->setPlaceholderText("Type your words here");
        m_text->setTabChangesFocus(true);
        m_text->setMinimumSize(340, 90);
        form->addRow(m_text);

        m_font = new QFontComboBox;
        m_font->setCurrentFont(start.font);
        form->addRow("Lettering", m_font);
        m_size = new QSpinBox;
        m_size->setRange(1, maxSize);
        m_size->setValue(start.size);
        m_size->setToolTip("How tall the letters are on the page.");
        m_bold = new QCheckBox("Bold");
        m_bold->setChecked(start.font.bold());
        m_italic = new QCheckBox("Slanted");
        m_italic->setChecked(start.font.italic());
        auto *row = new QHBoxLayout;
        row->addWidget(m_size);
        row->addWidget(m_bold);
        row->addWidget(m_italic);
        row->addStretch();
        form->addRow("Size", row);

        m_swatch = new QPushButton("Choose...");
        m_swatch->setObjectName("wordsColor");
        m_swatch->setAutoDefault(false);
        m_swatch->setToolTip("The colour of these words.");
        showColor();
        form->addRow("Colour", m_swatch);
        connect(m_swatch, &QPushButton::clicked, this, [this] { chooseColor(); });

        auto *note = new QLabel("To change these words later, click them again with the Words tool. Rubbing "
                                "out part of them turns them into plain shapes.");
        note->setWordWrap(true);
        note->setStyleSheet("color: gray;");
        form->addRow(note);

        auto *tooLong = new QLabel(QString("That is too much for one piece of words. Keep it to %1 letters or fewer.")
                                       .arg(MaxLetters));
        tooLong->setObjectName("wordsTooLong");
        tooLong->setWordWrap(true);
        tooLong->hide();
        form->addRow(tooLong);

        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
        m_done = buttons->addButton(changing ? "Save changes" : "Add to page", QDialogButtonBox::AcceptRole);
        form->addRow(buttons);
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(m_text, &QPlainTextEdit::textChanged, this, [this, tooLong] {
            const QString text = m_text->toPlainText();
            tooLong->setVisible(text.size() > MaxLetters);
            m_done->setEnabled(!text.trimmed().isEmpty() && text.size() <= MaxLetters);
        });
        m_done->setEnabled(false);
        m_text->setPlainText(start.text);
        m_text->selectAll();
        m_text->setFocus();
    }

    Lettering lettering() const
    {
        Lettering l;
        l.text = m_text->toPlainText();
        l.font = m_font->currentFont();
        l.font.setBold(m_bold->isChecked());
        l.font.setItalic(m_italic->isChecked());
        l.size = m_size->value();
        l.color = m_color;
        return l;
    }

private:
    void showColor()
    {
        QPixmap chip(32, 16);
        chip.fill(m_color);
        m_swatch->setIcon(chip);
        m_swatch->setIconSize(chip.size());
    }

    void chooseColor()
    {
        QColorDialog dialog(m_color, this);
        dialog.setWindowTitle("Colour of the words");
        dialog.setOptions(QColorDialog::ShowAlphaChannel | QColorDialog::DontUseNativeDialog);
        if (dialog.exec() != QDialog::Accepted)
            return;
        m_color = dialog.currentColor();
        showColor();
    }

    QPlainTextEdit *m_text;
    QFontComboBox *m_font;
    QSpinBox *m_size;
    QCheckBox *m_bold, *m_italic;
    QPushButton *m_swatch, *m_done;
    QColor m_color;
};

// How much the words have been stretched in height since they were typed.
double heightScale(const EditableText &w)
{
    const double s = std::hypot(w.place.m21(), w.place.m22());
    return s > 1e-9 ? s : 1;
}

// The box around a word shape, upright in the word's own coordinates.
QRectF ownBox(const Stroke &s)
{
    return s.words->place.inverted().map(s.path).boundingRect();
}

class TextTool : public CanvasTool {
public:
    using CanvasTool::CanvasTool;

    bool press(const Pointer &p) override
    {
        m_at = p.doc;
        m_pressed = wordsAt(p.doc);
        return true;      // the box for typing opens when the button is let go
    }

    void release(const Pointer &) override
    {
        point(-1);
        const int pressed = std::exchange(m_pressed, -1);
        if (pressed >= 0)
            change(pressed);
        else if (pressed != Gone)
            add();
    }

    void cancel() override { m_pressed = -1; }
    void hover(const Pointer &p) override { point(wordsAt(p.doc)); }
    void deactivate() override { point(-1); }
    // An undo or a step to another frame while the button is held: the number pressed may now mean other words.
    void documentChanged() override
    {
        if (m_pressed >= 0)
            m_pressed = Gone;
        point(-1);
    }

    // A dashed box around words that a click would open again.
    void paint(QPainter &p, const QRectF &) override
    {
        const Frame &drawing = std::as_const(*doc).strokes();
        if (m_over < 0 || m_over >= drawing.size() || !drawing[m_over].words || !doc->canDraw())
            return;
        const double pad = 4 * canvas->pixel();
        const QRectF box = drawing[m_over].path.boundingRect().adjusted(-pad, -pad, pad, pad);
        p.save();
        p.setBrush(Qt::NoBrush);
        QPen pen(QColor(0, 150, 150), 1.5, Qt::DashLine);
        pen.setCosmetic(true);
        p.setPen(pen);
        p.drawRect(box);
        p.restore();
    }

    QCursor cursor() const override { return Qt::IBeamCursor; }

private:
    // The topmost words under a point of the current drawing, or -1. The whole box counts, so a click
    // between two letters finds them too.
    int wordsAt(QPointF point) const
    {
        const Frame &drawing = std::as_const(*doc).strokes();
        for (int i = drawing.size() - 1; i >= 0; --i) {
            const Stroke &s = drawing[i];
            if (!s.words || s.isInstance() || !s.words->place.isInvertible())
                continue;
            const double pad = 3 * canvas->pixel() / heightScale(*s.words);
            if (ownBox(s).adjusted(-pad, -pad, pad, pad).contains(s.words->place.inverted().map(point)))
                return i;
        }
        return -1;
    }

    void point(int shape)
    {
        if (shape == m_over)
            return;
        m_over = shape;
        canvas->update();
    }

    void add()
    {
        Lettering start = m_lettering;
        start.color = canvas->settings.fillColor;
        TextDialog dialog(start, false, int(MaxOwnSize), canvas->window());
        if (dialog.exec() != QDialog::Accepted || dialog.lettering().text.trimmed().isEmpty())
            return;
        const Lettering l = dialog.lettering();
        m_lettering = l;
        m_lettering.text.clear();      // the font and size are remembered for the next words
        Stroke shape = textShape(l.text, l.font, l.size, m_at, l.color);
        if (shape.path.isEmpty()) {
            nothingToDraw();
            return;
        }
        shape.words = QSharedPointer<const EditableText>::create(
            EditableText{l.text, l.font.family(), double(l.size), l.color, l.font.bold(), l.font.italic(),
                         QTransform::fromTranslate(m_at.x(), m_at.y())});
        doc->checkpoint();
        doc->strokes().append(shape);
        doc->commit();
        emit canvas->acted("text");
    }

    void change(int index)
    {
        const Stroke old = std::as_const(*doc).strokes().value(index);
        if (!old.words)
            return;
        const EditableText was = *old.words;
        const double scale = heightScale(was);

        Lettering start;
        start.text = was.text;
        start.font = QFont(was.family);
        start.font.setBold(was.bold);
        start.font.setItalic(was.italic);
        start.size = qRound(qBound(1.0, was.size * scale, 20000.0));
        // Never offer a height that a saved drawing could not keep.
        const int maxSize = qMax(start.size, qRound(qBound(1.0, MaxOwnSize * scale, 20000.0)));
        start.color = old.color;      // it may have been recoloured since it was typed

        TextDialog dialog(start, true, maxSize, canvas->window());
        const Lettering shown = dialog.lettering();     // a font this computer lacks shows as another one
        if (dialog.exec() != QDialog::Accepted)
            return;
        const Lettering l = dialog.lettering();
        if (l.text.trimmed().isEmpty())
            return;

        EditableText w = was;
        w.text = l.text;
        if (l.font.family() != shown.font.family())
            w.family = l.font.family();
        w.bold = l.font.bold();
        w.italic = l.font.italic();
        if (l.size != start.size)
            w.size = qMin(l.size / scale, MaxOwnSize);
        w.color = l.color;
        const bool recoloured = l.color != start.color;
        if (!recoloured && w.text == was.text && w.family == was.family && w.bold == was.bold
            && w.italic == was.italic && w.size == was.size)
            return;                   // nothing changed: no undo step

        QFont font(w.family);
        font.setBold(w.bold);
        font.setItalic(w.italic);
        const Stroke typed = textShape(w.text, font, w.size, QPointF(0, 0), l.color);
        if (typed.path.isEmpty()) {
            nothingToDraw();
            return;
        }
        Stroke shape = transformed(typed, w.place);
        if (!recoloured)
            shape.brush = old.brush;
        shape.words = QSharedPointer<const EditableText>::create(w);
        doc->checkpoint();
        doc->strokes()[index] = shape;
        doc->commit();
        emit canvas->acted("text");
    }

    // Some symbols (many emoji) have no outline to turn into a shape.
    void nothingToDraw()
    {
        emit canvas->notice("Those symbols cannot be drawn as shapes. Try ordinary letters or another lettering.");
    }

    static constexpr int Gone = -2;
    QPointF m_at;
    int m_pressed = -1;          // the words that were pressed, -1 for somewhere to add new ones, or Gone
    int m_over = -1;             // the words under the pointer
    Lettering m_lettering;
};

} // namespace

CanvasTool *makeTextTool(Canvas *canvas) { return new TextTool(canvas); }
