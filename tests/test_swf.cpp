// Flash movie import: small movies built byte by byte, damaged input, and (optionally) real files.
#include "harness.h"
#include "swfimport.h"
#include "swfinflate.h"
#include "swflzma.h"

#include <QBuffer>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QImageWriter>
#include <QLoggingCategory>
#include <QTemporaryDir>

// Writes just enough of the SWF format to make test movies.
struct Swf {
    QByteArray bytes;
    int bit = 0;
    void ub(quint32 v, int n)
    {
        for (int i = n - 1; i >= 0; --i) {
            if (bit == 0)
                bytes.append('\0');
            if ((v >> i) & 1)
                bytes[bytes.size() - 1] = char(uchar(bytes.back()) | (0x80 >> bit));
            bit = (bit + 1) % 8;
        }
    }
    void u8(int v) { bit = 0; bytes.append(char(v)); }
    void u16(int v) { u8(v & 0xff); u8((v >> 8) & 0xff); }
    void u32(quint32 v) { u16(v & 0xffff); u16(v >> 16); }
    void rgba(int r, int g, int b, int a = 255) { u8(r); u8(g); u8(b); u8(a); }
    void add(const QByteArray &more) { bit = 0; bytes.append(more); }
    void rect(int w, int h)     // twips
    {
        bit = 0;
        ub(16, 5);
        ub(0, 16); ub(w, 16); ub(0, 16); ub(h, 16);
        bit = 0;
    }
    void shift(int x, int y)    // a matrix that only moves
    {
        bit = 0;
        ub(0, 1); ub(0, 1); ub(16, 5); ub(x & 0xffff, 16); ub(y & 0xffff, 16);
        bit = 0;
    }
    void matrix(double scale, int x, int y)     // grows evenly, then moves
    {
        bit = 0;
        const quint32 fixed = quint32(qRound(scale * 65536));
        ub(1, 1); ub(31, 5); ub(fixed, 31); ub(fixed, 31);
        ub(0, 1); ub(16, 5); ub(x & 0xffff, 16); ub(y & 0xffff, 16);
        bit = 0;
    }
    void tag(int code, const Swf &body)
    {
        u16((code << 6) | 0x3f);
        u32(body.bytes.size());
        bytes.append(body.bytes);
        bit = 0;
    }
    void moveTo(int x, int y, int fill0, int fill1, int line)
    {
        ub(0, 1);
        ub(0x0f, 5);            // move, both fills, line
        ub(16, 5); ub(x & 0xffff, 16); ub(y & 0xffff, 16);
        ub(fill0, 2); ub(fill1, 2); ub(line, 2);
    }
    void lineBy(int dx, int dy)
    {
        ub(1, 1); ub(1, 1); ub(14, 4); ub(1, 1);
        ub(dx & 0xffff, 16); ub(dy & 0xffff, 16);
    }
    void square(int x, int y, int side, int fill0, int fill1, int line)
    {
        moveTo(x, y, fill0, fill1, line);
        lineBy(side, 0); lineBy(0, side); lineBy(-side, 0); lineBy(0, -side);
    }
};

// A red square with a square hole, plus one blue line under it. Sizes in twips.
static Swf testShape(int id)
{
    Swf s;
    s.u16(id);
    s.rect(4000, 4000);
    s.u8(1); s.u8(0); s.u8(255); s.u8(0); s.u8(0); s.u8(255);       // one solid red fill (RGBA)
    s.u8(1); s.u16(60); s.u8(0); s.u8(0); s.u8(255); s.u8(255);     // one blue line, 3 px
    s.ub(2, 4); s.ub(2, 4);
    s.square(0, 0, 4000, 0, 1, 0);
    s.square(1000, 1000, 2000, 1, 0, 0);                            // the hole
    s.moveTo(0, 5000, 0, 0, 1);
    s.lineBy(4000, 0);
    s.ub(0, 6);
    return s;
}

// A plain square filled with the given fill style (DefineShape3 form).
static Swf squareShape(int id, const Swf &fill, int side = 4000)
{
    Swf s;
    s.u16(id);
    s.rect(side, side);
    s.u8(1); s.add(fill.bytes);
    s.u8(0);
    s.ub(2, 4); s.ub(2, 4);
    s.square(0, 0, side, 0, 1, 0);
    s.ub(0, 6);
    return s;
}

static Swf solid(int r, int g, int b)
{
    Swf f;
    f.u8(0); f.rgba(r, g, b);
    return f;
}

// Red at the left (or middle) to blue at the right (or rim), fitted to a 4000-twip square.
static Swf gradientFill(int type)
{
    Swf f;
    f.u8(type);
    f.matrix(4000 / 32768.0, 2000, 2000);
    f.u8(2);
    f.u8(0); f.rgba(255, 0, 0);
    f.u8(255); f.rgba(0, 0, 255);
    if (type == 0x13)
        f.u16(128);             // the bright spot halfway to the rim
    return f;
}

static Swf pictureFill(int id, double twipsPerDot)
{
    Swf f;
    f.u8(0x41); f.u16(id);
    f.matrix(twipsPerDot, 0, 0);
    return f;
}

// PlaceObject2. Extra flags: 0x10 takes a tween ratio, 0x40 a clip depth, given in extra.
static Swf place(int flags, int depth, int id, int x, int y, int extra = 0)
{
    Swf p;
    p.u8(flags);
    p.u16(depth);
    if (flags & 0x02)
        p.u16(id);
    p.shift(x, y);
    if (flags & 0x50)
        p.u16(extra);
    return p;
}

// Wraps tags into a whole movie file: 550 x 400, 24 frames a second.
static QByteArray wrap(const Swf &tags, bool compressed = false)
{
    Swf body;
    body.rect(11000, 8000);
    body.u16(24 << 8);
    body.u16(1);
    body.add(tags.bytes);
    body.tag(0, Swf());
    Swf file;
    file.u8(compressed ? 'C' : 'F'); file.u8('W'); file.u8('S'); file.u8(6);
    file.u32(8 + body.bytes.size());
    return file.bytes + (compressed ? qCompress(body.bytes).mid(4) : body.bytes);
}

// Two frames; the shape moves 100 px to the right on the second.
static QByteArray testMovie(bool compressed, bool insideClip = false)
{
    Swf body;
    Swf back;
    back.u8(10); back.u8(20); back.u8(30);
    body.tag(9, back);
    body.tag(32, testShape(1));
    if (insideClip) {
        Swf clip;
        clip.u16(2);
        clip.u16(2);
        clip.tag(26, place(0x06, 1, 1, 0, 0));
        clip.tag(1, Swf());
        clip.tag(26, place(0x05, 1, 0, 2000, 0));
        clip.tag(1, Swf());
        clip.tag(0, Swf());
        body.tag(39, clip);
        body.tag(26, place(0x06, 1, 2, 200, 200));
        body.tag(1, Swf());
    } else {
        body.tag(26, place(0x06, 1, 1, 200, 200));
        body.tag(1, Swf());
        body.tag(26, place(0x05, 1, 0, 2200, 200));
        body.tag(1, Swf());
    }
    return wrap(body, compressed);
}

// A 2 x 2 picture stored dot by dot: red, green / blue, white.
static Swf dotPicture(int id)
{
    const uchar dots[16] = {255, 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255};
    Swf s;
    s.u16(id); s.u8(5); s.u16(2); s.u16(2);
    s.add(qCompress(QByteArray(reinterpret_cast<const char *>(dots), 16)).mid(4));
    return s;
}

// A 2 x 1 picture with a colour table: solid red, then fully see-through.
static Swf tablePicture(int id)
{
    const uchar raw[12] = {255, 0, 0, 255, 0, 0, 0, 0, /* dots, padded to four */ 0, 1, 0, 0};
    Swf s;
    s.u16(id); s.u8(3); s.u16(2); s.u16(1); s.u8(1);
    s.add(qCompress(QByteArray(reinterpret_cast<const char *>(raw), 12)).mid(4));
    return s;
}

static QByteArray greenJpeg()   // 8 x 8
{
    QImage image(8, 8, QImage::Format_RGB32);
    image.fill(QColor(0, 200, 0));
    QByteArray jpeg;
    QBuffer buffer(&jpeg);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "JPG", 95);
    return jpeg;
}

// A green JPEG with the stray marker pair in front; with alpha, the left half is see-through.
static Swf jpegPicture(int id, bool alpha)
{
    const QByteArray jpeg = QByteArray("\xff\xd9\xff\xd8", 4) + greenJpeg();
    Swf s;
    s.u16(id);
    if (alpha)
        s.u32(jpeg.size());
    s.add(jpeg);
    if (alpha) {
        QByteArray plane;
        for (int i = 0; i < 64; ++i)
            plane.append(i % 8 < 4 ? char(0) : char(255));
        s.add(qCompress(plane).mid(4));
    }
    return s;
}

// Splits a JPEG the way the oldest movies store it: tables shared by every picture, then each picture.
static void splitJpeg(const QByteArray &jpeg, Swf *tables, Swf *picture)
{
    tables->add(QByteArray("\xff\xd8", 2));
    picture->add(QByteArray("\xff\xd8", 2));
    int at = 2;
    while (at + 4 <= jpeg.size() && uchar(jpeg[at + 1]) != 0xda) {     // up to where the picture data starts
        const int marker = uchar(jpeg[at + 1]);
        const int length = 2 + ((uchar(jpeg[at + 2]) << 8) | uchar(jpeg[at + 3]));
        (marker == 0xdb || marker == 0xc4 ? tables : picture)->add(jpeg.mid(at, length));
        at += length;
    }
    picture->add(jpeg.mid(at));
    tables->add(QByteArray("\xff\xd9", 2));
}

