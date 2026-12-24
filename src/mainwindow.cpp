#include "mainwindow.h"
#include "autosave.h"
#include "exportdialog.h"
#include "fillpanel.h"
#include "icons.h"
#include "pagedialog.h"
#include "palette.h"
#include "recentfiles.h"
#include "soundlane.h"
#include "selection.h"
#include "swfimport.h"
#include "symbolpanel.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QScrollArea>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QSignalBlocker>
#include <QSlider>
#include <QStatusBar>
#include <QStyle>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

void applyTheme()
{
    // One light look on every system, so the icons and page always read well.
    QApplication::setStyle("Fusion");
    QPalette p(QColor(238, 240, 243), QColor(238, 240, 243));
    p.setColor(QPalette::WindowText, QColor(28, 36, 48));
    p.setColor(QPalette::Text, QColor(28, 36, 48));
    p.setColor(QPalette::ButtonText, QColor(28, 36, 48));
    p.setColor(QPalette::Base, Qt::white);
    p.setColor(QPalette::Highlight, QColor(0, 138, 138));
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::ToolTipBase, QColor(255, 255, 225));
    p.setColor(QPalette::ToolTipText, Qt::black);
    p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(150, 155, 165));
    p.setColor(QPalette::Disabled, QPalette::WindowText, QColor(150, 155, 165));
    QApplication::setPalette(p);
}

MainWindow::MainWindow() : m_doc(this)
{
    setWindowIcon(appIcon());
    resize(1180, 760);
    m_canvas = new Canvas(&m_doc);
    m_autosave = new Autosave(&m_doc, [this] { return m_file; }, this);
    m_autosave->busy = [this] { return m_canvas->isDragging(); };

    m_tutorial = new Tutorial;
    m_dock = new QDockWidget("Tutorial", this);
    auto *steps = new QScrollArea;     // long steps scroll rather than making a small window grow
    steps->setWidget(m_tutorial);
    steps->setWidgetResizable(true);
    steps->setFrameShape(QFrame::NoFrame);
    steps->setFocusPolicy(Qt::NoFocus);
    steps->setMinimumWidth(270);
    m_dock->setWidget(steps);
    m_dock->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable);
    addDockWidget(Qt::RightDockWidgetArea, m_dock);
    m_dock->hide();

    // The page with the frame strip underneath. The strip is a fixed dock so that it also runs under the side
    // panels: opening one then takes room from the page only, and a small window does not have to grow.
    setCentralWidget(m_canvas);
    m_strip = new FrameStrip(&m_doc, m_canvas);
    auto *timeline = new QDockWidget(this);
    timeline->setObjectName("timelineDock");
    timeline->setTitleBarWidget(new QWidget);
    timeline->setFeatures(QDockWidget::NoDockWidgetFeatures);
    timeline->setAllowedAreas(Qt::BottomDockWidgetArea);
    timeline->toggleViewAction()->setVisible(false);    // not something to switch off
    // The dock's dividing line takes the place of as much of the strip's top margin, so the page keeps its size.
    QMargins margins = m_strip->layout()->contentsMargins();
    margins.setTop(qMax(0, margins.top() - style()->pixelMetric(QStyle::PM_DockWidgetSeparatorExtent, nullptr, this)));
    m_strip->layout()->setContentsMargins(margins);
    timeline->setWidget(m_strip);
    addDockWidget(Qt::BottomDockWidgetArea, timeline);

    m_hint = new QLabel;
    m_zoomLabel = new QLabel;
    buildToolbar();
    buildOptions();
    buildMenus();
    buildFillPanel();

    statusBar()->addWidget(m_hint, 1);
    // Stays up for as long as backups are failing: a passing message would be too easy to miss.
    auto *backupTrouble = new QLabel;
    backupTrouble->setObjectName("backupTrouble");
    backupTrouble->setStyleSheet("color:#b3261e; font-weight:bold;");
    backupTrouble->hide();
    statusBar()->addPermanentWidget(backupTrouble);
    connect(m_autosave, &Autosave::troubleChanged, this, [backupTrouble](const QString &reason) {
        backupTrouble->setText("\u26A0 No backup is being made. Save your work.");
        backupTrouble->setToolTip(reason);
        backupTrouble->setVisible(!reason.isEmpty());
    });
    statusBar()->addPermanentWidget(m_zoomLabel);

    connect(m_canvas, &Canvas::zoomChanged, this, [this](double z) {
        m_zoomLabel->setText(QString("Zoom %1%  ").arg(z * 100, 0, 'f', z < 1 ? 1 : 0));
    });
    connect(m_canvas, &Canvas::acted, m_tutorial, &Tutorial::notify);
    connect(m_canvas, &Canvas::notice, this, [this](const QString &text) { statusBar()->showMessage(text, 6000); });
    connect(m_canvas, &Canvas::toolChanged, this, &MainWindow::showTool);
    connect(m_canvas, &Canvas::settingsChanged, this, &MainWindow::refreshSettings);
    connect(&m_doc, &Document::changed, this, &MainWindow::refreshTitle);
    connect(&m_doc, &Document::statusChanged, this, &MainWindow::refreshTitle);
    setContextMenuPolicy(Qt::PreventContextMenu);    // Qt's own menu can hide the tools with no way back
    connect(m_tutorial, &Tutorial::closed, m_dock, &QWidget::hide);
    connect(m_dock, &QDockWidget::visibilityChanged, this, [this](bool) {
        if (m_dock->isHidden())
            m_tutorial->stop();
    });
    connect(m_tutorial, &Tutorial::highlightTool, this, [this](int tool) {
        m_strip->setPointing(tool == Tutorial::PointAtFrames);
        for (auto it = m_toolButtons.begin(); it != m_toolButtons.end(); ++it) {
            it.value()->setProperty("point", it.key() == tool);
            it.value()->style()->unpolish(it.value());
            it.value()->style()->polish(it.value());
        }
    });

    selectTool(Tool::Pencil);
    m_canvas->setFocus();
    refreshTitle();
    m_zoomLabel->setText("Zoom 100%  ");
}

