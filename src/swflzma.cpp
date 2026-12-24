#include "swflzma.h"

#include <QVector>
#include <algorithm>
#include <cstddef>

namespace {

using Prob = quint16;       // how likely the next bit is a 0, out of 2048
constexpr Prob Even = 1024;

// The arithmetic decoder at the heart of LZMA: bits come out of one long number, guided by probabilities
// that adapt as they are used. Running off the end gives zeros and sets bad.
struct RangeReader {
    const uchar *data;
    qsizetype size;
    qsizetype pos = 0;
    quint32 range = 0xffffffffu;
    quint32 code = 0;
    bool bad = false;

    quint8 next()
    {
        if (pos >= size) {
            bad = true;
            return 0;
        }
        return data[pos++];
    }
    void start()
    {
        if (next() != 0)
            bad = true;
        for (int i = 0; i < 4; ++i)
            code = (code << 8) | next();
    }
    void refill()
    {
        if (range < (1u << 24)) {
            range <<= 8;
            code = (code << 8) | next();
        }
    }
    int bit(Prob &p)
    {
        const quint32 bound = (range >> 11) * p;
        int b = 0;
        if (code < bound) {
            range = bound;
            p = Prob(p + ((2048 - p) >> 5));
        } else {
            range -= bound;
            code -= bound;
            p = Prob(p - (p >> 5));
            b = 1;
        }
        refill();
        return b;
    }
    quint32 plainBits(int n)    // bits with no probability attached
    {
        quint32 v = 0;
        for (int i = 0; i < n; ++i) {
            range >>= 1;
            const quint32 b = code >= range;
            if (b)
                code -= range;
            v = (v << 1) | b;
            refill();
        }
        return v;
    }
    // A number of n bits read through a tree of probabilities, top bit first.
    int tree(Prob *probs, int n)
    {
        int m = 1;
        for (int i = 0; i < n; ++i)
            m = (m << 1) | bit(probs[m]);
        return m - (1 << n);
    }
    // The same, lowest bit first.
    quint32 reverseTree(Prob *probs, int n)
    {
        quint32 v = 0;
        for (int i = 0, m = 1; i < n; ++i) {
            const int b = bit(probs[m]);
            m = (m << 1) | b;
            v |= quint32(b) << i;
        }
        return v;
    }
};

// How long a repeat is: 2 to 273 bytes, short lengths cheapest.
struct LengthReader {
    Prob choice = Even, choice2 = Even;
    Prob low[16][8], mid[16][8], high[256];

    LengthReader()
    {
        for (auto &row : low)
            std::fill(std::begin(row), std::end(row), Even);
        for (auto &row : mid)
            std::fill(std::begin(row), std::end(row), Even);
        std::fill(std::begin(high), std::end(high), Even);
    }
    int read(RangeReader &r, int posState)
    {
        if (!r.bit(choice))
            return 2 + r.tree(low[posState], 3);
        if (!r.bit(choice2))
            return 10 + r.tree(mid[posState], 3);
        return 18 + r.tree(high, 8);
    }
};

template <typename T, std::size_t N> void even(T (&probs)[N])
{
    std::fill(std::begin(probs), std::end(probs), Even);
}

} // namespace