// A letter drawn as a square 1000 units wide standing on the baseline.
static Swf squareGlyph()
{
    Swf glyph;
    glyph.ub(1, 4); glyph.ub(0, 4);
    glyph.ub(0, 1); glyph.ub(0x03, 5);                  // move, fill 0
    glyph.ub(16, 5); glyph.ub(0, 16); glyph.ub(0, 16);
    glyph.ub(1, 1);
    glyph.lineBy(1000, 0); glyph.lineBy(0, -1000); glyph.lineBy(-1000, 0); glyph.lineBy(0, 1000);
    glyph.ub(0, 6);
    return glyph;
}

// The oldest kind of font: outlines only, no word on which letter is which.
static Swf bareFont(int id)
{
    Swf f;
    f.u16(id);
    f.u16(2);                   // one glyph, right after this table
    f.add(squareGlyph().bytes);
    return f;
}

// A font with one letter, 'A', the square, and its measurements.
static Swf squareFont(int id)
{
    const Swf glyph = squareGlyph();
    Swf f;
    f.u16(id);
    f.u8(0x80);                 // has measurements
    f.u8(0);
    f.u8(4); f.add("Test");
    f.u16(1);
    f.u16(4);                   // the glyph starts after this table and the next offset
    f.u16(4 + glyph.bytes.size());
    f.add(glyph.bytes);
    f.u8('A');
    f.u16(900); f.u16(200); f.u16(0);
    f.u16(1100);                // advance
    f.rect(1000, 1000);
    f.u16(0);                   // no kerning
    return f;
}

// Two letters 20 px high in green, 30 px apart, with the baseline 50 px down.
static Swf fixedText(int id, int font, bool alpha = false)
{
    Swf t;
    t.u16(id);
    t.rect(4000, 1000);
    t.shift(0, 1000);
    t.u8(8); t.u8(16);
    t.u8(0x8f);
    t.u16(font);
    t.u8(0); t.u8(128); t.u8(0);
    if (alpha)
        t.u8(128);
    t.u16(0); t.u16(0);
    t.u16(400);
    t.u8(2);
    t.ub(0, 8); t.ub(600, 16);
    t.ub(0, 8); t.ub(600, 16);
    t.u8(0);
    return t;
}

// A text box 200 x 50 px that starts out saying the given words, 20 px high in black.
static Swf textBox(int id, int font, const char *words, bool wrap = false)
{
    Swf t;
    t.u16(id);
    t.rect(4000, 1000);
    t.u8(0x84 | (font ? 0x01 : 0) | (wrap ? 0x40 : 0)); t.u8(0);
    if (font) {
        t.u16(font);
        t.u16(400);
    }
    t.rgba(0, 0, 0);
    t.u8(0);                    // no variable name
    t.add(words); t.u8(0);
    return t;
}

// A button that shows shape `up` at rest and shape `over` (far to the right) under the mouse.
static Swf button(int id, int up, int over)
{
    Swf b;
    b.u16(id);
    b.u8(0); b.u16(0);
    b.u8(0x09); b.u16(up); b.u16(1); b.shift(0, 0); b.u8(0);
    b.u8(0x02); b.u16(over); b.u16(2); b.shift(8000, 0); b.u8(0);
    b.u8(0);
    return b;
}

// A square that grows from 2000 to 4000 twips while turning from red to blue.
static Swf morphShape(int id)
{
    Swf rest;
    rest.u8(1); rest.u8(0); rest.rgba(255, 0, 0); rest.rgba(0, 0, 255);
    rest.u8(0);
    rest.ub(2, 4); rest.ub(2, 4);
    rest.square(0, 0, 2000, 0, 1, 0);
    rest.ub(0, 6);
    Swf end;
    end.ub(2, 4); end.ub(2, 4);
    end.square(0, 0, 4000, 0, 1, 0);
    end.ub(0, 6);
    Swf m;
    m.u16(id);
    m.rect(2000, 2000);
    m.rect(4000, 4000);
    m.u32(rest.bytes.size());
    m.add(rest.bytes);
    m.add(end.bytes);
    return m;
}

// The fourth shape format with two lines: a red closed square (flat ends, sharp corners) and an open line painted
// with a gradient (square ends, cut corners).
static Swf styledLines(int id)
{
    Swf s;
    s.u16(id);
    s.rect(4000, 4000);
    s.rect(4000, 4000);
    s.u8(0);
    s.u8(0);                                        // no fills
    s.u8(2);
    s.u16(200);
    s.ub(1, 2); s.ub(2, 2); s.ub(0, 1); s.ub(0, 8); s.ub(0, 1); s.ub(1, 2);
    s.u16(3 << 8);                                  // how far a sharp corner may stick out
    s.rgba(255, 0, 0);
    s.u16(400);
    s.ub(2, 2); s.ub(1, 2); s.ub(1, 1); s.ub(0, 8); s.ub(0, 1); s.ub(2, 2);
    s.add(gradientFill(0x10).bytes);
    s.ub(2, 4); s.ub(2, 4);
    s.moveTo(400, 400, 0, 0, 1);
    s.lineBy(2000, 0); s.lineBy(0, 2000); s.lineBy(-2000, 0); s.lineBy(0, -2000);
    s.moveTo(0, 3400, 0, 0, 2);
    s.lineBy(4000, 0);
    s.ub(0, 6);
    return s;
}

// PlaceObject3 with something extra after the matrix: `what` is the second flag byte.
static Swf placeWith(int what, int depth, int id, int x, int y, const Swf &extra)
{
    Swf p;
    p.u8(0x06);
    p.u8(what);
    p.u16(depth);
    p.u16(id);
    p.shift(x, y);
    p.add(extra.bytes);
    return p;
}

// A hard drop shadow straight to the right, 20 px away.
static Swf shadowFilter()
{
    Swf f;
    f.u8(1); f.u8(0);
    f.rgba(0, 0, 0, 255);
    f.u32(0); f.u32(0); f.u32(0); f.u32(20 << 16);
    f.u16(256);
    f.u8(0x21);
    return f;
}

// A colour filter that swaps red and green.
static Swf swapFilter()
{
    Swf f;
    f.u8(1); f.u8(6);
    const float m[20] = {0, 1, 0, 0, 0,  1, 0, 0, 0, 0,  0, 0, 1, 0, 0,  0, 0, 0, 1, 0};
    for (float v : m) {
        quint32 bits;
        memcpy(&bits, &v, 4);
        f.u32(bits);
    }
    return f;
}

// PlaceObject2 that turns everything on the item blue.
static Swf placeBlue(int depth, int id, int x, int y)
{
    Swf p;
    p.u8(0x0e);
    p.u16(depth);
    p.u16(id);
    p.shift(x, y);
    p.ub(1, 1); p.ub(1, 1); p.ub(10, 4);
    p.ub(0, 10); p.ub(0, 10); p.ub(0, 10); p.ub(256, 10);
    p.ub(0, 10); p.ub(0, 10); p.ub(255, 10); p.ub(0, 10);
    p.bytes.append('\0');
    p.bytes.chop(1);
    p.bit = 0;
    return p;
}

// A one-frame movie clip holding one shape.
static Swf stillClip(int id, int of)
{
    Swf clip;
    clip.u16(id);
    clip.u16(1);
    clip.tag(26, place(0x06, 1, of, 0, 0));
    clip.tag(1, Swf());
    clip.tag(0, Swf());
    return clip;
}

static Swf exportName(int id, const char *name)
{
    Swf e;
    e.u16(1);
    e.u16(id);
    e.add(name); e.u8(0);
    return e;
}

// Four 4-bit ADPCM samples: 1000, 1007, 1008, 1007.
static Swf adpcmSound(int id)
{
    Swf s;
    s.u16(id);
    s.u8(0x16);                 // ADPCM, 11025 a second, 16-bit, mono
    s.u32(4);
    s.ub(2, 2);
    s.ub(1000, 16); s.ub(0, 6);
    s.ub(4, 4); s.ub(0, 4); s.ub(8, 4);
    s.bit = 0;
    return s;
}

static Swf startSound(int id, int volume)
{
    Swf s;
    s.u16(id);
    s.u8(0x08);                 // has a volume envelope
    s.u8(1); s.u32(0); s.u16(volume); s.u16(volume);
    return s;
}

// A font like squareFont, but two A's in a row are pulled 100 units closer together.
static Swf kernedFont(int id)
{
    Swf f = squareFont(id);
    f.bytes.chop(2);            // the empty kerning table
    f.u16(1);
    f.u8('A'); f.u8('A'); f.u16(0x10000 - 100);
    return f;
}

static Swf htmlBox(int id, int font, const char *words)
{
    Swf t;
    t.u16(id);
    t.rect(4000, 2000);
    t.u8(0x85); t.u8(0x02);     // words, colour and font; the words are HTML
    t.u16(font);
    t.u16(400);
    t.rgba(0, 0, 0);
    t.u8(0);
    t.add(words); t.u8(0);
    return t;
}

// Made with a standard LZMA packer: the two-frame test movie as a "ZWS" file, and 300 numbered phrases
// ("frame 0 of the movie; frame 1 of the movie; ...") packed with unusual settings.
static const char LzmaMovie[] =
    "5a57530dac000000870000005d00000100003ffffc245f81ff258f7c478dc9264dd703c2d79cfca5361a94fb477f605b2205"
    "7fb0a2b55c7f7612f054d7ce5398c73f500703d4fbe8af92229253aa0f7cf9698be53d6a6cd9d8209c90368b1cf63d0c5863"
    "b77c97caef500d73f8060bb87a63173fb9cda4a40b3b0effe6b846d108cca9de5b1e3913db39dafb5a57167b1357c4cffe8c"
    "0200";