void MainWindow::buildToolbar()
{
    auto *bar = new QToolBar("Tools");
    bar->setMovable(false);
    bar->setStyleSheet(
        "QToolButton { min-width: 58px; padding: 3px; border: 2px solid transparent; border-radius: 6px; }"
        "QToolButton:hover { background: rgba(0,138,138,40); }"
        "QToolButton:checked { background: rgba(0,138,138,80); border-color: #008a8a; }"
        "QToolButton[point=\"true\"] { border: 3px solid #f0603c; }");
    addToolBar(Qt::LeftToolBarArea, bar);
    // Two columns, so every tool is in view even in a small window.
    auto *box = new QWidget;
    auto *grid = new QGridLayout(box);
    grid->setContentsMargins(2, 2, 2, 2);
    grid->setSpacing(2);
    auto *group = new QActionGroup(this);
    int place = 0;
    for (const ToolInfo &info : toolList()) {
        auto *action = new QAction(toolIcon(info.tool), info.name, group);
        action->setCheckable(true);
        action->setShortcut(info.key);
        action->setToolTip(QString("%1 (%2)\n%3").arg(info.name, QKeySequence(info.key).toString(), info.hint));
        const Tool t = info.tool;
        connect(action, &QAction::triggered, this, [this, t] { selectTool(t); });
        auto *button = new QToolButton;
        button->setDefaultAction(action);
        button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        button->setIconSize(QSize(28, 28));
        grid->addWidget(button, place / 2, place % 2);
        ++place;
        m_toolButtons[int(t)] = button;
    }
    grid->setRowStretch(place / 2 + 1, 1);
    bar->addWidget(box);
}

