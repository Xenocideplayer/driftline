// Picking colours: Driftline's own palette, the colours used lately, and the button with its pop-up.
#pragma once
#include <QColor>
#include <QToolButton>
#include <QVector>
#include <QWidget>

namespace swatches {

constexpr int Columns = 10;
constexpr int MaxRecent = 10;

QVector<QColor> colors();               // a row of greys, then four rows of hues from pale to dark
QVector<QColor> recent();               // newest first; remembered between runs
void remember(const QColor &color);
// An invalid colour is drawn as "no colour": a white box with a red diagonal.
void paint(QPainter &painter, const QRectF &box, const QColor &color);

} // namespace swatches

// The pop-up under a colour button. Arrow keys move, Enter picks, Esc closes.
class ColorPopup : public QWidget {
    Q_OBJECT
public:
    enum Kind { Swatch, NoColor, More };
    struct Cell {
        Kind kind;
        QColor color;
        QRect rect;
    };

    ColorPopup(const QColor &current, bool allowNone, QWidget *parent);
    const QVector<Cell> &cells() const { return m_cells; }
    int active() const { return m_active; }    // the cell under the mouse or reached with the arrow keys

signals:
    void picked(const QColor &color);          // invalid means "no colour"
    void moreWanted();

protected:
    void paintEvent(QPaintEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void leaveEvent(QEvent *) override;

private:
    int cellAt(QPoint point) const;
    int vertical(int cell, int direction) const;
    void setActive(int cell);
    void choose(int cell);

    QVector<Cell> m_cells;
    QColor m_current;
    QRect m_recentLabel;
    int m_active = -1;
};

// A toolbar button showing one colour ("Line", "Fill"); clicking it opens the pop-up.
class ColorButton : public QToolButton {
    Q_OBJECT
public:
    explicit ColorButton(const QString &label, bool allowNone = false, QWidget *parent = nullptr);
    QColor color() const { return m_color; }
    void setColor(const QColor &color);        // shows it without announcing it; invalid means "no colour"
    void setAllowNone(bool on) { m_allowNone = on; }     // whether the pop-up offers "No colour"

signals:
    void colorChosen(const QColor &color);     // the person picked one; invalid means "no colour"

private:
    void openPopup();
    void askForMore();
    void choose(const QColor &color);

    QColor m_color;
    bool m_allowNone;
};