static const char LzmaPhrases[] =
    "380000010000331c88885fc4fa7e42e28eea8fcab8ba35b4104c6378393dffbeed2213fd496fafad7428cd04b4471aa6460f"
    "bc93e1dea935115f126b67a0a74c36eff90cbb03183e75967cce6577667c3fcf220456e4a42cd03fe04955fd7200de40a899"
    "e01bf9ed44b80b36e3219ad129d779f21d7db70c39ff6eb259d0ff64369b3fa88e1dc74fbc41167357e4241d2555e496f7d9"
    "4db1dc0c01e315be21ea3a7ee1a6eb9699f07808a328ab9cd47f529e001e7e446907bd28f46c330b05255af18c250277aa15"
    "f6d7d2eecbcddde15046471d70a678a2d59dbfa76a445f7e815712078209715ad495b861354e572de9c245d069d9783e6dd5"
    "b8e07003925725dded4e38aee569999ba8fd8a82add76dcc3e1851de298fb6190591b09e9c238c20370df84a72e1689d331a"
    "8fac1985d38050e19bc9884cdd789fb5d707d735dac2d9db00e31d5928a592dfee8d491b22086e477ecb6c6d16ed0b9701f5"
    "14b4ffffad72efc0";

// One movie with every kind of thing the importer reads, for the damage tests.
static QByteArray everythingMovie()
{
    Swf body;
    body.tag(32, testShape(1));
    body.tag(32, squareShape(2, gradientFill(0x10)));
    body.tag(32, squareShape(3, gradientFill(0x12)));
    body.tag(20, dotPicture(4));
    body.tag(36, tablePicture(5));
    body.tag(21, jpegPicture(6, false));
    body.tag(35, jpegPicture(7, true));
    body.tag(32, squareShape(8, pictureFill(4, 2000)));
    body.tag(48, squareFont(9));
    body.tag(11, fixedText(10, 9));
    body.tag(37, textBox(11, 9, "AA\rA"));
    body.tag(34, button(12, 1, 2));
    body.tag(46, morphShape(13));
    body.tag(32, squareShape(14, solid(0, 0, 0), 2000));
    body.tag(26, place(0x46, 1, 14, 2000, 2000, 5));    // a mask over depths 2 to 5
    body.tag(26, place(0x06, 2, 1, 0, 0));
    body.tag(26, place(0x06, 3, 2, 200, 0));
    body.tag(26, place(0x06, 6, 8, 400, 0));
    body.tag(26, place(0x06, 7, 10, 0, 0));
    body.tag(26, place(0x06, 8, 11, 0, 3000));
    body.tag(26, place(0x06, 9, 12, 0, 4000));
    body.tag(26, place(0x16, 10, 13, 5000, 0, 20000));
    body.tag(1, Swf());
    body.tag(83, styledLines(15));
    body.tag(39, stillClip(16, 2));
    body.tag(56, exportName(16, "Box"));
    body.tag(48, kernedFont(17));
    body.tag(37, htmlBox(18, 17, "<p align=\"center\"><b>A</b><font color=\"#ff0000\" size=\"30\">AA A</font></p>"));
    body.tag(14, adpcmSound(19));
    body.tag(70, placeWith(0x01, 11, 16, 0, 5000, shadowFilter()));
    body.tag(70, placeWith(0x01, 12, 16, 0, 6000, swapFilter()));
    body.tag(26, place(0x06, 13, 15, 0, 0));
    body.tag(26, place(0x06, 14, 16, 100, 0));
    body.tag(26, placeBlue(15, 8, 0, 0));
    body.tag(26, place(0x06, 16, 18, 0, 0));
    body.tag(15, startSound(19, 16384));
    Swf head;
    head.u8(0); head.u8(0x26); head.u16(100); head.u16(0);
    body.tag(45, head);
    Swf block;
    block.u16(100); block.u16(0); block.add("\xff\xfb\x90\x00");
    body.tag(19, block);
    body.tag(26, place(0x15, 10, 0, 5000, 0, 60000));
    body.tag(1, Swf());
    return wrap(body);
}

class SwfTests : public GuiTest {
    Q_OBJECT

    // Everything showing on one frame, bottom first.
    static Frame drawing(const SwfMovie &movie, int frame)
    {
        Frame all;
        for (const Layer &layer : movie.layers)
            all += layer.frames.value(layer.still ? 0 : frame);
        return all;
    }

    // Reads a movie made of the given tags and puts it on the page.
    SwfMovie open(const Swf &tags)
    {
        SwfMovie movie;
        QString error;
        if (!readSwf(wrap(tags), &movie, &error))
            QTest::qFail(qPrintable(error), __FILE__, __LINE__);
        doc->adopt(movie.layers, movie.holds, movie.page, movie.background, movie.fps, movie.symbols, movie.sounds);
        canvas->fitPage();
        return movie;
    }

private slots:
    void readsFlashMovies()
    {
        for (bool compressed : {false, true}) {
            SwfMovie movie;
            QString error;
            QVERIFY2(readSwf(testMovie(compressed), &movie, &error), qPrintable(error));
            QCOMPARE(movie.page, QSizeF(550, 400));
            QCOMPARE(movie.fps, 24);
            QCOMPARE(movie.background, QColor(10, 20, 30));
            QCOMPARE(movie.holds, QVector<int>({1, 1}));
            QCOMPARE(movie.layers.size(), 1);
            QCOMPARE(movie.layers[0].name, QString("Layer 1"));
            QVERIFY(!movie.layers[0].still);
            QVERIFY(movie.notes.isEmpty());
            const Frame frame = drawing(movie, 0);
            QCOMPARE(frame.size(), 2);
            QVERIFY(frame[0].fill);
            QCOMPARE(frame[0].color, QColor(255, 0, 0));
            QVERIFY(frame[0].path.contains(QPointF(30, 30)));
            QVERIFY(!frame[0].path.contains(QPointF(110, 110)));      // the hole
            QVERIFY(!frame[1].fill);
            QCOMPARE(frame[1].width, 3.0);
            QCOMPARE(frame[1].color, QColor(0, 0, 255));
            QCOMPARE(drawing(movie, 1)[0].path.boundingRect().x(), 110.0);
        }
        SwfMovie movie;
        QString error;
        QVERIFY(readSwf(testMovie(false, true), &movie, &error));   // animation inside a movie clip
        QCOMPARE(movie.holds.size(), 2);
        QCOMPARE(drawing(movie, 1)[0].path.boundingRect().x(), 110.0);
    }

    void unpacksZlibWithinALimit()
    {
        QByteArray plain;
        quint32 seed = 7;
        for (int i = 0; i < 200000; ++i) {
            seed = seed * 1103515245 + 12345;
            plain.append(char(i % 97 < 60 ? i / 300 : seed >> 24));     // some runs, some noise
        }
        for (int level : {0, 1, 9}) {     // stored blocks, then the two kinds of packed block
            const QByteArray packed = qCompress(plain, level).mid(4);
            const uchar *data = reinterpret_cast<const uchar *>(packed.constData());
            QByteArray out;
            QVERIFY(swfInflate(data, packed.size(), plain.size(), &out));
            QCOMPARE(out, plain);
            QVERIFY(!swfInflate(data, packed.size(), plain.size() - 1, &out));    // more than allowed
            QVERIFY(out.size() < plain.size());
            QVERIFY(!swfInflate(data, packed.size() / 2, plain.size(), &out));    // cut short
        }
        const QByteArray tiny = qCompress(QByteArray("abcabcabcabc")).mid(4);
        QByteArray out;
        QVERIFY(swfInflate(reinterpret_cast<const uchar *>(tiny.constData()), tiny.size(), 100, &out));
        QCOMPARE(out, QByteArray("abcabcabcabc"));
    }

    void unpacksLzmaMovies()
    {
        QByteArray phrases;
        for (int i = 0; i < 300; ++i)
            phrases += "frame " + QByteArray::number(i) + " of the movie; ";
        const QByteArray packed = QByteArray::fromHex(LzmaPhrases);
        const uchar *data = reinterpret_cast<const uchar *>(packed.constData());
        QByteArray out;
        QVERIFY(swfLzma(data, packed.size(), 1 << 20, &out));       // runs to the end marker
        QCOMPARE(out, phrases);
        QVERIFY(swfLzma(data, packed.size(), 1000, &out));          // stops at the size the caller allows
        QCOMPARE(out, phrases.left(1000));
        QVERIFY(!swfLzma(data, packed.size() / 2, 1 << 20, &out));  // cut short
        QVERIFY(out.size() < phrases.size() && phrases.startsWith(out));

        const QByteArray zws = QByteArray::fromHex(LzmaMovie);
        SwfMovie movie, plain;
        QString error;
        QVERIFY2(readSwf(zws, &movie, &error), qPrintable(error));
        QVERIFY(readSwf(testMovie(false), &plain, &error));
        QCOMPARE(movie.page, plain.page);
        QCOMPARE(movie.background, plain.background);
        QCOMPARE(movie.holds, plain.holds);
        QVERIFY(movie.notes.isEmpty());
        for (int i = 0; i < 2; ++i)
            QVERIFY(sameFrame(drawing(movie, i), drawing(plain, i)));

        // Damage must never crash or hang it either.
        for (int n = 0; n < zws.size(); ++n)
            readSwf(zws.left(n), &movie, &error);
        quint32 seed = 99;
        for (int round = 0; round < 3000; ++round) {
            QByteArray bad = round % 2 ? zws : QByteArray("ZWS\x0d\x00\x00\x10\x00\x00\x00\x00\x00", 12) + packed;
            for (int k = 0; k < 1 + round % 5; ++k) {
                seed = seed * 1103515245 + 12345;
                const int at = 8 + int((seed >> 8) % quint32(bad.size() - 8));
                seed = seed * 1103515245 + 12345;
                bad[at] = char(seed >> 16);
            }
            readSwf(bad, &movie, &error);
        }
    }