void MainWindow::addOption(QToolBar *bar, Tool tool, const ToolOption &option)
{
    QWidget *widget = nullptr;
    const auto changed = [this, set = option.set](int value) {
        set(value);
        m_canvas->settingsEdited();
        showColors();
    };
    if (option.kind == ToolOption::Slider) {
        auto *slider = new QSlider(Qt::Horizontal);
        slider->setRange(option.low, option.high);
        slider->setValue(option.get());
        slider->setFixedWidth(130);
        // One drag of a slider is one undo step for what is picked; the next drag or click is another.
        connect(slider, &QSlider::sliderReleased, this, [this] { sel::endSlide(m_canvas); });
        connect(slider, &QSlider::valueChanged, this, [this, slider, changed](int value) {
            if (!slider->isSliderDown())
                sel::endSlide(m_canvas);
            changed(value);
        });
        m_optionRefresh.append([slider, get = option.get] {
            const QSignalBlocker quiet(slider);
            slider->setValue(get());
        });
        widget = slider;
    } else if (option.kind == ToolOption::Check) {
        auto *check = new QCheckBox(option.label);
        check->setChecked(option.get());
        connect(check, &QCheckBox::toggled, this, changed);
        m_optionRefresh.append([check, get = option.get] {
            const QSignalBlocker quiet(check);
            check->setChecked(get());
        });
        widget = check;
    } else {
        auto *combo = new QComboBox;
        combo->addItems(option.choices);
        combo->setCurrentIndex(option.get());
        connect(combo, &QComboBox::currentIndexChanged, this, changed);
        m_optionRefresh.append([combo, get = option.get] {
            const QSignalBlocker quiet(combo);
            combo->setCurrentIndex(get());
        });
        widget = combo;
    }
    widget->setFocusPolicy(Qt::NoFocus);
    widget->setToolTip(option.tip);
    auto *box = new QWidget;
    auto *row = new QHBoxLayout(box);
    row->setContentsMargins(6, 0, 6, 0);
    if (option.kind != ToolOption::Check)
        row->addWidget(new QLabel(option.label));
    row->addWidget(widget);
    box->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    m_options.append({bar->addWidget(box), tool});
}

void MainWindow::buildOptions()
{
    auto *file = new QToolBar("File");
    file->setMovable(false);
    file->setToolButtonStyle(Qt::ToolButtonTextOnly);
    addToolBar(Qt::TopToolBarArea, file);
    file->addAction("New", this, &MainWindow::newDrawing);
    file->addAction("Open", this, [this] { openDialog(); });
    file->addAction("Save", this, [this] { save(false); });
    file->addSeparator();
    m_undo = file->addAction("Undo", m_canvas, &Canvas::undo);
    m_redo = file->addAction("Redo", m_canvas, &Canvas::redo);
    file->addSeparator();
    file->addAction("Zoom in", this, [this] { m_canvas->zoomBy(2); });
    file->addAction("Zoom out", this, [this] { m_canvas->zoomBy(0.5); });
    file->addAction("Fit page", m_canvas, &Canvas::fitPage);
    file->addAction("Tutorial", this, [this] { startTutorial(); });

    addToolBarBreak();
    auto *bar = new QToolBar("Tool settings");
    bar->setMovable(false);
    bar->setMinimumHeight(34);       // the same height whichever tool's options are showing
    addToolBar(Qt::TopToolBarArea, bar);

    auto colorButton = [&](const QString &text, const QString &tip, bool fill) {
        auto *button = new ColorButton(text);
        button->setToolTip(tip);
        button->setFocusPolicy(Qt::NoFocus);
        connect(button, &ColorButton::colorChosen, this, [this, fill](const QColor &c) {
            // "No colour" (rectangles and ovals only) switches that part off and keeps the colour for later.
            if (!c.isValid()) {
                (fill ? m_canvas->settings.shapeFill : m_canvas->settings.shapeLine) = false;
                refreshSettings();
                m_canvas->update();
                return;
            }
            fill ? m_canvas->setFillColor(c) : m_canvas->setLineColor(c);
            m_tutorial->notify("color");
        });
        return button;
    };
    m_color = colorButton("Line", "The colour of the lines you draw.", false);
    m_colorAction = bar->addWidget(m_color);
    m_fillColor = colorButton("Fill", "The colour used to fill shapes in.", true);
    m_fillAction = bar->addWidget(m_fillColor);
    auto *style = new QToolButton;
    style->setObjectName("fillStyle");
    style->setText("Fill style");
    style->setCheckable(true);
    style->setToolTip("Blends of colour and picture fills.");
    style->setFocusPolicy(Qt::NoFocus);
    m_fillStyleAction = bar->addWidget(style);
    bar->addSeparator();

    for (const ToolInfo &info : toolList()) {
        const QVector<ToolOption> options = m_canvas->toolObject(info.tool)->options();
        for (const ToolOption &option : options)
            addOption(bar, info.tool, option);
    }
    refreshSettings();
}

