// The list of layers at the left of the timeline: show, lock, keep still, rename, add, delete, reorder.
#pragma once
#include "canvas.h"

#include <QWidget>

class QLabel;
class QLineEdit;
class QScrollArea;
class QToolButton;
class QVBoxLayout;

class LayerList : public QWidget {
    Q_OBJECT
public:
    LayerList(Document *doc, Canvas *canvas, QWidget *parent = nullptr);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct Row {
        QWidget *box;
        QToolButton *eye, *lock, *still;
        QLabel *name;
        QLineEdit *edit;
    };
    Row makeRow();
    int layerOf(const QObject *part) const;   // which layer a row, or anything inside it, belongs to
    void refresh();
    void setStill(int layer, bool on);
    void startRename(int layer);
    void finishRename(int layer, bool keep);

    Document *m_doc;
    Canvas *m_canvas;
    QScrollArea *m_scroll;
    QVBoxLayout *m_column;
    QVector<Row> m_rows;                      // top layer first, the way they are stacked on the page
    QToolButton *m_add, *m_delete, *m_up, *m_down;
    QPair<int, int> m_seen{-1, 0};            // the current layer and layer count last scrolled into view
};
