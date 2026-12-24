// Unpacks LZMA data as newer Flash movies ("ZWS") carry it, written from the published description of LZMA.
#pragma once
#include <QByteArray>

// data starts at the five property bytes (settings byte, then dictionary size). Stops at the stream's end
// marker or at maxOut bytes, whichever comes first. False when the data is damaged; out holds what was read.
bool swfLzma(const uchar *data, qsizetype size, qsizetype maxOut, QByteArray *out);