    void gradientsComeAcross()
    {
        Swf tags;
        tags.tag(32, squareShape(1, gradientFill(0x10)));
        tags.tag(32, squareShape(2, gradientFill(0x12)));
        tags.tag(32, squareShape(3, gradientFill(0x13)));
        tags.tag(26, place(0x06, 1, 1, 200, 200));          // at 10, 10 px
        tags.tag(26, place(0x06, 2, 2, 4400, 200));         // at 220, 10
        tags.tag(26, place(0x06, 3, 3, 200, 4400));         // at 10, 220
        tags.tag(1, Swf());
        const SwfMovie movie = open(tags);
        QVERIFY(movie.notes.isEmpty());
        const Frame frame = drawing(movie, 0);
        QCOMPARE(frame.size(), 3);

        const QGradient *across = frame[0].brush.gradient();
        QVERIFY(across && across->type() == QGradient::LinearGradient);
        QCOMPARE(across->stops().size(), 2);
        QCOMPARE(across->stops().first().second, QColor(255, 0, 0));
        // The gradient's own square (819.2 px each way) lands exactly on the shape.
        const QPointF left = frame[0].brush.transform().map(QPointF(-819.2, 0));
        const QPointF right = frame[0].brush.transform().map(QPointF(819.2, 0));
        QVERIFY(qAbs(left.x() - 10) < 0.01 && qAbs(right.x() - 210) < 0.01 && qAbs(left.y() - 110) < 0.01);
        QCOMPARE(frame[0].color, QColor(127, 0, 127));      // the stand-in for code that ignores brushes
        QVERIFY(pixelAt({20, 100}).red() > 200 && pixelAt({20, 100}).blue() < 60);
        QVERIFY(pixelAt({200, 100}).blue() > 200 && pixelAt({200, 100}).red() < 60);

        const QGradient *round = frame[1].brush.gradient();
        QVERIFY(round && round->type() == QGradient::RadialGradient);
        QVERIFY(pixelAt({320, 110}).red() > 220);            // the middle
        QVERIFY(pixelAt({225, 110}).blue() > 200);           // the rim

        const QGradient *spot = frame[2].brush.gradient();
        QVERIFY(spot && spot->type() == QGradient::RadialGradient);
        const auto *radial = static_cast<const QRadialGradient *>(spot);
        QVERIFY(qAbs(radial->focalPoint().x() - 409.6) < 0.01);
        QVERIFY(qAbs(radial->radius() - 819.2) < 0.01);
        shot("flash-gradients");
    }

    void picturesComeAcross()
    {
        if (!QImageWriter::supportedImageFormats().contains("jpg"))
            QSKIP("this Qt has no JPEG support");
        Swf tags;
        tags.tag(20, dotPicture(1));
        tags.tag(36, tablePicture(2));
        tags.tag(21, jpegPicture(3, false));
        tags.tag(35, jpegPicture(4, true));
        tags.tag(32, squareShape(5, pictureFill(1, 2000)));      // each dot 100 px wide
        tags.tag(32, squareShape(6, pictureFill(2, 2000)));
        tags.tag(32, squareShape(7, pictureFill(3, 500)));
        tags.tag(32, squareShape(8, pictureFill(4, 500)));
        Swf tables, old;
        old.u16(9);
        splitJpeg(greenJpeg(), &tables, &old);
        tags.tag(8, tables);
        tags.tag(6, old);
        tags.tag(32, squareShape(10, pictureFill(9, 500)));
        tags.tag(26, place(0x06, 5, 10, 8600, 200));
        tags.tag(26, place(0x06, 1, 5, 200, 200));
        tags.tag(26, place(0x06, 2, 6, 4400, 200));
        tags.tag(26, place(0x06, 3, 7, 200, 4400));
        tags.tag(26, place(0x06, 4, 8, 4400, 4400));
        tags.tag(1, Swf());
        tags.tag(26, place(0x05, 1, 0, 300, 200));
        tags.tag(1, Swf());
        const SwfMovie movie = open(tags);
        QVERIFY2(movie.notes.isEmpty(), qPrintable(movie.notes.join(" | ")));
        const Frame frame = drawing(movie, 0);
        QCOMPARE(frame.size(), 5);

        QCOMPARE(frame[0].brush.style(), Qt::TexturePattern);
        const QImage dots = frame[0].brush.textureImage();
        QCOMPARE(dots.size(), QSize(2, 2));
        QCOMPARE(dots.pixelColor(0, 0), QColor(255, 0, 0));
        QCOMPARE(dots.pixelColor(1, 0), QColor(0, 255, 0));
        QCOMPARE(dots.pixelColor(0, 1), QColor(0, 0, 255));
        QCOMPARE(dots.pixelColor(1, 1), QColor(255, 255, 255));
        QCOMPARE(frame[0].brush.transform().m11(), 100.0);
        QCOMPARE(frame[0].brush.transform().dx(), 10.0);
        QVERIFY(pixelAt({60, 60}).red() > 200 && pixelAt({60, 60}).green() < 60);
        QVERIFY(pixelAt({160, 60}).green() > 200 && pixelAt({160, 60}).red() < 60);
        QVERIFY(pixelAt({60, 160}).blue() > 200);
        // The same picture on the next frame is the same image, so it is saved only once.
        QCOMPARE(drawing(movie, 1)[0].brush.textureImage().cacheKey(), dots.cacheKey());

        const QImage table = frame[1].brush.textureImage();
        QCOMPARE(table.size(), QSize(2, 1));
        QCOMPARE(table.pixelColor(0, 0), QColor(255, 0, 0));
        QCOMPARE(table.pixelColor(1, 0).alpha(), 0);

        const QImage jpeg = frame[2].brush.textureImage();
        QCOMPARE(jpeg.size(), QSize(8, 8));
        QVERIFY(jpeg.pixelColor(4, 4).green() > 180 && jpeg.pixelColor(4, 4).red() < 30);
        const QImage faded = frame[3].brush.textureImage();
        QCOMPARE(faded.pixelColor(1, 4).alpha(), 0);
        QCOMPARE(faded.pixelColor(6, 4).alpha(), 255);
        QVERIFY(faded.pixelColor(6, 4).green() > 180);
        const QImage old8 = frame[4].brush.textureImage();    // tables in one tag, the picture in another
        QCOMPARE(old8.size(), QSize(8, 8));
        QVERIFY(old8.pixelColor(4, 4).green() > 180 && old8.pixelColor(4, 4).red() < 30);
        shot("flash-pictures");

        // A picture placed half faded is a see-through copy, the same copy on every frame that uses it.
        Swf fading;
        fading.tag(20, dotPicture(1));
        fading.tag(32, squareShape(2, pictureFill(1, 2000)));
        fading.tag(32, testShape(3));
        Swf half;                                           // new item, matrix, colour change: alpha x 128/256
        half.u8(0x0e); half.u16(1); half.u16(2); half.shift(0, 0);
        half.ub(0, 1); half.ub(1, 1); half.ub(10, 4);
        half.ub(256, 10); half.ub(256, 10); half.ub(256, 10); half.ub(128, 10);
        fading.tag(26, half);
        fading.tag(26, place(0x06, 2, 2, 4400, 0));         // the same picture at full strength
        fading.tag(26, place(0x06, 3, 3, 0, 4400));
        fading.tag(1, Swf());
        fading.tag(26, place(0x05, 3, 0, 200, 4400));
        fading.tag(1, Swf());
        const SwfMovie dimmed = open(fading);
        const QImage weak = drawing(dimmed, 0)[0].brush.textureImage();
        QCOMPARE(weak.pixelColor(0, 0).alpha(), 127);
        QCOMPARE(weak.pixelColor(0, 0).red(), 255);
        QCOMPARE(drawing(dimmed, 0)[1].brush.textureImage().pixelColor(0, 0), QColor(255, 0, 0));
        QCOMPARE(drawing(dimmed, 1)[0].brush.textureImage().cacheKey(), weak.cacheKey());
        QVERIFY(pixelAt({50, 50}).red() == 255 && qAbs(pixelAt({50, 50}).green() - 128) < 3);   // on white
    }

    void aLetterNumberPastTheFontIsSkipped()
    {
        Swf text;                                           // 32-bit letter numbers, one of them "negative"
        text.u16(2);
        text.rect(4000, 1000);
        text.shift(0, 1000);
        text.u8(32); text.u8(16);
        text.u8(0x8f);
        text.u16(1);
        text.u8(0); text.u8(128); text.u8(0);
        text.u16(0); text.u16(0);
        text.u16(400);
        text.u8(1);
        text.ub(0xffffffffu, 32); text.ub(600, 16);
        text.u8(0);
        Swf tags;
        tags.tag(48, squareFont(1));
        tags.tag(11, text);
        tags.tag(26, place(0x06, 1, 2, 0, 0));
        tags.tag(1, Swf());
        const SwfMovie movie = open(tags);                  // must not crash
        QVERIFY(movie.layers.isEmpty() || drawing(movie, 0).isEmpty());
    }

