#include "pagedialog.h"
#include "icons.h"

#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QPainter>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>
#include <iterator>

namespace {

struct Preset {
    const char *name;
    int width, height;
};

const Preset Presets[] = {
    {"Standard", 800, 600},       {"Widescreen HD", 1280, 720},  {"Full HD", 1920, 1080},
    {"Square", 1080, 1080},       {"Phone upright", 1080, 1920},
};
const int OwnSize = int(std::size(Presets));    // the last entry in the list: "My own size"

// A small picture of the page: its shape and colour, on the same grey that surrounds the real one.
class Preview : public QWidget {
public:
    explicit Preview(const PageDialog *dialog) : m_dialog(dialog)
    {
        setObjectName("preview");
        setMinimumSize(190, 150);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor(204, 208, 214));
        const QSizeF room = QSizeF(size()) - QSizeF(24, 24);
        // Even a very long, thin page stays visible.
        QRectF page(QPointF(), m_dialog->pageSize().scaled(room, Qt::KeepAspectRatio).expandedTo(QSizeF(2, 2)));
        page.moveCenter(QRectF(rect()).center());
        p.fillRect(page, m_dialog->background());
        p.setPen(QColor(90, 96, 108));
        p.drawRect(page);
    }

private:
    const PageDialog *m_dialog;
};

} // namespace

PageDialog::PageDialog(QSizeF size, const QColor &background, QWidget *parent)
    : QDialog(parent), m_original(size), m_background(background)
{
    setWindowTitle("Page settings");

    m_preset = new QComboBox;
    for (const Preset &p : Presets)
        m_preset->addItem(QString("%1  %2 x %3").arg(p.name).arg(p.width).arg(p.height));
    m_preset->addItem("My own size");
    auto spin = [](double value) {
        auto *s = new QSpinBox;
        s->setRange(1, 10000);
        s->setValue(qRound(value));
        s->setToolTip("In pixels, the little dots a screen is made of");
        return s;
    };
    m_width = spin(size.width());
    m_height = spin(size.height());
    m_colour = new QToolButton;
    m_colour->setText("Change...");
    m_colour->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_colour->setToolTip("Pick the colour of the page");
    m_preview = new Preview(this);

    auto *form = new QFormLayout;
    form->addRow("Page size", m_preset);
    form->addRow("Width", m_width);
    form->addRow("Height", m_height);
    form->addRow("Background", m_colour);
    auto *top = new QHBoxLayout;
    top->addLayout(form);
    top->addWidget(m_preview, 1);
    auto *note = new QLabel("Your drawings stay where they are. The page is only the part that shows.");
    note->setWordWrap(true);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto *column = new QVBoxLayout(this);
    column->addLayout(top, 1);
    column->addWidget(note);
    column->addWidget(buttons);

    connect(m_preset, &QComboBox::activated, this, &PageDialog::presetChosen);
    connect(m_width, &QSpinBox::valueChanged, this, &PageDialog::sizeEdited);
    connect(m_height, &QSpinBox::valueChanged, this, &PageDialog::sizeEdited);
    connect(m_colour, &QToolButton::clicked, this, &PageDialog::chooseBackground);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    sizeEdited();
    setBackground(background);
}

QSizeF PageDialog::pageSize() const
{
    // A page with an in-between size (a brought-in movie can have one) keeps it unless the numbers were changed.
    const QSize now(m_width->value(), m_height->value());
    return now == m_original.toSize() ? m_original : QSizeF(now);
}

void PageDialog::setBackground(const QColor &color)
{
    m_background = color;
    m_colour->setIcon(swatchIcon(color));
    m_preview->update();
}

void PageDialog::presetChosen(int index)
{
    if (index == OwnSize)
        return;
    m_width->setValue(Presets[index].width);
    m_height->setValue(Presets[index].height);
}

// Keeps the list saying what the numbers say, whichever of the two the user changed.
void PageDialog::sizeEdited()
{
    int match = OwnSize;
    for (int i = 0; i < OwnSize; ++i)
        if (Presets[i].width == m_width->value() && Presets[i].height == m_height->value())
            match = i;
    m_preset->setCurrentIndex(match);
    m_preview->update();
}

void PageDialog::chooseBackground()
{
    const QColor c = QColorDialog::getColor(m_background, this, "Page colour");
    if (c.isValid())
        setBackground(c);
}

bool editPage(QWidget *parent, QSizeF *size, QColor *background)
{
    PageDialog dialog(*size, *background, parent);
    if (dialog.exec() != QDialog::Accepted)
        return false;
    *size = dialog.pageSize();
    *background = dialog.background();
    return true;
}
