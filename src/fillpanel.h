// The "Fill style" panel: one colour, a straight or round blend, or a picture, and where it sits in the shape.
// Changes go to the picked shapes (Select tool) and are used for the shapes made afterwards.
#pragma once
#include "fillstyle.h"

#include <QWidget>

class Canvas;
class ColorButton;
class FillPreview;
class QAbstractButton;
class QButtonGroup;
class QLabel;
class QPushButton;
class QSlider;

class FillPanel : public QWidget {
    Q_OBJECT
public:
    explicit FillPanel(Canvas *canvas, QWidget *parent = nullptr);

    const FillStyle &style() const { return m_style; }
    bool loadPicture(const QString &path);     // false (with a message in the panel) if it cannot be read

public slots:
    void reload();                             // shows the picked shape's fill, or the one for new shapes

private:
    friend class FillPreview;
    void chooseKind(int kind);
    void choosePicture();
    void setEnd(int end, const QColor &color);
    void apply(bool join);                     // join: part of the same drag as the change before
    void showStyle();

    Canvas *m_canvas;
    FillStyle m_style;
    bool m_ownColours = false;    // the person picked blend colours, so they are no longer made from the fill colour
    bool m_applying = false;
    bool m_sliding = false;       // a slider drag has already made a change

    QButtonGroup *m_kinds;
    ColorButton *m_from, *m_to;
    QWidget *m_colours, *m_place, *m_turnRow;
    QPushButton *m_choose;
    FillPreview *m_preview;
    QSlider *m_size, *m_angle;
    QLabel *m_target;
};
