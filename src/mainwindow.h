#pragma once
#include "canvas.h"
#include "framestrip.h"
#include "tutorial.h"

#include <QHash>
#include <QMainWindow>
#include <functional>

class Autosave;
class FillPanel;
class ColorButton;
class QAction;
class QComboBox;
class QDockWidget;
class QLabel;
class QToolBar;
class QToolButton;

void applyTheme();

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();

    Canvas *canvas() const { return m_canvas; }
    Document *document() { return &m_doc; }
    Tutorial *tutorial() const { return m_tutorial; }
    void selectTool(Tool tool);
    void startTutorial(int step = 0);
    void showWelcome();
    bool openFile(const QString &path);
    bool importSwf(const QString &path);
    bool recoverWork();             // at startup: offers what a crash left behind; true if brought back

protected:
    void closeEvent(QCloseEvent *) override;

private:
    void buildToolbar();
    void buildOptions();
    void buildMenus();
    void refreshTitle();
    void pageSettings();
    void editCommand(const QString &name);
    void addOption(QToolBar *bar, Tool tool, const ToolOption &option);
    void showTool(Tool tool);
    void refreshSettings();
    void showColors();
    void buildFillPanel();
    void newDrawing();
    void openDialog(bool moviesOnly = false);
    bool save(bool askName);
    bool maybeSave();

    Document m_doc;
    Canvas *m_canvas;
    Tutorial *m_tutorial;
    QDockWidget *m_dock;
    QDockWidget *m_fillDock = nullptr;
    QAction *m_fillStyleAction = nullptr;
    QString m_file;
    QString m_suggestedName = "drawing.drift";

    FrameStrip *m_strip;
    QHash<int, QToolButton *> m_toolButtons;
    ColorButton *m_color, *m_fillColor;
    Autosave *m_autosave;
    QAction *m_colorAction, *m_fillAction;
    QVector<QPair<QAction *, Tool>> m_options;          // option widget and the tool that uses it
    QVector<std::function<void()>> m_optionRefresh;     // puts each option's current value back on show
    QLabel *m_zoomLabel, *m_hint;
    QAction *m_undo, *m_redo;
};
