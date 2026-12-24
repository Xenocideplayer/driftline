# Driftline

A beginner-friendly vector drawing and animation pad. Lines smooth out as you draw, everything
stays sharp at any zoom, and an optional step-by-step tutorial walks through all of it.
C++ and Qt 6, for Windows and Linux.

## Run it (Windows)

Double-click `dist\driftline.exe`.

## What is in it

**Tools** (two columns on the left; the key is in brackets)

| Tool | What it does |
|---|---|
| Select (V) | Click a shape to pick it, drag to move it. Drag the middle of a line to bend it, or a corner or end to move that point. Squares on the box stretch it, the round knob above turns it (Shift: even steps) and the slanted knobs lean it over. Shift+click picks several; a box drawn on the page picks what it touches. A click on a shape on another layer goes to that layer (locked and hidden layers are left alone). |
| Pencil (P) | Lines that tidy themselves: **Tidy** straightens, **Smooth** rounds, **As drawn** keeps your hand. |
| Brush (B) | Solid painted marks in the fill colour. With a pen tablet, pressing harder or leaning the pen over paints wider. **Paint behind** puts the mark under what is there. |
| Line (L), Rectangle (R), Oval (O) | Shift keeps lines level and makes squares and circles. Rectangles can have rounded corners. |
| Bucket (F) | Click inside a closed outline to pour the fill colour in. **Close gaps** forgives small openings. |
| Eraser (E) | Rubs out part of a line or fill, or whole shapes. |
| Picker (I) | Click anything to take its colour. |
| Words (T) | Click, type, and the words become shapes in the fill colour. Click them again with this tool to change the wording, font, size or colour. |

**Colours**: the Line and Fill buttons at the top open a palette with your recent colours.
Rectangles and ovals can have **No colour** for their line or fill.

**Fill style** (button beside Fill): a straight or round blend of two colours, or a picture from your
computer. Drag in its square to move it, and use **Size** and **Turn**. It changes the shapes picked
with Select and is used for the shapes you make next.

**Frames**: new, copy, delete, reorder (drag a frame along the row), and **Show for** to hold a
frame longer. Onion skin shows the neighbours faintly. Enter plays the animation.

**Layers**: add, rename (double-click), reorder, hide, lock, and mark one as **staying still** so a
background is drawn once and shows on every frame.

**Glide** (in-between frames): make a frame, press **D** to copy it, move, turn, resize, recolour or reshape
things in the copy, go back to the first frame and tick **Glide** (under the frame buttons). Driftline draws the pictures in
between, for as long as **Show for** says, and they appear in playback, onion skin and exports.

**Sound**: **Add sound** (or **File > Add a sound**) puts a WAV or MP3 file under the frames, starting
at the current frame. It plays along with the animation. Drag its bar to move it; click it to set the
volume, listen or remove it. Sounds are saved inside the drawing. MP3 files can only be added on
Windows (also for the MP3 sounds of Flash movies); Linux plays sound with `paplay` or `aplay`. MP4 video keeps the sound; GIF, AVI and pictures are silent.

**File menu**: `.drift` drawings, recent files, **Export** to animated GIF, video (MP4 with the
drawing's sounds, or AVI), PNG (one frame, every frame, or a sprite sheet) and SVG (one frame or the
whole animation), and **Page size and colour**. MP4 is made with Windows itself; WebM video, and MP4
on Linux, need the free program ffmpeg to be installed.
Driftline keeps a backup every little while and offers it back if the program was closed
without saving.

**Symbols** (the Symbols menu): draw something once, pick it and press **Make symbol** (F8). Drag it
from the library onto the page as often as you like. Double-click a copy, or press **Edit**, and every
copy changes together. **Break apart** (Ctrl+B) turns a copy back into ordinary shapes.

**Edit menu**: undo and redo for everything, cut, copy, paste, duplicate, delete, select all.
Copying uses the system clipboard: shapes paste into another Driftline as shapes, and into other
programs as a picture or SVG. A picture copied elsewhere, or a picture file dragged onto the page,
becomes a box filled with that picture.

## Drawing tablets

