#include "tutorial.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

const QVector<TutorialStep> &Tutorial::steps()
{
    static const QVector<TutorialStep> list = [] {
        const int pencil = int(Tool::Pencil), eraser = int(Tool::Eraser), strip = Tutorial::PointAtFrames;
        const QString a = "1. First lines", b = "2. Smooth drawing", c = "3. Rubbing out",
                      d = "4. Looking closer", g = "5. Shapes and colour", h = "6. Changing what you drew",
                      e = "7. Frames and onion skin", l = "8. Layers and timing", f = "9. Keep your work";
        return QVector<TutorialStep>{
            {a, "Welcome",
             "The white area is your <b>page</b>. Your <b>tools</b> are on the left; we'll start with "
             "the Pencil. The strip underneath holds your <b>frames</b> and <b>layers</b>.<br><br>You can't break anything: "
             "<b>Ctrl+Z</b> undoes your last step, as many times as you like.<br><br>Press "
             "<b>Next</b> to begin.", {}, -1},
            {a, "Draw your first line",
             "Click the <b>Pencil</b> (outlined on the left).<br><br>Now put the pointer on the page, "
             "<b>hold the left mouse button</b>, move, and let go.", {"pencil"}, pencil},
            {a, "Take it back",
             "Press <b>Ctrl+Z</b> (or the Undo button at the top) to remove that line.<br><br>"
             "<b>Ctrl+Y</b> brings it back.", {"undo"}, -1},
            {b, "Watch it smooth out",
             "Draw a long, wobbly curve. The wobbles smooth out as you go, and the line settles into "
             "a clean curve when you let go.", {"pencil"}, pencil},
            {b, "More or less smoothing",
             "At the top, drag the <b>Smoothing</b> slider. Low keeps every detail of your hand; "
             "high makes flowing curves.<br><br>Change it, then draw another line.", {"smoothing"}, -1},
            {b, "Tidy shapes",
             "At the top, set <b>Pencil style</b> to <b>Tidy shapes</b>. Now draw a rough circle, box, "
             "triangle or straight line and let go.<br><br>Driftline works out what you meant. Set it "
             "back to <b>Smooth</b> for ordinary drawing.", {"tidy"}, pencil},
            {b, "Colour and thickness",
             "At the top, click the <b>Line</b> colour button and pick one. The <b>Thickness</b> slider "
             "sets how heavy the next line is.", {"color"}, -1},
            {c, "The eraser",
             "Pick the <b>Eraser</b> and drag across a line. Only the part you touch is removed.",
             {"erase"}, eraser},
            {c, "Remove a whole line",
             "Tick <b>Whole lines</b> at the top. Now one touch removes the entire line.<br><br>Untick "
             "it when you want to trim again.", {"wholeerase"}, eraser},
            {d, "Zoom right in",
             "Roll the <b>mouse wheel</b> over a detail. Lines stay sharp however close you go, "
             "because they're stored as curves, not dots.", {"zoom"}, -1},
            {d, "Move around",
             "Hold the <b>Space bar</b> and drag to slide the page.<br><br><b>Ctrl+0</b> or <b>Fit "
             "page</b> brings the whole page back.", {"pan"}, -1},
            {g, "Straight lines",
             "Pick the <b>Line</b> tool and drag across the page.<br><br>Hold <b>Shift</b> while you drag "
             "to keep the line level, upright or on a neat diagonal.", {"line"}, int(Tool::Line)},
            {g, "Boxes and ovals",
             "Pick <b>Rectangle</b> or <b>Oval</b> and drag from one corner to the other. <b>Shift</b> "
             "gives a perfect square or circle.<br><br>The edge takes the <b>Line colour</b> and the "
             "inside takes the <b>Fill colour</b>; both are at the top.", {"rect", "oval"}, int(Tool::Rect)},
            {g, "Paint with the brush",
             "The <b>Brush</b> paints solid marks in the Fill colour. Drag to paint.<br><br><b>Size</b> "
             "at the top makes it broader. With a pen tablet, pressing harder makes the mark wider.",
             {"brush"}, int(Tool::Brush)},
            {g, "Pour colour in",
             "With the <b>Pencil</b>, draw a closed shape such as a circle. Then pick the <b>Bucket</b> "
             "and click inside it.<br><br>If the colour spills out, the outline has a gap: press "
             "<b>Ctrl+Z</b>, then set <b>Close gaps</b> at the top to Medium or Large, or finish the outline.",
             {"fill"}, int(Tool::Bucket)},
            {g, "Blends and pictures",
             "Pick <b>Rectangle</b>, press <b>Fill style</b> at the top and choose <b>Straight blend</b>. "
             "Now draw a box: one colour fades into another.<br><br><b>Picture</b> fills a shape with a photo. "
             "Choose <b>One colour</b> to go back.", {"fillstyle"}, int(Tool::Rect)},
            {g, "Borrow a colour",
             "Pick the <b>Picker</b> and click anything on the page. Its colour becomes your Line or "
             "Fill colour, ready to use again.", {"pick"}, int(Tool::Eyedropper)},
            {g, "Add words",
             "Pick <b>Words</b>, click where they should start, type, and press <b>Add to page</b>."
             "<br><br>The words take the Fill colour and become shapes like the rest of your drawing.",
             {"text"}, int(Tool::Text)},
            {h, "Pick it up and move it",
             "Choose the <b>Select</b> tool. Click a shape to pick it, then drag it somewhere else."
             "<br><br>Hold <b>Shift</b> and click to pick several. The small squares around what is "
             "picked stretch it, and <b>Delete</b> removes it.",
             {"move"}, int(Tool::Select)},
            {h, "Bend a line",
             "Click an empty part of the page so nothing is picked. Now put the pointer on the "
             "<b>middle of a line</b> and drag: the line bends like a wire.<br><br>Drag the <b>end</b> "
             "of a line, or a corner, to move just that point.", {"bend"}, int(Tool::Select)},
            {h, "Stretch and turn",
             "Click inside a box or oval to pick it. Drag a small <b>square</b> to stretch it, the <b>round knob</b> "
             "above to turn it, or a <b>slanted knob</b> to lean it over.",
             {"scale", "turn", "slant"}, int(Tool::Select)},
            {h, "Copy and paste",
             "With a shape picked, <b>Ctrl+C</b> copies it and <b>Ctrl+V</b> pastes it, even onto "
             "another frame. <b>Ctrl+D</b> makes a second one straight away.<br><br>A picture copied from another "
             "program pastes in too.", {}, int(Tool::Select)},
            {h, "Draw once, use often",
             "With <b>Select</b>, pick a shape and press <b>F8</b> to make it a <b>symbol</b>. Type a name and press "
             "<b>Enter</b>.<br><br>Drag it from the list onto the page as often as you like. Double-click one "
             "there to change them all.", {"symbol"}, int(Tool::Select)},
            {e, "What's a frame?",
             "A frame is one picture. Draw a slightly different picture on each frame and flipping "
             "through them looks like movement.<br><br>For a clean start, press <b>New frame</b> "
             "(or <b>N</b>).", {"addframe"}, strip},
            {e, "Draw a ball",
             "Pick the <b>Pencil</b> and draw a small circle near the top of this frame. "
             "(<b>Tidy shapes</b> makes it perfectly round.)", {"pencil"}, pencil},
            {e, "Turn on onion skin",
             "Press <b>New frame</b>, then tick <b>Onion skin</b> (or press <b>K</b>).<br><br>The "
             "earlier frame shows through faintly in <b>red</b>, so you know where your ball was.",
             {"onion"}, strip},
            {e, "Move the ball",
             "Draw the ball again, a little lower than the red one.<br><br>Add two or three more "
             "frames the same way, then press <b>Next</b>.", {}, pencil},
            {e, "Flip through",
             "Press the <b>left</b> and <b>right arrow keys</b>, or click the small pictures, to flip "
             "between frames. Watch your ball fall.<br><br><b>Copy frame</b> (<b>D</b>) repeats a "
             "drawing when only a small part changes.", {"flip"}, strip},
            {e, "Play it",
             "Press <b>Play</b> (or <b>Enter</b>) and watch your frames move. Press it again to "
             "stop.<br><br><b>fps</b> sets the speed: try 6 for slow, 24 for fast.", {"play"}, strip},
            {e, "Hold a picture longer",
             "A frame can stay up for longer than one beat. Pick a frame and raise <b>Show for</b>: "
             "2 keeps it up twice as long.<br><br>That saves drawing the same picture again when "
             "something should pause.", {"hold"}, strip},
            {e, "Glide",
             "Driftline can draw the in-between pictures for you. Press <b>N</b>, draw a shape, press <b>D</b> "
             "to copy the frame and move the shape with <b>Select</b>.<br><br>Press the <b>left arrow</b>, tick "
             "<b>Glide</b> under the frame buttons, then <b>Play</b>.", {"glide"}, strip},
            {e, "Add a sound",
             "<b>Add sound</b> puts a WAV file (on Windows, MP3 too) under the frames, starting at this one. "
             "Drag its bar to move it, or click the bar to set the volume.", {}, strip},
            {l, "What's a layer?",
             "Layers are clear sheets stacked on your page. What you draw on one never disturbs the "
             "others.<br><br>Press the <b>+</b> button above the <b>Layers</b> list at the bottom left, "
             "then draw something on the new layer.",
             {"addlayer"}, strip},
            {l, "A background that stays put",
             "Draw some scenery on a layer, then click the <b>pin</b> on its row in the Layers list. "
             "A pinned layer stays still: it shows on every frame, so you only draw it once.",
             {"still"}, strip},
            {l, "Hide and lock",
             "The <b>eye</b> hides a layer and the <b>padlock</b> protects it from changes. The Pencil "
             "always draws on the highlighted layer, so click a layer's name to draw on it.", {}, strip},
            {f, "Save it",
             "Press <b>Ctrl+S</b> (or Save at the top) and give your drawing a name.", {"save"}, -1},
            {f, "Show it to someone",
             "<b>File \u2192 Export</b> turns your animation into a GIF or a video that anyone can "
             "watch, or one frame into a picture.<br><br>Have an old Flash movie? <b>File \u2192 Import Flash "
             "movie</b> opens a .swf as a drawing.", {"export"}, -1},
            {f, "You're ready",
             "That's everything. Reopen this any time from <b>Help \u2192 Tutorial</b>, and jump to "
             "any lesson with the list at the top.<br><br>Have fun.", {}, -1},
        };
    }();
    return list;
}