    void textComesAcross()
    {
        Swf tags;
        tags.tag(48, squareFont(1));
        tags.tag(11, fixedText(2, 1));
        tags.tag(37, textBox(3, 1, "AA"));
        tags.tag(26, place(0x06, 1, 2, 0, 0));
        tags.tag(26, place(0x06, 2, 3, 0, 2000));           // the box's top at 100 px
        tags.tag(1, Swf());
        SwfMovie movie = open(tags);
        QVERIFY2(movie.notes.isEmpty(), qPrintable(movie.notes.join(" | ")));
        Frame frame = drawing(movie, 0);
        QCOMPARE(frame.size(), 2);

        // Letters are 1000/1024 of the 20 px text height, sitting on the baseline at 50 px.
        const double side = 20 * 1000 / 1024.0;
        QVERIFY(frame[0].fill);
        QCOMPARE(frame[0].color, QColor(0, 128, 0));
        const QRectF fixed = frame[0].path.boundingRect();
        QVERIFY(qAbs(fixed.left()) < 0.01 && qAbs(fixed.right() - (30 + side)) < 0.01);
        QVERIFY(qAbs(fixed.bottom() - 50) < 0.01 && qAbs(fixed.top() - (50 - side)) < 0.01);
        QVERIFY(frame[0].path.contains(QPointF(10, 40)) && frame[0].path.contains(QPointF(40, 40)));
        QVERIFY(!frame[0].path.contains(QPointF(25, 40)));  // the gap between the letters
        QVERIFY(pixelAt({10, 40}).green() > 100 && pixelAt({10, 40}).red() < 60);

        // The text box uses the font's own letters: a 2 px gutter, then one advance (1100 units) apart.
        const QRectF boxed = frame[1].path.boundingRect();
        const double advance = 20 * 1100 / 1024.0, ascent = 20 * 900 / 1024.0;
        QVERIFY(qAbs(boxed.left() - 2) < 0.01 && qAbs(boxed.right() - (2 + advance + side)) < 0.01);
        QVERIFY(qAbs(boxed.bottom() - (100 + 2 + ascent)) < 0.01);
        QCOMPARE(frame[1].color, QColor(0, 0, 0));
        shot("flash-text");

        // A box that wraps its words starts a new line when the next word will not fit: two of these
        // 86 px words fit across the 196 px inside the box, the third goes underneath.
        Swf wrapped;
        wrapped.tag(48, squareFont(1));
        wrapped.tag(37, textBox(2, 1, "AAAA AAAA AAAA", true));
        wrapped.tag(26, place(0x06, 1, 2, 0, 0));
        wrapped.tag(1, Swf());
        movie = open(wrapped);
        const QRectF lines = drawing(movie, 0)[0].path.boundingRect();
        QVERIFY(lines.right() < 198 && lines.right() > 150);
        QVERIFY(qAbs(lines.bottom() - (2 + ascent + 20)) < 0.01);
        QVERIFY(qAbs(lines.top() - (2 + ascent - side)) < 0.01);

        // Without letters of its own, a text box borrows a font from the computer, and says so.
        Swf plain;
        plain.tag(37, textBox(1, 0, "Hello"));
        plain.tag(26, place(0x06, 1, 1, 0, 0));
        plain.tag(1, Swf());
        movie = open(plain);
        QCOMPARE(movie.notes.size(), 1);
        QVERIFY(movie.notes[0].contains("font from this computer"));
    }

    // The first versions of the font, text, button and picture tags, and the finer third font format.
    void olderAndNewerFormsComeAcross()
    {
        Swf tags;
        tags.tag(10, bareFont(1));
        tags.tag(33, fixedText(2, 1, true));                // text with see-through colour
        tags.tag(75, squareFont(3));                        // the same numbers mean letters 20 times smaller
        tags.tag(11, fixedText(4, 3));
        tags.tag(32, testShape(5));
        Swf button;
        button.u16(6);
        button.u8(0x02); button.u16(5); button.u16(1); button.shift(9000, 0);   // under the mouse only
        button.u8(0x01); button.u16(5); button.u16(2); button.shift(0, 0);
        button.u8(0);
        button.u8(0);                                       // no script
        tags.tag(7, button);
        Swf dots;                                           // one 15-bit dot, pure red
        dots.u16(7); dots.u8(4); dots.u16(1); dots.u16(1);
        dots.add(qCompress(QByteArray("\x7c\x00\x00\x00", 4)).mid(4));
        tags.tag(20, dots);
        tags.tag(32, squareShape(8, pictureFill(7, 4000)));
        tags.tag(37, textBox(9, 1, "Hi"));                  // its font cannot say which letter is which
        tags.tag(26, place(0x06, 1, 2, 0, 0));
        tags.tag(26, place(0x06, 2, 4, 0, 2000));
        tags.tag(26, place(0x06, 3, 6, 2000, 2000));
        tags.tag(26, place(0x06, 4, 8, 6000, 2000));
        tags.tag(26, place(0x06, 5, 9, 0, 6000));
        tags.tag(1, Swf());
        const SwfMovie movie = open(tags);
        QVERIFY(movie.layers.size() >= 4);                  // a fifth when this computer has a font for "Hi"
        const double side = 20 * 1000 / 1024.0;
        const Stroke old = movie.layers[0].frames[0][0];
        QCOMPARE(old.color, QColor(0, 128, 0, 128));
        QVERIFY(qAbs(old.path.boundingRect().right() - (30 + side)) < 0.01);
        const QRectF fine = movie.layers[1].frames[0][0].path.boundingRect();
        QVERIFY(qAbs(fine.width() - (30 + side / 20)) < 0.01 && qAbs(fine.height() - side / 20) < 0.01);
        QCOMPARE(movie.layers[2].frames[0].size(), 2);      // the button's resting shape, once
        QCOMPARE(movie.layers[2].frames[0][0].path.boundingRect().x(), 100.0);
        QCOMPARE(movie.layers[3].frames[0][0].brush.textureImage().pixelColor(0, 0), QColor(255, 0, 0));
        QVERIFY(movie.notes.join(' ').contains("font from this computer"));
    }

    void buttonsShowTheirRestingLook()
    {
        Swf tags;
        tags.tag(32, testShape(1));
        tags.tag(32, squareShape(2, solid(0, 255, 0)));
        tags.tag(34, button(3, 1, 2));
        tags.tag(26, place(0x06, 1, 3, 200, 200));
        tags.tag(1, Swf());
        const SwfMovie movie = open(tags);
        const Frame frame = drawing(movie, 0);
        QCOMPARE(frame.size(), 2);                          // the red square and its line; not the green one
        QCOMPARE(frame[0].color, QColor(255, 0, 0));
        QCOMPARE(frame[0].path.boundingRect().x(), 10.0);
        QCOMPARE(movie.notes.size(), 1);
        QVERIFY(movie.notes[0].startsWith("Buttons are shown"));
    }

    void masksCutWhatIsUnderThem()
    {
        Swf tags;
        tags.tag(32, testShape(1));
        tags.tag(32, squareShape(2, solid(0, 0, 0)));
        tags.tag(26, place(0x46, 1, 2, 2000, 2000, 5));     // shows only 100..300 px each way, up to depth 5
        tags.tag(26, place(0x06, 2, 1, 0, 0));
        tags.tag(26, place(0x06, 6, 1, 6000, 0));           // above the mask's reach
        tags.tag(1, Swf());
        const SwfMovie movie = open(tags);
        QVERIFY(movie.notes.isEmpty());
        QCOMPARE(movie.layers.size(), 2);                   // the mask itself draws nothing
        const Frame under = movie.layers[0].frames[0];
        QCOMPARE(under.size(), 2);
        QVERIFY(under[0].fill);
        QCOMPARE(under[0].color, QColor(255, 0, 0));
        QVERIFY(under[0].path.contains(QPointF(175, 120)));
        QVERIFY(!under[0].path.contains(QPointF(50, 50)));         // outside the mask
        QVERIFY(!under[0].path.contains(QPointF(120, 120)));       // the hole is still a hole
        const QRectF cut = under[0].path.boundingRect();
        QVERIFY(cut.left() > 99.9 && cut.top() > 99.9 && cut.right() < 200.1 && cut.bottom() < 200.1);
        // The line ran from 0 to 200 px; the part that is left is the filled shape of a 3 px line.
        QVERIFY(under[1].fill);
        QCOMPARE(under[1].color, QColor(0, 0, 255));
        const QRectF line = under[1].path.boundingRect();
        QVERIFY(line.left() > 99.9 && line.right() > 200 && line.right() < 202 && qAbs(line.height() - 3) < 0.1);
        QCOMPARE(pixelAt({50, 50}), doc->background);
        QVERIFY(pixelAt({175, 120}).red() > 200);
        QCOMPARE(movie.layers[1].frames[0].size(), 2);      // untouched
        QVERIFY(!movie.layers[1].frames[0][1].fill);
        shot("flash-mask");
    }

