// The symbol library: draw something once, then place as many copies of it as you like. Changing the
// symbol changes every copy. The panel lists the symbols; editing one opens its own small drawing window.
#pragma once
#include "canvas.h"

#include <QDialog>
#include <QDockWidget>

class QLabel;
class QListWidget;
class QListWidgetItem;
class QMainWindow;
class QPushButton;

// Draws the shapes of one symbol by themselves, with the usual tools.
class SymbolEditor : public QDialog {
    Q_OBJECT
public:
    SymbolEditor(Document *doc, int symbol, const ToolSettings &settings, QWidget *parent = nullptr);
    ~SymbolEditor() override;

    Canvas *canvas() const { return m_canvas; }
    Document *document() { return &m_edit; }

    void accept() override;      // Done: every copy takes on the new shapes
    void reject() override;      // Cancel: asks first when something was changed

protected:
    void keyPressEvent(QKeyEvent *) override;

private:
    Document *m_doc;
    int m_symbol;
    Document m_edit;             // a one-frame drawing holding only the symbol's shapes
    Canvas *m_canvas;
    bool edited() const;         // whether the shapes differ from those it opened with
    Frame m_opened;
    QPointF m_origin;            // where the symbol's (0, 0) sits on that drawing
};

class SymbolPanel : public QDockWidget {
    Q_OBJECT
public:
    SymbolPanel(Canvas *canvas, QWidget *parent = nullptr);

    void makeFromPicked();       // the picked shapes become a new symbol
    void place(int symbol, QPointF at);
    void placeCurrent();         // a copy of the chosen symbol in the middle of the view
    void edit(int symbol);
    void renameCurrent();
    void removeCurrent();        // its copies stay, as ordinary shapes
    void breakPicked();          // the picked copies turn into ordinary shapes
    int currentSymbol() const;   // the one chosen in the list, or 0

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void refresh();
    void updateButtons();
    bool ready();                // stops playing and says why when nothing can be put on the page
    QPixmap thumbnail(const Symbol &symbol) const;

    Canvas *m_canvas;
    Document *m_doc;
    QListWidget *m_list;
    QLabel *m_empty;
    QPushButton *m_place, *m_edit, *m_rename, *m_delete;
    QVector<Symbol> m_seen;      // the library as last listed
};

// Adds the library panel (hidden until wanted) and its "Symbols" menu to the window.
void addSymbolLibrary(QMainWindow *window, Canvas *canvas);
