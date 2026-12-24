// Page settings: how big the page is and what colour it has.
#pragma once
#include <QColor>
#include <QDialog>
#include <QSizeF>

class QComboBox;
class QSpinBox;
class QToolButton;

class PageDialog : public QDialog {
    Q_OBJECT
public:
    PageDialog(QSizeF size, const QColor &background, QWidget *parent = nullptr);

    QSizeF pageSize() const;
    QColor background() const { return m_background; }
    void setBackground(const QColor &color);

private:
    void presetChosen(int index);
    void sizeEdited();
    void chooseBackground();

    QComboBox *m_preset;
    QSpinBox *m_width, *m_height;
    QToolButton *m_colour;
    QWidget *m_preview;
    QSizeF m_original;
    QColor m_background;
};

// Shows the dialog. True if the user pressed OK; *size and *background then hold what they chose.
// Apply it with Document::setPage, which makes it one undo step.
bool editPage(QWidget *parent, QSizeF *size, QColor *background);