    void shapeTweensComeAcross()
    {
        Swf tags;
        tags.tag(46, morphShape(1));
        tags.tag(26, place(0x16, 1, 1, 0, 0, 0));
        tags.tag(1, Swf());
        tags.tag(26, place(0x15, 1, 0, 0, 0, 32768));
        tags.tag(1, Swf());
        tags.tag(26, place(0x15, 1, 0, 0, 0, 65535));
        tags.tag(1, Swf());
        const SwfMovie movie = open(tags);
        QVERIFY(movie.notes.isEmpty());
        QCOMPARE(movie.holds.size(), 3);
        const double sides[3] = {100, 150, 200};
        const int reds[3] = {255, 127, 0};
        for (int i = 0; i < 3; ++i) {
            const Frame frame = drawing(movie, i);
            QCOMPARE(frame.size(), 1);
            QVERIFY(frame[0].fill);
            QVERIFY(qAbs(frame[0].path.boundingRect().width() - sides[i]) < 0.1);
            QVERIFY(qAbs(frame[0].path.boundingRect().height() - sides[i]) < 0.1);
            QVERIFY(qAbs(frame[0].color.red() - reds[i]) <= 1);
            QVERIFY(qAbs(frame[0].color.blue() - (255 - reds[i])) <= 1);
        }
    }

    void depthsBecomeLayersAndPausesBecomeHolds()
    {
        Swf tags;
        tags.tag(32, squareShape(1, solid(0, 0, 255)));
        tags.tag(32, testShape(2));
        tags.tag(26, place(0x06, 3, 1, 0, 0));              // a backdrop that never changes
        tags.tag(26, place(0x06, 8, 2, 200, 200));
        for (int i = 0; i < 4; ++i)
            tags.tag(1, Swf());                             // four frames exactly alike
        tags.tag(26, place(0x05, 8, 0, 2200, 200));
        tags.tag(1, Swf());
        const SwfMovie movie = open(tags);
        QCOMPARE(movie.holds, QVector<int>({4, 1}));
        QCOMPARE(movie.layers.size(), 2);
        QCOMPARE(movie.layers[0].name, QString("Layer 1"));
        QCOMPARE(movie.layers[1].name, QString("Layer 2"));
        QVERIFY(movie.layers[0].still);
        QCOMPARE(movie.layers[0].frames.size(), 1);
        QCOMPARE(movie.layers[0].frames[0][0].color, QColor(0, 0, 255));
        QVERIFY(!movie.layers[1].still);
        QCOMPARE(movie.layers[1].frames.size(), 2);
        QCOMPARE(movie.layers[1].frames[1][0].path.boundingRect().x(), 110.0);
        QCOMPARE(doc->frameCount(), 2);
        QCOMPARE(doc->hold(0), 4);
        QCOMPARE(doc->totalTicks(), 5);
        QCOMPARE(doc->layerCount(), 2);
        QVERIFY(doc->layers()[0].still);

        // A one-frame movie that is nothing but one movie clip: the clip's own depths become the layers.
        Swf clip;
        clip.u16(3);
        clip.u16(2);
        clip.tag(26, place(0x06, 1, 1, 0, 0));
        clip.tag(26, place(0x06, 2, 2, 0, 0));
        clip.tag(1, Swf());
        clip.tag(26, place(0x05, 2, 0, 2000, 0));
        clip.tag(1, Swf());
        clip.tag(0, Swf());
        Swf nested;
        nested.tag(32, squareShape(1, solid(0, 0, 255)));
        nested.tag(32, testShape(2));
        nested.tag(39, clip);
        nested.tag(26, place(0x06, 1, 3, 200, 200));
        nested.tag(1, Swf());
        const SwfMovie inside = open(nested);
        QCOMPARE(inside.holds, QVector<int>({1, 1}));
        QCOMPARE(inside.layers.size(), 2);
        QVERIFY(inside.layers[0].still && !inside.layers[1].still);
        QCOMPARE(inside.layers[0].frames[0][0].path.boundingRect().x(), 10.0);
        QCOMPARE(inside.layers[1].frames[1][0].path.boundingRect().x(), 110.0);

        // A pause longer than one frame may hold becomes several frames.
        Swf pause;
        pause.tag(32, testShape(1));
        pause.tag(26, place(0x06, 1, 1, 0, 0));
        for (int i = 0; i < Document::MaxHold + 10; ++i)
            pause.tag(1, Swf());
        SwfMovie held = open(pause);
        QCOMPARE(held.holds, QVector<int>({Document::MaxHold, 10}));

        // More depths than layers allowed: neighbours share a layer and nothing changes order.
        Swf many;
        many.tag(32, squareShape(1, solid(0, 0, 0), 200));
        const int depths = Document::MaxLayers + 7;
        for (int d = 1; d <= depths; ++d)
            many.tag(26, place(0x06, d * 3, 1, d * 100, 0));
        many.tag(1, Swf());
        const SwfMovie crowded = open(many);
        QCOMPARE(crowded.layers.size(), int(Document::MaxLayers));
        const Frame all = drawing(crowded, 0);
        QCOMPARE(all.size(), depths);
        for (int i = 0; i < all.size(); ++i)
            QCOMPARE(all[i].path.boundingRect().x(), (i + 1) * 5.0);
        for (const Layer &layer : crowded.layers)
            QVERIFY(!layer.frames[0].isEmpty());
    }

    void longAndCrowdedMoviesAreCutToFit()
    {
        // More different frames than a drawing may have: the first of them come in, and a note says so.
        Swf moving;
        moving.tag(32, testShape(1));
        moving.tag(26, place(0x06, 1, 1, 0, 0));
        moving.tag(1, Swf());
        for (int i = 1; i < Document::MaxFrames + 5; ++i) {
            moving.tag(26, place(0x05, 1, 0, i * 20, 0));
            moving.tag(1, Swf());
        }
        SwfMovie movie;
        QString error;
        QVERIFY(readSwf(wrap(moving), &movie, &error));
        QCOMPARE(movie.holds.size(), int(Document::MaxFrames));
        QCOMPARE(movie.notes, QStringList{"Only the first 2000 frames were brought in."});

        // A million shapes from a few hundred bytes (clips of clips): too much on the second frame keeps
        // the first; too much on the very first frame is refused in plain words. Neither may take long.
        auto crowd = [](int id, int of) {
            Swf clip;
            clip.u16(id);
            clip.u16(1);
            for (int d = 1; d <= 100; ++d)
                clip.tag(26, place(0x06, d, of, d * 20, 0));
            clip.tag(1, Swf());
            clip.tag(0, Swf());
            return clip;
        };
        QElapsedTimer timer;
        timer.start();
        for (bool atOnce : {false, true}) {
            Swf tags;
            tags.tag(32, testShape(1));
            tags.tag(39, crowd(2, 1));
            tags.tag(39, crowd(3, 2));
            tags.tag(26, place(0x06, 1, 1, 0, 0));
            if (!atOnce)
                tags.tag(1, Swf());
            for (int d = 2; d <= 100; ++d)
                tags.tag(26, place(0x06, d, 3, 0, d * 20));
            tags.tag(1, Swf());
            const bool ok = readSwf(wrap(tags), &movie, &error);
            QCOMPARE(ok, !atOnce);
            if (atOnce) {
                QCOMPARE(error, QString("This movie has too much in it for Driftline to open."));
            } else {
                QCOMPARE(movie.holds.size(), 1);
                QVERIFY(movie.notes.join(' ').contains("only the first part was brought in"));
            }
        }
        QVERIFY(timer.elapsed() < 10000);
    }

    void survivesDamagedMovies()
    {
        SwfMovie movie;
        QString error;
        QVERIFY(!readSwf("hello", &movie, &error));
        QVERIFY(readSwf(everythingMovie(), &movie, &error));
        // Qt's picture readers complain about every damaged JPEG; thousands of those would bury real output.
        QLoggingCategory::setFilterRules("qt.gui.imageio*=false");
        QElapsedTimer timer;
        timer.start();
        for (const QByteArray &good : {testMovie(false), testMovie(true), everythingMovie()}) {
            for (int n = 0; n < good.size(); ++n)
                readSwf(good.left(n), &movie, &error);
            quint32 seed = 12345;
            for (int round = 0; round < 3000; ++round) {
                QByteArray bad = good;
                for (int k = 0; k < 1 + round % 6; ++k) {
                    seed = seed * 1103515245 + 12345;
                    const int at = 8 + int((seed >> 8) % quint32(bad.size() - 8));
                    seed = seed * 1103515245 + 12345;
                    bad[at] = char(seed >> 16);
                }
                readSwf(bad, &movie, &error);
            }
        }
        QVERIFY2(timer.elapsed() < 120000, "damaged movies took far too long to read");

        // A tiny file that claims to unpack into something enormous is cut off at what its header says.
        QByteArray bomb(40 * 1024 * 1024, '\0');
        const QByteArray packed = qCompress(bomb).mid(4);
        Swf file;
        file.u8('C'); file.u8('W'); file.u8('S'); file.u8(6);
        file.u32(8 + 1000);
        timer.restart();
        readSwf(file.bytes + packed, &movie, &error);
        QVERIFY(timer.elapsed() < 2000);
        QLoggingCategory::setFilterRules(QString());
    }

