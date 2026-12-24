// Unpacks zlib ("deflate") data, written from the published format (RFC 1950 and 1951).
// Unlike qUncompress it never produces more than the caller allows, so a hostile file can't fill memory.
#pragma once
#include <QByteArray>

// False when the data is damaged or would unpack to more than maxOut bytes; out holds what was read until then.
bool swfInflate(const uchar *data, qsizetype size, qsizetype maxOut, QByteArray *out);