void MainWindow::refreshSettings()
{
    showColors();
    for (const auto &refresh : std::as_const(m_optionRefresh))
        refresh();
}

// Rectangles and ovals can do without a line or a fill; their buttons then show "no colour".
void MainWindow::showColors()
{
    const ToolSettings &set = m_canvas->settings;
    const bool shape = m_canvas->tool() == Tool::Rect || m_canvas->tool() == Tool::Oval;
    m_color->setAllowNone(shape);
    m_fillColor->setAllowNone(shape);
    m_color->setColor(shape && !set.shapeLine ? QColor() : set.color);
    m_fillColor->setColor(shape && !set.shapeFill ? QColor() : set.fillColor);
}

void MainWindow::buildFillPanel()
{
    auto *panel = new FillPanel(m_canvas);
    auto *scroll = new QScrollArea;
    scroll->setWidget(panel);
    scroll->setFocusPolicy(Qt::NoFocus);       // a click on the panel leaves the keys with the page
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setMinimumWidth(panel->sizeHint().width() + 24);
    m_fillDock = new QDockWidget("Fill style", this);
    m_fillDock->setObjectName("fillDock");
    m_fillDock->setWidget(scroll);
    m_fillDock->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable);
    addDockWidget(Qt::RightDockWidgetArea, m_fillDock);
    m_fillDock->hide();
    auto *button = findChild<QToolButton *>("fillStyle");
    connect(button, &QToolButton::clicked, this, [this](bool on) {
        m_fillDock->setVisible(on);
        if (on)
            findChild<FillPanel *>()->reload();
    });
    connect(m_fillDock, &QDockWidget::visibilityChanged, this,
            [this, button](bool) { button->setChecked(!m_fillDock->isHidden()); });
}