    // Small files built to make the reader work for ever or take all the memory.
    void hostileMoviesFinishQuickly()
    {
        SwfMovie movie;
        QString error;
        QElapsedTimer timer;
        auto quick = [&](const char *what, const Swf &tags) {
            timer.start();
            readSwf(wrap(tags, true), &movie, &error);
            qInfo() << what << timer.elapsed() << "ms";
            return timer.elapsed() < 20000;
        };

        // A fill with a great many edges that all start at one point.
        Swf dots;
        dots.u16(1);
        dots.rect(100, 100);
        dots.u8(1); dots.u8(0); dots.rgba(255, 0, 0);
        dots.u8(0);
        dots.ub(2, 4); dots.ub(2, 4);
        dots.moveTo(0, 0, 0, 1, 0);
        for (int i = 0; i < 190000; ++i) {
            dots.ub(3, 2); dots.ub(0, 4); dots.ub(1, 1); dots.ub(0, 2); dots.ub(0, 2);
        }
        dots.ub(0, 6);
        Swf one;
        for (int id = 1; id <= 10; ++id) {
            dots.bytes[0] = char(id);
            one.tag(32, dots);
        }
        one.tag(26, place(0x06, 1, 1, 0, 0));
        one.tag(1, Swf());
        QVERIFY(quick("edges at one point", one));

        // Clips holding thousands of clips holding thousands of nothing.
        auto clip = [](int id, int of) {
            Swf s;
            s.u16(id);
            s.u16(1);
            for (int d = 1; d <= 3000; ++d)
                s.tag(26, place(0x06, d, of, 0, 0));
            s.tag(1, Swf());
            s.tag(0, Swf());
            return s;
        };
        Swf nothing;
        nothing.tag(39, clip(1, 99));
        nothing.tag(39, clip(2, 1));
        nothing.tag(39, clip(3, 2));
        nothing.tag(26, place(0x06, 1, 3, 0, 0));
        nothing.tag(26, place(0x06, 2, 3, 0, 0));
        nothing.tag(1, Swf());
        QVERIFY(quick("clips of nothing", nothing));

        // So many items over so many frames that a narrow count of them would wrap round.
        Swf wide;
        for (int d = 1; d <= 65000; ++d)
            wide.tag(26, place(0x06, d, 99, 0, 0));
        for (int i = 0; i < 40000; ++i) {
            wide.tag(26, place(0x05, 1, 0, i, 0));
            wide.tag(1, Swf());
        }
        QVERIFY(quick("many items, many frames", wide));
        QVERIFY(movie.holds.size() < 100);

        // A shape tween with tens of thousands of fills, shown at a new point on every frame.
        Swf morph;
        morph.u16(1);
        morph.rect(100, 100);
        morph.rect(100, 100);
        morph.u32(0);
        morph.u8(0xff); morph.u16(60000);
        for (int i = 0; i < 60000; ++i) {
            morph.u8(0); morph.rgba(1, 2, 3); morph.rgba(4, 5, 6);
        }
        morph.u8(0);
        morph.u8(0); morph.u8(0); morph.u8(0); morph.u8(0);
        Swf tween;
        tween.tag(46, morph);
        tween.tag(26, place(0x16, 1, 1, 0, 0, 1));
        for (int i = 0; i < 20000; ++i) {
            tween.tag(26, place(0x15, 1, 0, 0, 0, i + 2));
            tween.tag(1, Swf());
        }
        QVERIFY(quick("tween with many fills", tween));

        // Tens of thousands of masks.
        Swf masks;
        masks.tag(32, testShape(1));
        for (int d = 1; d <= 30000; ++d)
            masks.tag(26, place(0x46, d, 99, 0, 0, 65000));
        for (int d = 30001; d <= 60000; ++d)
            masks.tag(26, place(0x06, d, 1, 0, 0));
        masks.tag(1, Swf());
        QVERIFY(quick("many masks", masks));

        // Thousands of long text boxes.
        const QByteArray words = QByteArray("a ").repeated(4000);
        const Swf box = textBox(2, 1, words.constData(), true);
        Swf boxes;
        boxes.tag(48, squareFont(1));
        for (int i = 0; i < 3000; ++i)
            boxes.tag(37, box);
        boxes.tag(1, Swf());
        QVERIFY(quick("many text boxes", boxes));

        // Big shared picture tables read again for thousands of tiny pictures.
        Swf tables;
        tables.add(QByteArray(8 * 1024 * 1024, 'x'));
        Swf shared;
        shared.tag(8, tables);
        Swf tiny;
        tiny.u16(1); tiny.u16(0);
        for (int i = 0; i < 20000; ++i)
            shared.tag(6, tiny);
        shared.tag(1, Swf());
        QVERIFY(quick("shared picture tables", shared));
    }

    void importedShapesCanBeEditedAndSaved()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("movie.swf");
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(testMovie(true));
        f.close();
        QVERIFY(window->openFile(path));
        QCOMPARE(doc->frameCount(), 2);
        QCOMPARE(doc->page, QSizeF(550, 400));
        QVERIFY(doc->isModified());
        shot("flash-import");

        window->selectTool(Tool::Eraser);
        canvas->settings.eraserSize = 20;
        drag(canvas, {{0, 40}, {30, 40}, {70, 40}});       // across the left edge of the red square
        QVERIFY(doc->strokes()[0].fill);
        QVERIFY(!doc->strokes()[0].path.contains(QPointF(30, 40)));
        QVERIFY(doc->strokes()[0].path.contains(QPointF(30, 100)));
        QVERIFY(!doc->strokes()[0].path.contains(QPointF(110, 110)));
        shot("flash-erased");

        const QString saved = dir.filePath("copy.drift");
        QString error;
        QVERIFY(doc->save(saved, &error));
        Document again;
        QVERIFY2(again.load(saved, &error), qPrintable(error));
        QCOMPARE(again.page, QSizeF(550, 400));
        QCOMPARE(again.background, QColor(10, 20, 30));
        QCOMPARE(again.fps(), 24);
        QVERIFY(again.strokes()[0].fill);
        QVERIFY(!again.strokes()[0].path.contains(QPointF(30, 40)));
        QVERIFY(again.strokes()[0].path.contains(QPointF(30, 100)));

