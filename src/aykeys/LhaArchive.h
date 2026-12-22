// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// LhaArchive — the one-member LHA archive a YM file comes in, unpacked.
// Portable: bytes in, bytes out, the standard library only.
//
// Why it exists. A YM file as distributed IS an LHA archive: "Almost all YM
// file spreaded around the web are packed ... with the freeware packer
// 'LHA' ... ST-Sound player only support LZH file with header 0" ([B]
// Leonard's YM format page, leonard.oxg.free.fr/ymformat.html), and Ay_Emul's
// help puts it flatly: "for AY Emulator any YM file is LHA archive (type 5)".
// Without this file the AY Keyboard refused nearly every YM in the wild.
//
// ─── Whose rules ─────────────────────────────────────────────────────────
//
// POM2's own code, written from the descriptions below; nothing copied.
//   [B] The headers: Haruyasu Yoshizaki's lhx.doc table "A. Header
//       Specifications" (levels 0, 1, 2), as LHa for UNIX reproduces it in
//       header.doc.md (github.com/jca02266/lha @ a1df017f), and the level-1
//       block layout Okumura's ar.c documents ("Structure of archive block").
//       Level 0/1: 1 header size H (bytes from offset 2), 1 checksum (sum of
//       those H bytes mod 256), 5 method, 4 packed size, 4 original size,
//       4 DOS time, 1 attribute, 1 level, 1 name length, name, 2 CRC-16;
//       level 1 then 1 OS id and 2 "next-header size", its extended headers
//       follow the base header and its packed size COUNTS them. Level 2:
//       2 total header size, 5 method, 4 packed, 4 original, 4 Unix time,
//       1 reserved, 1 level, 2 CRC-16, 1 OS id, 2 next-header size; the
//       extended headers lie inside the stated total. All little-endian.
//   [B] -lh5-: Haruhiko Okumura's ar002 (okumuralab.org/~okumura/compression/
//       ar002/: huf.c, decode.c, maketbl.c, io.c, ar.h — "You may copy,
//       distribute, and rewrite this program freely"), the coder LHA's
//       -lh4-/-lh5- methods are (ar.h: "DICBIT 13 /* 12(-lh4-) or
//       13(-lh5-) */"), read as the method's definition: an 8 KB window,
//       matches of 3-256 bytes, blocks each opening with a 16-bit symbol
//       count and three canonical Huffman tables — the "temp" table (19
//       symbols, 5-bit count, its lengths 3 bits or 7+ in unary, a 2-bit
//       skip after the third), the 510-symbol literal/length table (9-bit
//       count, its lengths coded by the temp table, symbols 0/1/2 = runs of
//       1 / 3-18 / 20-531 zero lengths), the 14-symbol position table
//       (4-bit count); a count of 0 means ONE symbol, read next, coded on
//       zero bits. Position symbol j > 0 is followed by j-1 bits: distance-1
//       = 2^(j-1) + those bits. A table whose lengths do not make a complete
//       prefix code is refused, as ar002's make_table does ("Bad table").
//       CRC-16: poly $A001 reflected, initial 0 (io.c CRCPOLY, ar.h INIT_CRC).
//   [D] lhasa v0.6.0 (Simon Howard, ISC, github.com/fragglet/lhasa @ v0.6.0 = 75ed8355,
//       lib/lh_new_decoder.c, lib/lha_file_header.c), read to settle three
//       details ar002 leaves open, and run on real files to check this one
//       (the comparison is in DEV.md § AY Keyboard):
//         * the history starts filled with SPACES (`memset(ringbuf, ' ',
//           ...)`) — ar002's static buffer would be zeros. A match reaching
//           before the first byte reads $20 here.
//           [D] LHa for UNIX a1df017f src/slide.c:312 and :414 pre-fill
//           the encoder's and the decoder's history with spaces too, and
//           :402-411 say a build that used zeros made archives "proper
//           LHA cannot extract": so Yoshizaki's LHA decodes against
//           spaces, and an encoder that reaches before the start exists.
//           [F] Whether Yoshizaki's own encoder emits such a match is still
//           unseen. Settled by: an archive whose data starts with spaces,
//           packed by LHA 2.x itself.
//         * a block count of 0 is followed by another block header;
//         * level 1: packed size minus each extended header's size.
//           [C] Unix LHa a1df017, src/header.c: its level-1 writer adds
//           the extension byte count at line 1707 and its reader subtracts it at 981.
//
// ─── What is refused, by name ────────────────────────────────────────────
//
// Any method but -lh5- and -lh0- (stored) — the message names the one found;
// a header checksum (level 0/1) that does not add up; a table that is not a
// prefix code; a stream that ends before the original size is produced; a
// CRC-16 that does not match (so a wrong decode never plays as garbage); a
// second member; an original size over the cap. Every read is bounds-
// checked, every loop is bounded by the input's bits or the output's size.
//
// The cap, `kMaxOriginalBytes` = 8 MiB: a YM6 frame is 16 bytes at 50 Hz,
// so 8 MiB is 2 h 54 min of registers — longer than any tune — with room for
// a YM's digidrum samples (a few KB each). The window's own file cap is
// 32 MB; a tune that unpacks past 8 MiB is not a tune.
// Not checked: the level-2 header CRC (extended header $00). The member's
// CRC-16 still guards the data.

#ifndef AYKEYS_LHA_ARCHIVE_H
#define AYKEYS_LHA_ARCHIVE_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace aykeys::lha {

inline constexpr std::size_t kMaxOriginalBytes = 8u * 1024u * 1024u;

/// The member an archive holds, as its header describes it.
struct Member {
    std::string method;            // "-lh5-", "-lh0-", ... as found
    int         level = 0;         // header level 0, 1 or 2
    std::string name;              // levels 0/1 only (level 2 keeps it in an extended header)
    uint32_t    packedSize = 0;    // the compressed data, extended headers excluded
    uint32_t    originalSize = 0;
    uint16_t    crc = 0;           // CRC-16 of the original data
    std::size_t dataOffset = 0;    // where the compressed data starts
};

/// True when the bytes start like an LHA header ("-l??-" at offset 2): how
/// a loader decides to try `unpack`. Does not validate anything else.
bool looksLikeArchive(const uint8_t* data, std::size_t size);

/// Parse the first member's header. False, with `error`, when it is
/// truncated or corrupt (the checksum included).
bool readHeader(const uint8_t* data, std::size_t size, Member& member, std::string& error);

/// Unpack a ONE-member archive into `out`: -lh5- or -lh0-, CRC-checked, at
/// most `maxOriginal` bytes. False, with a one-line `error` that names the
/// method when that is the reason, otherwise. `member` is filled as far as
/// the header was read.
bool unpack(const uint8_t* data, std::size_t size, std::vector<uint8_t>& out, Member& member,
            std::string& error, std::size_t maxOriginal = kMaxOriginalBytes);

/// Decode an -lh5- stream of `packedSize` bytes into exactly `originalSize`
/// bytes (no CRC check: `unpack` does it). False, with `error`, on a corrupt
/// table or a stream that runs out first.
bool decodeLh5(const uint8_t* packed, std::size_t packedSize, std::size_t originalSize,
               std::vector<uint8_t>& out, std::string& error);

/// CRC-16 as LHA computes it (poly $A001 reflected, initial 0), continued
/// from `crc`.
uint16_t crc16(const uint8_t* data, std::size_t size, uint16_t crc = 0);

}  // namespace aykeys::lha

#endif  // AYKEYS_LHA_ARCHIVE_H