void MainWindow::buildMenus()
{
    auto add = [this](QMenu *menu, const QString &text, const QKeySequence &key, auto slot) {
        QAction *a = menu->addAction(text);
        a->setShortcut(key);
        connect(a, &QAction::triggered, this, slot);
        return a;
    };

    QMenu *file = menuBar()->addMenu("&File");
    add(file, "&New", QKeySequence::New, [this] { newDrawing(); });
    add(file, "&Open...", QKeySequence::Open, [this] { openDialog(); });
    recent::attach(file->addMenu("Open &recent"), [this](const QString &path) {
        m_canvas->interrupt();
        if (maybeSave())
            openFile(path);
    });
    add(file, "&Import Flash movie (.swf)...", {}, [this] { openDialog(true); });
    add(file, "&Save", QKeySequence::Save, [this] { save(false); });
    add(file, "Save &as...", QKeySequence("Ctrl+Shift+S"), [this] { save(true); });
    file->addSeparator();
    add(file, "&Export (GIF, video, pictures)...", QKeySequence("Ctrl+E"), [this] {
        m_canvas->interrupt();
        if (showExportDialog(this, &m_doc, m_doc.current()))
            m_tutorial->notify("export");
    });
    #ifdef Q_OS_WIN
    const char *addSound = "Add a so&und (WAV or MP3)...";
#else
    const char *addSound = "Add a so&und (WAV)...";
#endif
    add(file, addSound, {}, [this] { m_strip->findChild<SoundLane *>()->chooseSound(); });
    add(file, "&Page size and colour...", {}, [this] { pageSettings(); });
    file->addSeparator();
    add(file, "E&xit", QKeySequence("Ctrl+Q"), [this] { close(); });

    QMenu *edit = menuBar()->addMenu("&Edit");
    add(edit, "&Undo", QKeySequence::Undo, [this] { m_canvas->undo(); });
    QAction *redo = add(edit, "&Redo", {}, [this] { m_canvas->redo(); });
    redo->setShortcuts({QKeySequence("Ctrl+Y"), QKeySequence("Ctrl+Shift+Z")});
    edit->addSeparator();
    add(edit, "Cu&t", QKeySequence::Cut, [this] { editCommand("cut"); });
    add(edit, "&Copy", QKeySequence::Copy, [this] { editCommand("copy"); });
    add(edit, "&Paste", QKeySequence::Paste, [this] { editCommand("paste"); });
    add(edit, "&Duplicate", QKeySequence("Ctrl+D"), [this] { editCommand("duplicate"); });
    add(edit, "De&lete", QKeySequence::Delete, [this] { editCommand("delete"); });
    edit->addSeparator();
    add(edit, "Select &all", QKeySequence::SelectAll, [this] { editCommand("selectall"); });

    QMenu *frame = menuBar()->addMenu("F&rames");
    add(frame, "&New frame", QKeySequence("N"), [this] { m_canvas->addFrame(false); });
    add(frame, "&Copy frame", QKeySequence("D"), [this] { m_canvas->addFrame(true); });
    add(frame, "&Delete frame", {}, [this] { m_canvas->removeFrame(); });
    frame->addSeparator();
    add(frame, "&Previous frame", {}, [this] { m_canvas->goToFrame(m_canvas->shownFrame() - 1); })
        ->setShortcuts({QKeySequence(Qt::Key_Left), QKeySequence(Qt::Key_Comma)});
    add(frame, "Ne&xt frame", {}, [this] { m_canvas->goToFrame(m_canvas->shownFrame() + 1); })
        ->setShortcuts({QKeySequence(Qt::Key_Right), QKeySequence(Qt::Key_Period)});
    add(frame, "P&lay / stop", {}, [this] { m_canvas->togglePlayback(); })
        ->setShortcuts({QKeySequence(Qt::Key_Return), QKeySequence(Qt::Key_Enter)});
    add(frame, "&Onion skin on/off", QKeySequence("K"), [this] { m_strip->toggleOnion(); });

    QMenu *view = menuBar()->addMenu("&View");
    add(view, "Zoom &in", {}, [this] { m_canvas->zoomBy(2); })
        ->setShortcuts({QKeySequence("Ctrl+="), QKeySequence("Ctrl++")});
    add(view, "Zoom &out", QKeySequence("Ctrl+-"), [this] { m_canvas->zoomBy(0.5); });
    add(view, "&Actual size", QKeySequence("Ctrl+1"), [this] { m_canvas->setZoom(1); });
    add(view, "&Fit page", QKeySequence("Ctrl+0"), [this] { m_canvas->fitPage(); });

    addSymbolLibrary(this, m_canvas);   // the Symbols menu and panel

    QMenu *help = menuBar()->addMenu("&Help");
    add(help, "&Tutorial (from the start)", QKeySequence("F1"), [this] { startTutorial(); });
    add(help, "&Continue tutorial", {}, [this] { startTutorial(QSettings().value("tutorial/step", 0).toInt()); });
    add(help, "&Shortcuts", {}, [this] {
        QString text = "<table cellpadding=3>";
        for (const ToolInfo &t : toolList())
            text += QString("<tr><td><b>%1</b></td><td>%2</td></tr>").arg(QKeySequence(t.key).toString(), t.name);
        text += "<tr><td><b>Shift while dragging</b></td><td>Level lines, squares and circles</td></tr>"
                "<tr><td><b>Space + drag</b></td><td>Move the page</td></tr>"
                "<tr><td><b>Mouse wheel</b></td><td>Zoom</td></tr>"
                "<tr><td><b>Ctrl+Z / Ctrl+Y</b></td><td>Undo / redo</td></tr>"
                "<tr><td><b>Ctrl+C / Ctrl+V</b></td><td>Copy / paste what is picked</td></tr>"
                "<tr><td><b>Ctrl+D / Delete</b></td><td>Duplicate / remove what is picked</td></tr>"
                "<tr><td><b>Shift + click</b></td><td>Pick several shapes (Select tool)</td></tr>"
                "<tr><td><b>Arrow keys</b></td><td>Nudge what is picked (Shift: further)</td></tr>"
                "<tr><td><b>Esc</b></td><td>Let go of what is picked, or stop what you are doing</td></tr>"
                "<tr><td><b>Ctrl+S / Ctrl+E</b></td><td>Save / export a GIF, video or picture</td></tr>"
                "<tr><td><b>N / D</b></td><td>New frame / copy frame</td></tr>"
                "<tr><td><b>Left / Right</b></td><td>Previous / next frame</td></tr>"
                "<tr><td><b>Enter</b></td><td>Play or stop the animation</td></tr>"
                "<tr><td><b>K</b></td><td>Onion skin on or off</td></tr>"
                "<tr><td><b>, / .</b></td><td>Previous / next frame, even with shapes picked</td></tr>"
                "<tr><td><b>Ctrl+X / Ctrl+A</b></td><td>Cut / select all</td></tr>"
                "<tr><td><b>F8 / Ctrl+B</b></td><td>Make a symbol / break a copy apart</td></tr>"
                "<tr><td><b>Ctrl+L</b></td><td>Show the symbol library</td></tr>"
                "<tr><td><b>Ctrl+= / Ctrl+-</b></td><td>Zoom in / out</td></tr>"
                "<tr><td><b>Ctrl+0 / Ctrl+1</b></td><td>Fit the page / actual size</td></tr>"
                "<tr><td><b>Ctrl+N / Ctrl+O</b></td><td>New / open a drawing</td></tr></table>";
        QMessageBox::information(this, "Shortcuts", text);
    });
    add(help, "&About Driftline", {}, [this] {
        QMessageBox::about(this, "About Driftline",
                           QString("<b>Driftline %1</b><br>A friendly vector drawing and animation pad."
                                   "<br><br>Built with Qt " QT_VERSION_STR ".")
                               .arg(QApplication::applicationVersion()));
    });
}