        canvas->undo();
        QVERIFY(doc->strokes()[0].path.contains(QPointF(30, 40)));
        canvas->settings.eraseWhole = true;
        drag(canvas, {{0, 40}, {30, 40}});
        QCOMPARE(doc->strokes().size(), 1);                // only the line is left
        again.clear();
        QCOMPARE(again.page, QSizeF(800, 600));
    }

    // Gradients and pictures brought in from a movie are still there after saving and opening again.
    void importedFillsSurviveSaving()
    {
        Swf tags;
        tags.tag(20, dotPicture(1));
        tags.tag(32, squareShape(2, pictureFill(1, 2000)));
        tags.tag(32, squareShape(3, gradientFill(0x10)));
        tags.tag(26, place(0x06, 1, 2, 0, 0));
        tags.tag(26, place(0x06, 2, 3, 4400, 0));
        tags.tag(1, Swf());
        open(tags);
        QTemporaryDir dir;
        QString error;
        QVERIFY(doc->save(dir.filePath("fills.drift"), &error));
        Document again;
        QVERIFY2(again.load(dir.filePath("fills.drift"), &error), qPrintable(error));
        const Frame frame = again.flattened(0);
        QCOMPARE(frame.size(), 2);
        QCOMPARE(frame[0].brush.textureImage().pixelColor(1, 0), QColor(0, 255, 0));
        QCOMPARE(frame[0].brush.transform().m11(), 100.0);
        QVERIFY(frame[1].brush.gradient());
        QCOMPARE(frame[1].brush.gradient()->stops().size(), 2);
    }

    void lineStylesComeAcross()
    {
        Swf tags;
        tags.tag(83, styledLines(1));
        tags.tag(26, place(0x06, 1, 1, 0, 0));
        tags.tag(1, Swf());
        const SwfMovie movie = open(tags);
        QVERIFY2(movie.notes.isEmpty(), qPrintable(movie.notes.join(" | ")));
        const Frame frame = drawing(movie, 0);
        QCOMPARE(frame.size(), 2);
        QCOMPARE(frame[0].cap, Qt::FlatCap);
        QCOMPARE(frame[0].join, Qt::MiterJoin);
        QCOMPARE(frame[0].color, QColor(255, 0, 0));
        QCOMPARE(frame[0].width, 10.0);
        QCOMPARE(frame[1].cap, Qt::SquareCap);
        QCOMPARE(frame[1].join, Qt::BevelJoin);
        QVERIFY(frame[1].brush.gradient());
        // The square ends where it began, so its first corner is a sharp corner like the others.
        QVERIFY(pixelAt({16, 16}).red() > 200 && pixelAt({16, 16}).green() < 60);
        QVERIFY(pixelAt({10, 170}).red() > 180 && pixelAt({190, 170}).blue() > 180);
        shot("flash-lines");

        QTemporaryDir dir;
        QString error;
        QVERIFY(doc->save(dir.filePath("lines.drift"), &error));
        Document again;
        QVERIFY2(again.load(dir.filePath("lines.drift"), &error), qPrintable(error));
        QVERIFY(sameFrame(again.strokes(), doc->strokes()));

        // Picking the gradient line and choosing a line colour really changes its colour.
        window->selectTool(Tool::Select);
        click(canvas, {100, 170});
        canvas->setLineColor(QColor(0, 160, 0));
        QCOMPARE(doc->strokes()[1].brush.style(), Qt::NoBrush);
        QCOMPARE(doc->strokes()[1].color, QColor(0, 160, 0));
    }

    void effectsAndTintsComeAcross()
    {
        Swf tags;
        tags.tag(32, squareShape(1, solid(255, 0, 0), 1000));
        tags.tag(20, dotPicture(2));
        tags.tag(32, squareShape(3, pictureFill(2, 500), 1000));
        tags.tag(70, placeWith(0x01, 1, 1, 0, 0, shadowFilter()));
        tags.tag(70, placeWith(0x01, 2, 1, 0, 2000, swapFilter()));
        tags.tag(26, placeBlue(3, 3, 0, 4000));
        Swf multiply;
        multiply.u8(3);
        tags.tag(70, placeWith(0x02, 4, 1, 4000, 0, multiply));
        Swf erase;
        erase.u8(12);
        tags.tag(70, placeWith(0x02, 5, 1, 6000, 0, erase));
        tags.tag(1, Swf());
        const SwfMovie movie = open(tags);
        const Frame frame = drawing(movie, 0);
        QCOMPARE(frame.size(), 5);                          // shadow, square, swapped, picture, multiplied
        QCOMPARE(frame[0].color, QColor(0, 0, 0));
        QCOMPARE(frame[0].path.boundingRect(), QRectF(20, 0, 50, 50));
        QCOMPARE(frame[1].color, QColor(255, 0, 0));
        QCOMPARE(frame[2].color, QColor(0, 255, 0));
        const QImage tinted = frame[3].brush.textureImage();
        QCOMPARE(tinted.pixelColor(0, 0), QColor(0, 0, 255));
        QCOMPARE(tinted.pixelColor(1, 1), QColor(0, 0, 255));
        QVERIFY(movie.notes.join(' ').contains("see-through shapes"));
        QVERIFY(movie.notes.join(' ').contains("Blend modes"));
        QVERIFY(movie.notes.join(' ').contains("only erase"));
        QVERIFY(pixelAt({60, 25}).red() < 60);              // the shadow sticking out
        shot("flash-effects");
    }

    void movieClipsBecomeSymbols()
    {
        Swf tags;
        tags.tag(32, squareShape(1, solid(255, 0, 0), 1000));
        tags.tag(39, stillClip(2, 1));
        tags.tag(56, exportName(2, "Crate"));
        tags.tag(26, place(0x06, 1, 2, 0, 0));
        tags.tag(26, place(0x06, 2, 2, 2000, 0));
        tags.tag(26, placeBlue(3, 2, 4000, 0));             // a tinted copy has to be plain shapes
        tags.tag(1, Swf());
        tags.tag(26, place(0x05, 1, 0, 0, 2000));
        tags.tag(1, Swf());
        const SwfMovie movie = open(tags);
        QVERIFY2(movie.notes.isEmpty(), qPrintable(movie.notes.join(" | ")));
        QCOMPARE(doc->symbols().size(), 1);
        QCOMPARE(doc->symbols()[0].name, QString("Crate"));
        const Frame first = doc->flattened(0), second = doc->flattened(1);
        QCOMPARE(first.size(), 3);
        QVERIFY(first[0].isInstance() && first[1].isInstance() && !first[2].isInstance());
        QCOMPARE(first[1].path.boundingRect(), QRectF(100, 0, 50, 50));
        QCOMPARE(second[0].path.boundingRect(), QRectF(0, 100, 50, 50));
        QCOMPARE(first[2].color, QColor(0, 0, 255));
        QVERIFY(pixelAt({125, 25}).red() > 200);
        shot("flash-symbols");

        QTemporaryDir dir;
        QString error;
        QVERIFY(doc->save(dir.filePath("symbols.drift"), &error));
        Document again;
        QVERIFY2(again.load(dir.filePath("symbols.drift"), &error), qPrintable(error));
        QCOMPARE(again.symbols().size(), 1);
        QVERIFY(sameFrame(again.flattened(0), first));

        // An imported copy can be broken apart into shapes that can be edited.
        doc->setCurrent(0);
        doc->setCurrentLayer(0);          // the copy of clip 2 at depth 1 is the bottom layer
        QVERIFY(doc->breakApart(0));
        const Frame apart = doc->flattened(0);
        QCOMPARE(apart.size(), first.size());
        QVERIFY(!apart[0].isInstance() && apart[1].isInstance());
        QCOMPARE(apart[0].path.boundingRect(), first[0].path.boundingRect());
        QCOMPARE(apart[0].color, QColor(255, 0, 0));
    }

    void soundsComeAcross()
    {
        Swf tags;
        tags.tag(32, testShape(1));
        tags.tag(14, adpcmSound(2));
        tags.tag(56, exportName(2, "Ding"));
        tags.tag(26, place(0x06, 1, 1, 0, 0));
        tags.tag(1, Swf());
        tags.tag(15, startSound(2, 16384));
        tags.tag(1, Swf());
        Swf head;
        head.u8(0); head.u8(0x26); head.u16(100); head.u16(0);     // MP3 alongside the frames
        tags.tag(45, head);
        tags.tag(1, Swf());
        Swf block;
        block.u16(100); block.u16(0); block.add("\xff\xfb\x90\x64");
        tags.tag(19, block);
        tags.tag(1, Swf());
        tags.tag(19, block);
        tags.tag(1, Swf());
        const SwfMovie movie = open(tags);
        QVERIFY2(movie.notes.isEmpty(), qPrintable(movie.notes.join(" | ")));
        QCOMPARE(movie.holds, QVector<int>({1, 2, 2}));     // each sound starts on a frame of its own
        QCOMPARE(doc->sounds().size(), 2);
        const SoundClip ding = doc->sounds()[0];
        QCOMPARE(ding.name, QString("Ding"));
        QCOMPARE(ding.start, 1);
        QCOMPARE(ding.volume, 0.5);
        QVERIFY(ding.data.startsWith("RIFF"));
        QCOMPARE(ding.data.size(), 44 + 8);
        QVector<int> samples;
        for (int i = 44; i + 1 < ding.data.size(); i += 2)
            samples.append(qint16(uchar(ding.data[i]) | (uchar(ding.data[i + 1]) << 8)));
        QCOMPARE(samples, QVector<int>({1000, 1007, 1008, 1007}));
        QCOMPARE(doc->sounds()[1].start, 2);
        QCOMPARE(doc->sounds()[1].data, QByteArray("\xff\xfb\x90\x64\xff\xfb\x90\x64"));
    }

    void kerningAndMixedTextComeAcross()
    {
        Swf tags;
        tags.tag(48, kernedFont(1));
        tags.tag(37, htmlBox(2, 1, "<p align=\"left\"><font kerning=\"1\">AA</font></p>"
                                   "<p><font kerning=\"0\">AA</font><font color=\"#ff0000\" size=\"40\">A</font></p>"));
        tags.tag(26, place(0x06, 1, 2, 0, 0));
        tags.tag(1, Swf());
        const SwfMovie movie = open(tags);
        QVERIFY2(movie.notes.isEmpty(), qPrintable(movie.notes.join(" | ")));
        const Frame frame = drawing(movie, 0);
        QCOMPARE(frame.size(), 2);                          // the black letters and the red one
        QCOMPARE(frame[0].color, QColor(0, 0, 0));
        QCOMPARE(frame[1].color, QColor(255, 0, 0));
        const double unit = 20 / 1024.0, side = 1000 * unit;
        // Kerned on the first line, not on the second.
        QVERIFY(frame[0].path.contains(QPointF(2 + 1000 * unit + side - 0.5, 10)));
        QVERIFY(!frame[0].path.contains(QPointF(2 + 1100 * unit + side - 0.5, 10)));
        QVERIFY(qAbs(frame[0].path.boundingRect().right() - (2 + 1100 * unit + side)) < 0.01);
        // The bigger red letter follows on the same line and sits on the same baseline.
        const QRectF red = frame[1].path.boundingRect();
        QVERIFY(qAbs(red.left() - (2 + 2200 * unit)) < 0.01);
        QVERIFY(qAbs(red.width() - 2 * side) < 0.01);
        QVERIFY(qAbs(red.bottom() - frame[0].path.boundingRect().bottom()) < 0.01);
        shot("flash-mixed-text");
    }

    // Optional: point DRIFTLINE_SWF_DIR at a folder of real movies to try them all.
    void opensRealMovies()
    {
        const QString dir = qEnvironmentVariable("DRIFTLINE_SWF_DIR");
        if (dir.isEmpty())
            QSKIP("DRIFTLINE_SWF_DIR is not set");
        QDirIterator it(dir, {"*.swf"}, QDir::Files, QDirIterator::Subdirectories);
        int n = 0;
        while (it.hasNext()) {
            const QString path = it.next();
            QFile f(path);
            QVERIFY(f.open(QIODevice::ReadOnly));
            SwfMovie movie;
            QString error;
            QElapsedTimer timer;
            timer.start();
            if (!readSwf(f.readAll(), &movie, &error)) {
                qInfo() << ++n << QFileInfo(path).fileName() << "REFUSED:" << error;
                continue;
            }
            const qint64 took = timer.elapsed();
            int most = 0, best = 0, fills = 0, lines = 0, brushes = 0, stills = 0, ticks = 0;
            for (int i = 0; i < movie.holds.size(); ++i) {
                const Frame frame = drawing(movie, i);
                if (frame.size() > most)
                    most = frame.size(), best = i;
                for (const Stroke &s : frame) {
                    ++(s.fill ? fills : lines);
                    brushes += s.brush.style() != Qt::NoBrush;
                }
                ticks += movie.holds[i];
            }
            for (const Layer &layer : movie.layers)
                stills += layer.still;
            qInfo().noquote() << ++n << QFileInfo(path).fileName() << "frames" << movie.holds.size() << "ticks" << ticks
                              << "layers" << movie.layers.size() << "still" << stills << "fills" << fills << "lines"
                              << lines << "brushes" << brushes << "symbols" << movie.symbols.size() << "sounds" << movie.sounds.size() << "ms" << took << movie.notes.join(" | ");
            if (!shots.isEmpty() && most > 0) {
                doc->adopt(movie.layers, movie.holds, movie.page, movie.background, movie.fps, movie.symbols, movie.sounds);
                doc->setCurrent(best);
                canvas->fitPage();
                shot(QString("real-%1").arg(n));
            }
        }
    }
};

DRIFT_TEST(SwfTests)
#include "test_swf.moc"