Tutorial::Tutorial(QWidget *parent) : QWidget(parent)
{
    setMinimumWidth(270);
    auto *layout = new QVBoxLayout(this);
    layout->setSpacing(8);

    m_lessons = new QComboBox;
    m_lessons->setAccessibleName("Jump to lesson");
    const auto &all = steps();
    for (int i = 0; i < all.size(); ++i)
        if (!i || all[i].lesson != all[i - 1].lesson)
            m_lessons->addItem(all[i].lesson, i);
    m_lessons->setFocusPolicy(Qt::NoFocus);   // keep Space and arrows for the page
    layout->addWidget(m_lessons);

    m_progress = new QProgressBar;
    m_progress->setRange(1, all.size());
    m_progress->setTextVisible(false);
    m_progress->setFixedHeight(6);
    layout->addWidget(m_progress);
    m_count = new QLabel;
    m_count->setStyleSheet("color: gray;");
    layout->addWidget(m_count);

    m_title = new QLabel;
    m_title->setStyleSheet("font-size: 16pt; font-weight: 600;");
    m_title->setWordWrap(true);
    layout->addWidget(m_title);
    m_text = new QLabel;
    m_text->setStyleSheet("font-size: 11pt;");
    m_text->setWordWrap(true);
    m_text->setTextFormat(Qt::RichText);
    layout->addWidget(m_text);
    m_status = new QLabel;
    m_status->setWordWrap(true);
    layout->addWidget(m_status);
    layout->addStretch();

    auto *row = new QHBoxLayout;
    m_back = new QPushButton("Back");
    m_next = new QPushButton("Next");
    row->addWidget(m_back);
    row->addWidget(m_next);
    layout->addLayout(row);
    auto *end = new QPushButton("Close tutorial");
    layout->addWidget(end);
    for (QPushButton *b : {m_back, m_next, end})
        b->setFocusPolicy(Qt::NoFocus);

    connect(m_back, &QPushButton::clicked, this, [this] { show(m_step - 1); });
    connect(m_next, &QPushButton::clicked, this, [this] {
        if (m_step + 1 < steps().size()) {
            show(m_step + 1);
        } else {
            QSettings().setValue("tutorial/step", 0);
            stop();
        }
    });
    connect(end, &QPushButton::clicked, this, &Tutorial::stop);
    connect(m_lessons, &QComboBox::activated, this,
            [this](int i) { show(m_lessons->itemData(i).toInt()); });
}