void MainWindow::selectTool(Tool tool) { m_canvas->setTool(tool); }

// The canvas says which tool is active; the toolbar, the options and the hint follow.
void MainWindow::showTool(Tool tool)
{
    const ToolInfo &info = toolInfo(tool);
    m_toolButtons[int(tool)]->defaultAction()->setChecked(true);
    statusBar()->clearMessage();
    m_hint->setText(info.hint);
    m_colorAction->setVisible(info.usesLine);
    m_fillAction->setVisible(info.usesFill);
    // Words and the picker take one colour only.
    m_fillStyleAction->setVisible(info.usesFill && tool != Tool::Text && tool != Tool::Eyedropper);
    showColors();
    for (const auto &o : std::as_const(m_options))
        o.first->setVisible(o.second == tool);
}

// Cut, copy, paste and friends belong to the Select tool, which keeps track of what is picked.
void MainWindow::editCommand(const QString &name)
{
    if ((name == "paste" || name == "selectall") && m_canvas->tool() != Tool::Select)
        selectTool(Tool::Select);
    if (!m_canvas->command(name) && m_canvas->tool() != Tool::Select)
        statusBar()->showMessage("Choose the Select tool and click a shape first.", 5000);
}

void MainWindow::pageSettings()
{
    m_canvas->interrupt();
    QSizeF size = m_doc.page;
    QColor background = m_doc.background;
    if (!editPage(this, &size, &background))
        return;
    const bool resized = size != m_doc.page;
    m_doc.setPage(size, background);
    if (resized)
        m_canvas->fitPage();
}

bool MainWindow::recoverWork()
{
    QString file;
    if (!m_autosave->offerRecovery(this, &file))
        return false;
    m_file = file;
    refreshTitle();
    m_canvas->fitPage();
    return true;
}

void MainWindow::refreshTitle()
{
    const QString name = m_file.isEmpty() ? "Untitled" : QFileInfo(m_file).completeBaseName();
    setWindowTitle(name + (m_doc.isModified() ? "*" : "") + " - Driftline");
    m_undo->setEnabled(m_doc.canUndo());
    m_redo->setEnabled(m_doc.canRedo());
}

bool MainWindow::maybeSave()
{
    if (!m_doc.isModified())
        return true;
    const auto answer = QMessageBox::question(this, "Keep your changes?",
                                              "Save the changes to this drawing first?",
                                              QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
                                              QMessageBox::Save);
    if (answer == QMessageBox::Save)
        return save(false);
    return answer == QMessageBox::Discard;
}

void MainWindow::newDrawing()
{
    m_canvas->interrupt();
    if (!maybeSave())
        return;
    m_file.clear();
    m_suggestedName = "drawing.drift";
    m_doc.clear();
    m_canvas->fitPage();
}

bool MainWindow::openFile(const QString &path)
{
    m_canvas->interrupt();
    if (QFileInfo(path).suffix().compare("swf", Qt::CaseInsensitive) == 0)
        return importSwf(path);
    QString error;
    if (!m_doc.load(path, &error)) {
        QMessageBox::warning(this, "Couldn't open that", error);
        return false;
    }
    // In full, so that a backup still knows where this is when started from another folder.
    m_file = QFileInfo(path).absoluteFilePath();
    recent::add(path);
    refreshTitle();
    m_canvas->fitPage();
    return true;
}

