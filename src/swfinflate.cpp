#include "swfinflate.h"

namespace {

// Hands out bits, lowest bit of each byte first. Running off the end gives zeros and sets bad.
struct Bits {
    const uchar *data;
    qsizetype size;
    qsizetype pos = 0;
    quint32 hold = 0;
    int count = 0;
    bool bad = false;

    quint32 get(int n)   // up to 16 bits
    {
        while (count < n) {
            if (pos >= size) {
                bad = true;
                return 0;
            }
            hold |= quint32(data[pos++]) << count;
            count += 8;
        }
        const quint32 v = hold & ((1u << n) - 1);
        hold >>= n;
        count -= n;
        return v;
    }
};

// A prefix code described only by the length of each symbol's code, as deflate stores them.
struct Code {
    quint16 count[16];      // how many symbols have each length
    quint16 symbol[288];    // symbols in order of length, then value

    bool build(const quint8 *lengths, int n)
    {
        for (quint16 &c : count)
            c = 0;
        for (int i = 0; i < n; ++i)
            ++count[lengths[i]];
        int left = 1;       // codes still free at this length; going negative means the lengths can't be a code
        for (int len = 1; len < 16; ++len) {
            left = left * 2 - count[len];
            if (left < 0)
                return false;
        }
        quint16 next[16];
        next[1] = 0;
        for (int len = 1; len < 15; ++len)
            next[len + 1] = quint16(next[len] + count[len]);
        for (int i = 0; i < n; ++i)
            if (lengths[i])
                symbol[next[lengths[i]]++] = quint16(i);
        return true;
    }

    // Reads one bit at a time until the bits so far are a whole code. -1 when they never become one.
    int decode(Bits &b) const
    {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; ++len) {
            code |= int(b.get(1));
            const int c = count[len];
            if (code - c < first)
                return symbol[index + (code - first)];
            index += c;
            first = (first + c) * 2;
            code *= 2;
        }
        return -1;
    }
};

const quint16 LengthBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const quint8 LengthExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const quint16 DistanceBase[30] = {1,   2,   3,   4,   5,    7,    9,    13,   17,   25,
                                  33,  49,  65,  97,  129,  193,  257,  385,  513,  769,
                                  1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
const quint8 DistanceExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                  6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
const quint8 LengthOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

// The two codes of a block that carries its own: lengths packed with a third, smaller code.
bool readCodes(Bits &b, Code *literals, Code *distances)
{
    const int nLiteral = int(b.get(5)) + 257, nDistance = int(b.get(5)) + 1, nOrder = int(b.get(4)) + 4;
    if (nLiteral > 286 || nDistance > 30)
        return false;
    quint8 orderLengths[19] = {};
    for (int i = 0; i < nOrder; ++i)
        orderLengths[LengthOrder[i]] = quint8(b.get(3));
    Code order;
    if (!order.build(orderLengths, 19))
        return false;
    quint8 lengths[320] = {};
    for (int n = 0; n < nLiteral + nDistance;) {
        const int sym = order.decode(b);
        if (sym < 0 || b.bad)
            return false;
        if (sym < 16) {
            lengths[n++] = quint8(sym);
            continue;
        }
        int repeat = 0;
        quint8 value = 0;
        if (sym == 16) {
            if (n == 0)
                return false;
            value = lengths[n - 1];
            repeat = 3 + int(b.get(2));
        } else if (sym == 17) {
            repeat = 3 + int(b.get(3));
        } else {
            repeat = 11 + int(b.get(7));
        }
        if (n + repeat > nLiteral + nDistance)
            return false;
        while (repeat-- > 0)
            lengths[n++] = value;
    }
    return literals->build(lengths, nLiteral) && distances->build(lengths + nLiteral, nDistance);
}

void fixedCodes(Code *literals, Code *distances)
{
    quint8 lengths[288];
    for (int i = 0; i < 288; ++i)
        lengths[i] = quint8(i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8);
    literals->build(lengths, 288);
    for (int i = 0; i < 30; ++i)
        lengths[i] = 5;
    distances->build(lengths, 30);
}

} // namespace

bool swfInflate(const uchar *data, qsizetype size, qsizetype maxOut, QByteArray *out)
{
    out->clear();
    if (size < 2 || (data[0] & 0x0f) != 8 || ((data[0] << 8) | data[1]) % 31 != 0 || (data[1] & 0x20))
        return false;
    Bits b{data + 2, size - 2};
    for (bool last = false; !last;) {
        last = b.get(1);
        const int type = int(b.get(2));
        if (b.bad || type == 3)
            return false;
        if (type == 0) {
            // Stored as it is, starting on a whole byte; whatever is left of the current byte is padding.
            b.hold = 0;
            b.count = 0;
            if (b.size - b.pos < 4)
                return false;
            const int length = b.data[b.pos] | (b.data[b.pos + 1] << 8);
            const int check = b.data[b.pos + 2] | (b.data[b.pos + 3] << 8);
            b.pos += 4;
            if ((length ^ check) != 0xffff || length > b.size - b.pos || length > maxOut - out->size())
                return false;
            out->append(reinterpret_cast<const char *>(b.data + b.pos), length);
            b.pos += length;
            continue;
        }
        Code literals, distances;
        if (type == 1)
            fixedCodes(&literals, &distances);
        else if (!readCodes(b, &literals, &distances))
            return false;
        for (;;) {
            const int sym = literals.decode(b);
            if (sym < 0 || sym > 285 || b.bad)
                return false;
            if (sym == 256)
                break;
            if (sym < 256) {
                if (out->size() >= maxOut)
                    return false;
                out->append(char(sym));
                continue;
            }
            // A repeat of something already unpacked: how long, and how far back.
            const int length = LengthBase[sym - 257] + int(b.get(LengthExtra[sym - 257]));
            const int slot = distances.decode(b);
            if (slot < 0 || slot > 29)
                return false;
            const qsizetype distance = DistanceBase[slot] + qsizetype(b.get(DistanceExtra[slot]));
            if (b.bad || distance > out->size() || length > maxOut - out->size())
                return false;
            const qsizetype from = out->size() - distance;
            for (int i = 0; i < length; ++i)
                out->append(out->at(from + i));
        }
    }
    return true;
}
