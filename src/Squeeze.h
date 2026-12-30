// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Squeeze — Richard Greenlaw's SQ compression (1981): run-length coding with
// $90 as the delimiter, then Huffman coding over the whole file. On the Apple
// II it is SQ3/USQ2 (Don Elton), BLU's compression inside Binary II files
// (the `.QQ` names), and ShrinkIt's thread format 1. POM2 only expands it.
//
// [B] The format's own definition is its public-domain reference code: "Portable
//     Public Domain SQ and USQ", comp.sources.unix, December 1984
//     (tuhs.org/Usenet/comp.sources.unix/1984-December/002540.html, read
//     2026-12-18). sqcom.h: RECOGNIZE $FF76, DLE $90, SPEOF 256, NUMVALS 257.
//     sq.c wrt_head: magic, then the "unsigned sum of original data", then the
//     original name NUL-terminated, then the node count and each interior
//     node as two 16-bit children, a leaf value v written -(v + 1).
//     usq.c: numnodes 0..256; an empty tree decodes as SPEOF; getuhuff takes
//     the bits of each byte LSB first and follows children[bit]; getcr
//     expands "value DLE count" to count copies of value in all, and "DLE 0"
//     to one DLE (for a count of 1, which sq.c never writes — it codes runs
//     of three and more — usq.c's `repct -= 2` gives two copies; POM2 gives
//     one, as CiderPress II's notes say). All words little-endian (getw16).
//     usq.c compares the checksum with `&&` where `&` was meant, so USQ never
//     checked it: a mismatch is reported here, not refused.
// [B] Apple II File Type Note $E0/$8002, thread_format $0001: "the same Huffman
//     used by ARC v5.x, SQ and USQ ... The first word of the thread data is the
//     number of nodes followed by the Huffman tree and the actual data": no
//     magic, checksum or name. [D] CiderPress II Squeeze-notes.md @ 3134148d agrees.
// Checked 2026-12-18 on a real BLU archive, CiderPress II TestData/bny/
// SAMPLE.BQY @ 3134148d (not committed: third-party): its two squeezed
// members expand to the bytes of the unsqueezed copies it also holds. The
// same two without their file header, which is the NuFX form, expand alike
// (2026-12-30). [F] No ShrinkIt archive with a squeezed thread has been found.

#ifndef POM2_SQUEEZE_H
#define POM2_SQUEEZE_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pom2::squeeze {

/// The magic number $FF76, stored $76 $FF.
bool hasHeader(const uint8_t* data, std::size_t size);

struct Result {
    std::vector<uint8_t> data;
    std::string storedName;     ///< the name the squeezer recorded (standalone only)
    bool checksumMatches = true;
};

/// A standalone squeezed file: magic, checksum, name, tree, data. False with
/// the reason when it is not one or is damaged; `maxBytes` bounds the output.
bool expandFile(const uint8_t* data, std::size_t size, Result& out, std::string& error,
                std::size_t maxBytes = std::size_t{64} << 20);

/// The headerless form (a NuFX thread): tree, then data. Stops once
/// `expected` bytes are out (SIZE_MAX: at the end symbol); an end symbol
/// before them, or a run past them, is refused.
bool expandBody(const uint8_t* data, std::size_t size, std::vector<uint8_t>& out, std::string& error,
                std::size_t maxBytes = std::size_t{64} << 20, std::size_t expected = SIZE_MAX);

} // namespace pom2::squeeze

#endif // POM2_SQUEEZE_H