bool MainWindow::importSwf(const QString &path)
{
    QFile f(path);
    SwfMovie movie;
    QString error;
    bool ok = f.open(QIODevice::ReadOnly);
    if (!ok)
        error = f.errorString();
    else if (f.size() > 64 * 1024 * 1024)
        ok = false, error = "The file is too large.";
    else
        ok = readSwf(f.readAll(), &movie, &error);
    if (!ok) {
        QMessageBox::warning(this, "Couldn't open that", error);
        return false;
    }
    m_canvas->stopPlayback();
    // No file name yet, so saving asks where and never writes over the movie.
    m_file.clear();
    m_suggestedName = QFileInfo(path).completeBaseName() + ".drift";
    m_doc.adopt(movie.layers, movie.holds, movie.page, movie.background, movie.fps, movie.symbols, movie.sounds);
    refreshTitle();
    m_canvas->fitPage();
    statusBar()->showMessage(QString("Brought in %1 frame(s) on %2 layer(s) from the Flash movie")
                                 .arg(m_doc.frameCount()).arg(m_doc.layerCount()), 6000);
    if (!movie.notes.isEmpty())
        QMessageBox::information(this, "Some things didn't come across", movie.notes.join("\n"));
    return true;
}

void MainWindow::openDialog(bool moviesOnly)
{
    m_canvas->interrupt();
    if (!maybeSave())
        return;
    const QString path = QFileDialog::getOpenFileName(
        this, moviesOnly ? "Import Flash movie" : "Open drawing", QString(),
        moviesOnly ? "Flash movies (*.swf);;All files (*)" : "Drawings and Flash movies (*.drift *.swf);;All files (*)");
    if (!path.isEmpty())
        openFile(path);
}

bool MainWindow::save(bool askName)
{
    m_canvas->interrupt();
    QString path = m_file;
    if (path.isEmpty() || askName) {
        path = QFileDialog::getSaveFileName(this, "Save drawing", path.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)
                                                              + "/" + m_suggestedName : path,
                                            "Driftline drawings (*.drift)");
        if (path.isEmpty())
            return false;
        if (QFileInfo(path).suffix().compare("drift", Qt::CaseInsensitive) != 0) {
            path += ".drift";
            // The dialog asked about the name as typed, not about this one.
            if (QFileInfo::exists(path)
                && QMessageBox::question(this, "Replace the drawing?",
                                         QFileInfo(path).fileName() + " is already there. Replace it?")
                       != QMessageBox::Yes)
                return false;
        }
    }
    QString error;
    if (!m_doc.save(path, &error)) {
        QMessageBox::warning(this, "Couldn't save", error);
        return false;
    }
    m_file = path;
    recent::add(path);
    refreshTitle();
    statusBar()->showMessage("Saved " + path, 4000);
    m_tutorial->notify("save");
    return true;
}

void MainWindow::startTutorial(int step)
{
    m_dock->show();
    m_tutorial->start(step);
}

void MainWindow::showWelcome()
{
    QMessageBox box(this);
    box.setWindowTitle("Welcome to Driftline");
    box.setIconPixmap(appIcon().pixmap(64, 64));
    box.setText("<h3>Welcome to Driftline</h3>"
                "Draw with smooth lines that stay sharp at any zoom, colour them in, and bring them to "
                "life with frames, layers and onion skin.<br><br>"
                "New here? The tutorial walks you through it while you try it, "
                "in about ten minutes.");
    QPushButton *tour = box.addButton("Take the tutorial", QMessageBox::AcceptRole);
    box.addButton("Skip, just draw", QMessageBox::RejectRole);
    auto *again = new QCheckBox("Don't show this again");
    again->setChecked(true);
    box.setCheckBox(again);
    box.setDefaultButton(tour);
    box.exec();
    QSettings().setValue("welcome/hide", again->isChecked());
    if (box.clickedButton() == tour)
        startTutorial();
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    m_canvas->setFocus();      // a name still being typed is taken first, so it counts as a change
    if (maybeSave())
        e->accept();
    else
        e->ignore();
}
