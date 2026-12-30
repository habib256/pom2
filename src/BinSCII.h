// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// BinSCII — David Whitney's text encoding of ProDOS files (1989), the way
// Apple II files crossed Usenet and e-mail: `.bsc`, and `.bsq` when the file
// inside is a ShrinkIt archive. A file is cut into segments of 12 288 bytes,
// each a text block of its own that carries its file's name, attributes,
// offset and CRCs, so the segments may come in any order and in several
// posts. POM2 reads it to list and preview what it holds; it never writes one.
//
// [B] David C. Whitney, BinSCII's author, comp.sys.apple, 25-26 February 1989
//     (groups.google.com/g/comp.sys.apple/c/BT_GGUlL8o4): the marker, the
//     alphabet line, the name's length letter and 15-character field, the order
//     of the header fields, the MLI layout of the file info, segments of at
//     most 12K, 64-character lines, three bytes in four characters, zero
//     padding, XMODEM CRC seeded with 0, the name outside the CRC. The rest:
// [D] CiderPress II DiskArc/Misc/BinSCII-notes.md and BinSCII.cs @ 3134148d
//     (Apache-2.0), also from Neil Parker's "binscii.5" (not read here):
//     - a segment starts at a line "FiLeStArTfIlEsTaRt", then the 64-symbol
//       dictionary, then a line of 52 characters: the name length + $40,
//       the name padded to 15 with blanks, 36 characters that decode to 27
//       bytes — file length (3), segment offset (3), access, file type, aux
//       type (2), storage type, blocks (2), creation and modification
//       stamps (4 + 4), segment length (3), CRC-16/XMODEM of the 24 bytes
//       before it (2), one byte reserved; all little-endian;
//     - then ceil(length / 48) lines of 64 characters, each 48 bytes, the
//       last padded with zeros; then 4 characters: the XMODEM CRC of the
//       decoded lines (padding included), low byte first, and a zero;
//     - four symbols v0..v3 are the bytes (v3 << 2 | v2 >> 4),
//       (v2 << 4 | v1 >> 2), (v1 << 6 | v0);
//     - lines may end CR, LF or CR LF and some carry blanks around them;
//       BinSCII.cs trims them, so does POM2.
//     BinSCII.cs refuses a bad header CRC and only reports a bad data CRC;
//     POM2 does the same. A segment's offset is a multiple of 12 288 and its
//     length 1..12 288.
// The text may come from an Apple II file, with its high bits set: they are
// cleared before reading.

#ifndef POM2_BINSCII_H
#define POM2_BINSCII_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pom2::binscii {

struct File {
    std::string name;
    uint8_t  access = 0;
    uint8_t  fileType = 0;
    uint16_t auxType = 0;
    uint8_t  storageType = 0;
    uint32_t length = 0;
    unsigned segments = 0;       ///< how many the file needs
    unsigned present = 0;        ///< how many the text holds
    bool dataCrcMatches = true;  ///< every segment's data CRC
    std::vector<uint8_t> data;   ///< the whole file, only when every segment is present
};

/// A segment signature at the start of a line, in the first 64 KiB.
bool looksLikeBinSCII(const std::vector<uint8_t>& text);

/// Every file the text holds segments of, in the order they first appear.
/// False with the reason on a damaged segment (header CRC, a symbol outside
/// the dictionary, a line cut short) or on a text of more than 65 536
/// files, the most a catalog lists. A file missing segments is listed
/// with `present < segments` and no data.
bool decode(const std::vector<uint8_t>& text, std::vector<File>& out, std::string& error,
            std::size_t maxBytes = std::size_t{64} << 20);

/// CRC-16/XMODEM (polynomial $1021, seed given), the CRC BinSCII uses.
uint16_t crc16(uint16_t seed, const uint8_t* data, std::size_t size);

} // namespace pom2::binscii

#endif // POM2_BINSCII_H