bool swfLzma(const uchar *data, qsizetype size, qsizetype maxOut, QByteArray *out)
{
    out->clear();
    if (size < 5 || data[0] >= 9 * 5 * 5)
        return false;
    // The settings byte packs three small numbers: how much of the previous byte and of the position
    // shape a literal's probabilities (lc, lp), and how much of the position shapes everything else (pb).
    const int lc = data[0] % 9, lp = (data[0] / 9) % 5, pb = data[0] / 45;
    RangeReader r{data + 5, size - 5};
    r.start();

    QVector<Prob> literals((0x300 << (lc + lp)), Even);
    Prob isMatch[12][16], isRep[12], isRep0[12], isRep1[12], isRep2[12], isRep0Long[12][16];
    Prob slotProbs[4][64], nearDistances[115], lowDistanceBits[16];
    for (auto &row : isMatch)
        even(row);
    for (auto &row : isRep0Long)
        even(row);
    for (auto &row : slotProbs)
        even(row);
    even(isRep);
    even(isRep0);
    even(isRep1);
    even(isRep2);
    even(nearDistances);
    even(lowDistanceBits);
    LengthReader matchLength, repeatLength;

    // state remembers what the last few things were (literals, matches, repeats); rep0..rep3 are the four
    // most recent distances, each one less than the real distance.
    int state = 0;
    quint32 rep0 = 0, rep1 = 0, rep2 = 0, rep3 = 0;
    while (out->size() < maxOut && !r.bad) {
        const qsizetype at = out->size();
        const int posState = int(at & ((1 << pb) - 1));
        if (!r.bit(isMatch[state][posState])) {
            // One byte, spelled out bit by bit.
            const int before = at ? uchar(out->at(at - 1)) : 0;
            Prob *probs = literals.data() + 0x300 * (((int(at) & ((1 << lp) - 1)) << lc) + (before >> (8 - lc)));
            int symbol = 1;
            if (state >= 7) {
                // Straight after a match the byte at the same distance is a strong hint, until it is wrong.
                int hint = uchar(out->at(at - rep0 - 1));
                while (symbol < 0x100) {
                    const int hintBit = (hint >> 7) & 1;
                    hint <<= 1;
                    const int b = r.bit(probs[((1 + hintBit) << 8) + symbol]);
                    symbol = (symbol << 1) | b;
                    if (b != hintBit)
                        break;
                }
            }
            while (symbol < 0x100)
                symbol = (symbol << 1) | r.bit(probs[symbol]);
            out->append(char(symbol));
            state = state < 4 ? 0 : state < 10 ? state - 3 : state - 6;
            continue;
        }

        int length = 0;
        if (r.bit(isRep[state])) {
            // A repeat at one of the four remembered distances.
            if (at == 0)
                return false;
            if (!r.bit(isRep0[state])) {
                if (!r.bit(isRep0Long[state][posState])) {
                    if (rep0 >= quint32(at))
                        return false;
                    out->append(out->at(at - rep0 - 1));     // a single byte from the latest distance
                    state = state < 7 ? 9 : 11;
                    continue;
                }
            } else {
                quint32 distance = rep1;
                if (r.bit(isRep1[state])) {
                    if (!r.bit(isRep2[state])) {
                        distance = rep2;
                    } else {
                        distance = rep3;
                        rep3 = rep2;
                    }
                    rep2 = rep1;
                }
                rep1 = rep0;
                rep0 = distance;
            }
            length = repeatLength.read(r, posState);
            state = state < 7 ? 8 : 11;
        } else {
            // A repeat at a new distance: a slot says roughly how far, extra bits say exactly.
            rep3 = rep2;
            rep2 = rep1;
            rep1 = rep0;
            length = matchLength.read(r, posState);
            state = state < 7 ? 7 : 10;
            const int slot = r.tree(slotProbs[std::min(length - 2, 3)], 6);
            if (slot < 4) {
                rep0 = quint32(slot);
            } else {
                const int extra = (slot >> 1) - 1;
                rep0 = quint32(2 | (slot & 1)) << extra;
                if (slot < 14) {
                    rep0 += r.reverseTree(nearDistances + rep0 - slot, extra);
                } else {
                    rep0 += r.plainBits(extra - 4) << 4;
                    rep0 += r.reverseTree(lowDistanceBits, 4);
                }
            }
            if (rep0 == 0xffffffffu)
                return !r.bad;      // the end marker
        }
        if (r.bad || rep0 >= quint32(at))
            return false;
        const qsizetype from = at - rep0 - 1;
        const qsizetype count = std::min<qsizetype>(length, maxOut - at);
        for (qsizetype i = 0; i < count; ++i)
            out->append(out->at(from + i));
    }
    return !r.bad;
}
