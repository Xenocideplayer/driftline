// The drawing: layers of frames, each frame a list of vector shapes, plus undo history and storage.
#pragma once
#include <QBrush>
#include <QColor>
#include <QImage>
#include <QObject>
#include <QPainterPath>
#include <QSharedPointer>
#include <QSizeF>
#include <QTransform>
#include <QVector>

// The words a shape or placed symbol was made from, kept so that they can be typed again.
struct EditableText {
    QString text;
    QString family;
    double size = 48;           // the height of the lettering in the coordinates of `place`
    QColor color = Qt::black;
    bool bold = false;
    bool italic = false;
    QTransform place;           // where textShape(..., QPointF(0, 0), ...) lands on the page
};
bool operator==(const EditableText &a, const EditableText &b);
inline bool operator!=(const EditableText &a, const EditableText &b) { return !(a == b); }

// A placed copy of a symbol from the drawing's library.
struct SymbolUse {
    int symbol = 0;             // Symbol::id
    QTransform place;           // symbol coordinates -> the frame's coordinates
};

struct Stroke {
    QPainterPath path;
    QColor color = Qt::black;   // the line colour, or the colour of a fill
    double width = 3;           // line thickness in page units; unused for fills
    bool fill = false;          // a filled area (odd-even, so holes work) instead of a line
    QBrush brush{};             // optional gradient or picture for a fill or a line; Qt::NoBrush means plain colour
    Qt::PenCapStyle cap = Qt::RoundCap;      // lines only: RoundCap, FlatCap or SquareCap
    Qt::PenJoinStyle join = Qt::RoundJoin;   // lines only: RoundJoin, MiterJoin or BevelJoin
    // Null for almost every shape. The values are shared and never changed in place: assign a new one.
    QSharedPointer<const EditableText> words{};
    // Set when this "shape" is a placed symbol. Then `path` is only the outline of the box around it (so that
    // picking, moving and boxes work), `fill` is true and the colour is unused. Make one with Document::instance().
    QSharedPointer<const SymbolUse> use{};
    bool isInstance() const { return !use.isNull(); }
};
using Frame = QVector<Stroke>;  // one drawing, bottom shape first

// A named group of shapes in the drawing's library, drawn once and placed any number of times. It may hold
// placed copies of other symbols, but never (however indirectly) of itself.
struct Symbol {
    int id = 0;                 // above 0, unique in the drawing
    QString name;
    Frame shapes;               // in the symbol's own coordinates
};

// A sound kept inside the drawing, as the bytes of the file it came from.
struct SoundClip {
    QString name;
    QByteArray data;
    int start = 0;              // the frame it starts on, from 0
    double volume = 1;          // 0..1
};

// Whether this frame of a layer glides into the next frame, and how (tween.h draws the in-betweens).
struct Tween {
    bool on = false;
    int ease = 0;               // -100 (starts slowly) .. 0 (even) .. 100 (ends slowly)
};

// Moves a shape: its outline, its line thickness and any gradient or picture stay together.
Stroke transformed(const Stroke &stroke, const QTransform &matrix);
bool sameStroke(const Stroke &a, const Stroke &b);
bool sameFrame(const Frame &a, const Frame &b);

struct Layer {
    QString name;
    bool visible = true;
    bool locked = false;
    bool still = false;         // one drawing shown on every frame, like a backdrop
    QVector<Frame> frames;      // one drawing per frame; exactly one when still
    QVector<Tween> tweens;      // one per drawing (the document sizes it); unused when still
};

class Document : public QObject {
    Q_OBJECT
public:
    static constexpr int MaxFrames = 2000;
    static constexpr int MaxLayers = 100;
    static constexpr int MaxHold = 240;
    static constexpr int MaxSymbols = 1000;
    static constexpr int MaxSymbolDepth = 16;            // symbols inside symbols inside symbols...
    static constexpr int MaxSounds = 32;
    static constexpr qint64 MaxSoundBytes = 64 * 1024 * 1024;   // all the sounds together
    explicit Document(QObject *parent = nullptr);