- Turn the pen round and its eraser end rubs out, whichever tool is chosen. The Eraser tool's **Size**
  and **Whole lines** apply.
- With the Brush, pressing harder paints wider. **Pen firmness** sets how hard you need to press, and
  is remembered.
- **Tilt** makes a leaning pen paint wider across the lean, like the side of a pencil.

## Flash movies

**File > Import Flash movie (.swf)** (or Open) brings a movie in as a drawing you can edit:
shapes, lines (with their ends, corners, gradients and pictures), fills, pictures, text (mixed
styles and kerning included), buttons (in their normal state), masks, shape tweens, frames, frame
rate, page size and background colour. Things that sat at different depths become separate layers.
Movie clips that stand still become symbols, and sounds on the main timeline become sound clips.
Flash MX 2004 makes a `.swf` from your `.fla` with **File > Export > Export Movie**.

It is a copy of the artwork, not a Flash player:

- Scripts and video are left out, so a movie that builds itself with scripts shows
  whatever is on its timeline.
- Shadows and glows become see-through shapes; colour filters and tints change the colours
  themselves. Blur, bevel and blend modes are not supported.
- A line has one kind of end; Flash's different start and end caps are not kept.
- Sounds inside movie clips and buttons are left out, as are Nellymoser and Speex sounds.
  Repeats and trimming are ignored.
- `.fla` files do not open.
- At most 2000 frames and 100 layers.

The importer says what it left out each time.

## Build

Windows (Visual Studio 2022 or later, CMake, Qt 6 for MSVC): `.\build.ps1`
(set `QTDIR` if Qt is not in `%USERPROFILE%\Tools\Qt\6.8.3\msvc2022_64`).

Linux (GCC, CMake, Qt 6.4 or later): `./build.sh`

Both build the program, run the tests on an invisible display, and fill `dist`.
`.\build.ps1 -Package` also makes a zip that runs with nothing installed (and an installer when
Inno Setup is present); `./build.sh --package` makes a `.deb`. There is also an AppImage script and a
Flatpak manifest, both untested. See `packaging\README.md`.

While working on the code, `tools\dev.ps1 -Fast` rebuilds and runs every test suite without
touching the screen; `-Suite Core` runs one, `-Shots <folder>` keeps screenshots.

## More controls

| Keys | Action |
|---|---|
| Mouse wheel | Zoom (Shift + wheel scrolls sideways) |
| Space + drag, or middle drag | Move the page |
| Ctrl+0 / Ctrl+1 | Fit page / actual size |
| N / D | New frame / copy frame |
| Left / Right | Previous / next frame |
| Enter | Play or stop the animation |
| K | Onion skin on or off |
| Ctrl+Z / Ctrl+Y | Undo / redo |
| Ctrl+C / Ctrl+V / Ctrl+D | Copy / paste / duplicate what is picked |
| Arrow keys | Nudge what is picked (Shift: further) |
| Ctrl+S / Ctrl+E | Save / export |
| F1 | Tutorial |

Zoom goes up to 1,000,000%.

## Layout

- `src/document` layers, frames, undo and `.drift` files; `src/geometry` curve fitting and line cutting.
- `src/canvas` the page: zoom, painting, playback, and passing the pointer to the current tool.
- `src/tool.h` what a tool is; each tool is one file in `src/tools/` (read `tool.h` first to add one).
  Their engines: `selection`, `brushstroke`, `fillregion`, `textshape`.
- `src/sound`, `src/soundlane` reading, mixing and playing sounds, and their bars on the timeline.
- `src/framestrip`, `src/layerlist` the timeline; `src/palette` colours; `src/tutorial` the lessons.
- `src/tween` the in-between pictures of a glide.
- `src/render`, `gifwriter`, `aviwriter`, `videowriter`, `svgwriter`, `exportdialog` exporting.
- `src/autosave`, `recentfiles`, `pagedialog` backups, recent files, page settings.
- `src/swfimport`, `swfinflate`, `swflzma` the Flash movie reader.
- `tests` drives the real widgets with simulated input; `packaging` installers and packages.

All code and artwork here is original. Macromedia Flash MX 2004 was only a reference for how
such tools tend to behave.