void Tutorial::start(int step)
{
    m_running = true;
    show(step);
}

void Tutorial::stop()
{
    if (!m_running)
        return;
    m_running = false;
    emit highlightTool(-1);
    emit closed();
}

void Tutorial::show(int step)
{
    const auto &all = steps();
    m_step = qBound(0, step, int(all.size()) - 1);
    const TutorialStep &s = all[m_step];
    m_done = s.doneWhen.isEmpty();
    m_title->setText(s.title);
    m_text->setText(s.text);
    m_count->setText(QString("Step %1 of %2").arg(m_step + 1).arg(all.size()));
    m_progress->setValue(m_step + 1);
    for (int i = m_lessons->count() - 1; i >= 0; --i) {
        if (m_lessons->itemData(i).toInt() <= m_step) {
            m_lessons->setCurrentIndex(i);
            break;
        }
    }
    m_status->setText(m_done ? QString() : "Try it now, or skip this step.");
    m_status->setStyleSheet("color: gray;");
    m_back->setEnabled(m_step > 0);
    m_next->setText(m_step + 1 == all.size() ? "Finish" : m_done ? "Next" : "Skip step");
    QSettings().setValue("tutorial/step", m_step);
    emit highlightTool(s.tool);
}

void Tutorial::notify(const QString &action)
{
    if (!m_running || m_done || !steps()[m_step].doneWhen.contains(action))
        return;
    m_done = true;
    m_status->setText("\u2714 Nicely done! Press Next when you're ready.");
    m_status->setStyleSheet("color: #0a7d4f; font-weight: 600;");
    m_next->setText(m_step + 1 == steps().size() ? "Finish" : "Next");
}