    // Read these freely; change them with setPage so undo and saving know about it.
    QSizeF page{800, 600};
    QColor background = Qt::white;
    void setPage(QSizeF size, const QColor &color);

    // ----- frames: the columns of the timeline, shared by every layer -----
    int frameCount() const { return m_holds.size(); }
    int current() const { return m_current; }
    void setCurrent(int index);
    void addFrame(bool copy);           // after the current frame, on every layer
    void removeFrame();                 // the last remaining frame is just emptied
    void moveFrame(int from, int to);   // reorder; the current frame follows it
    int hold(int frame) const { return m_holds[frame]; }   // how many ticks it stays up (1 = normal)
    void setHold(int frame, int ticks);
    int totalTicks() const;             // the length of the animation at 1 tick per 1/fps second

    // ----- layers, bottom first -----
    const QVector<Layer> &layers() const { return m_layers; }
    int layerCount() const { return m_layers.size(); }
    int currentLayer() const { return m_layer; }
    void setCurrentLayer(int index);
    void addLayer(const QString &name = QString());   // above the current layer; becomes current
    void removeLayer(int index);                      // the last remaining layer is just emptied
    void moveLayer(int from, int to);
    void renameLayer(int index, const QString &name);
    void setLayerVisible(int index, bool on);         // not an undo step
    void setLayerLocked(int index, bool on);          // not an undo step
    void setLayerStill(int index, bool on);           // still keeps the drawing showing now; moving copies it to every frame
    bool canDraw() const;                             // the current layer is shown and not locked

    // ----- drawings -----
    Frame &strokes();                   // current layer, current frame: what the tools change
    const Frame &strokes() const;
    const Frame &drawing(int layer, int frame) const;
    Frame flattened(int frame, bool visibleOnly = true) const;   // every layer's shapes, bottom first
    bool isBlank() const;               // one frame and nothing drawn anywhere

    // ----- tweens -----
    Tween tween(int layer, int frame) const;     // the default for a still layer or a frame that does not exist
    // One undo step; not for still layers. A frame shown for fewer than `atLeast` ticks is held that long too.
    void setTween(int layer, int frame, bool on, int ease = 0, int atLeast = 1);

    // ----- symbols: each of these changes is one undo step -----
    const QVector<Symbol> &symbols() const { return m_symbols; }
    const Symbol *symbol(int id) const;                  // nullptr when there is none; good until the next change
    // A new library entry. Returns its id, or 0 when refused (library full, or nested too deeply).
    int addSymbol(const QString &name, const Frame &shapes);
    // Every placed copy shows the change. False (and nothing changes) for an unknown id, or shapes that would
    // make the symbol contain itself or nest too deeply.
    // `brought`: a library the shapes may draw on; symbols this one lacks come along in the same step.
    bool setSymbolShapes(int id, const Frame &shapes, const QVector<Symbol> &brought = {});
    bool renameSymbol(int id, const QString &name);
    bool removeSymbol(int id);                           // its placed copies turn back into ordinary shapes
    // A placed copy of a symbol, ready to be put in a drawing. An empty stroke (no use) for an unknown id.
    // Put it in strokes() between checkpoint() and commit(), like any shape; do not put a symbol's own copy
    // into itself (use setSymbolShapes, which checks).
    Stroke instance(int id, const QTransform &place = QTransform()) const;
    // The shapes at `which` in the current drawing become a new symbol, with one copy of it where the topmost
    // of them was. Returns the id, or 0 when refused.
    int convertToSymbol(const QVector<int> &which, const QString &name);
    bool breakApart(int index);                          // a placed copy in the current drawing -> plain shapes
    // The same drawing with every placed copy replaced by the shapes it shows, for anything that needs geometry.
    Frame expanded(const Frame &frame) const;

    // ----- shapes on their way to and from the clipboard -----
    // The shapes, with the symbols and pictures they need, as bytes another Driftline can read.
    QByteArray pack(const Frame &shapes) const;
    // False for anything that is not such bytes, or is damaged. Copies of symbols get their boxes when pasted.
    static bool unpack(const QByteArray &data, Frame *shapes, QVector<Symbol> *symbols);
    // Adds unpacked shapes on top of the current drawing, and any symbols this library lacks, as one undo
    // step. Returns how many shapes were added. The caller checks canDraw().
    int pasteShapes(const Frame &shapes, const QVector<Symbol> &symbols);
    // A picture arriving with these shapes that the drawing (or the last copy) already holds becomes that
    // one, so it is kept once in memory and in the file however often it is pasted.
    void sharePictures(Frame *shapes) const;

    // ----- sounds: each of these changes is one undo step -----
    const QVector<SoundClip> &sounds() const { return m_sounds; }
    bool addSound(const SoundClip &clip);                // false when empty, too big or too many
    bool setSound(int index, const SoundClip &clip);     // change name, start, volume or data
    void removeSound(int index);

    // ----- undo -----
    void checkpoint();                  // call before changing anything
    void commit();                      // call after changing it
    void dropCheckpoint();              // nothing changed after all
    void restoreCheckpoint();           // go back to the last checkpoint, keeping it
    bool undo();
    bool redo();
    bool canUndo() const { return !m_undo.isEmpty(); }
    bool canRedo() const { return !m_redo.isEmpty(); }

    int fps() const { return m_fps; }   // playback speed, saved with the drawing
    void setFps(int fps);

    // ----- files -----
    // Whether the drawing differs from its file; undoing back to what was saved makes it unmodified again.
    bool isModified() const { return m_revision != m_savedRevision || m_fps != m_savedFps; }
    void clear();
    bool save(const QString &file, QString *error);
    bool saveCopy(const QString &file, QString *error) const;   // writes a backup; the drawing still counts as unsaved
    bool load(const QString &file, QString *error);
    // Replaces the drawing with imported artwork; it counts as unsaved.
    void adopt(const QVector<Layer> &layers, const QVector<int> &holds, QSizeF size, const QColor &color, int fps,
               const QVector<Symbol> &symbols = {}, const QVector<SoundClip> &sounds = {});
    void adopt(const QVector<Frame> &frames, QSizeF size, const QColor &color, int fps);   // one layer

signals:
    void changed();                     // the drawing, the current frame or the current layer changed
    void statusChanged();               // saved: nothing in the drawing is different

private:
    struct State {
        QVector<Layer> layers;
        QVector<int> holds;
        int current;
        int layer;
        QSizeF page;
        QColor background;
        quint64 revision;
        QVector<Symbol> symbols;
        QVector<SoundClip> sounds;
    };
    static constexpr int MaxHistory = 200;   // undo steps kept; each one shares whatever it did not change
    State state() const
    {
        return {m_layers, m_holds, m_current, m_layer, page, background, m_revision, m_symbols, m_sounds};
    }
    void restore(const State &s);
    void trim(QVector<State> &history, int spare = 0) const;
    void refreshInstances();            // after symbols change: the boxes around placed copies
    void refreshShown();                // the same for the current drawing only, after a tool changed it
    int symbolIndex(int id) const;
    void touch() { m_revision = ++m_lastRevision; }

    QVector<Layer> m_layers;
    QVector<int> m_holds;
    QVector<Symbol> m_symbols;
    QVector<SoundClip> m_sounds;
    mutable QVector<QImage> m_copied;   // the pictures of the last copy, so that cut and paste shares them too
    int m_current = 0;
    int m_layer = 0;
    int m_fps = 12;
    QVector<State> m_undo, m_redo;
    // A revision names one content of the drawing: every change gets a new one and undo brings old ones back,
    // so comparing with the revision that was saved tells whether there is anything to save.
    quint64 m_revision = 0;
    quint64 m_lastRevision = 0;
    quint64 m_savedRevision = 0;
    int m_savedFps = 12;
};
