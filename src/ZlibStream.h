// POM2 — GPL-3.0-or-later
//
// ZlibStream — a zlib stream (RFC 1950 around RFC 1951 DEFLATE), written and
// read by POM2's own code, for the session container (SessionArchive.cpp).
//
// Why its own: the core library (pom2_core — the SDK, the libretro core, the
// headless tools, the browser build) must read and write sessions, and the
// only DEFLATE code in the tree was image I/O (stb_image_write's compressor
// in PrinterRender.cpp, stb_image's inflater in ZipMember.cpp, which the core
// does not link). A file format should not hang on an image library's
// internals, so this is the smallest complete pair: an LZ77 matcher with
// dynamic Huffman blocks, and an inflater after Mark Adler's `puff.c` (zlib
// contrib, the reference decoder) — every check puff makes, plus an output
// bound and the declared window: a distance past the window CINFO states is
// refused (RFC 1950 § 2.2), which puff does not check and zlib checks only
// when built with INFLATE_STRICT (both at zlib v1.3.1).
//
// DETERMINISTIC: the same input gives the same bytes on every platform and
// compiler. There is no randomness, no hashing seeded by anything but the
// data, no floating point, no dependence on pointer values or allocation; ties
// in the Huffman build break on the symbol number. The parameters below are
// part of the output and are pinned — changing one changes every session's
// bytes (readers do not care: any valid zlib stream reads back).
//
// The streams are standard: `python3 -c "import zlib; zlib.decompress(…)"`
// reads them, and the inflater reads any conforming zlib stream with no
// preset dictionary (one whose distances stay inside the window its header
// declares).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pom2::zlibstream {

/// Adler-32 of `data` (RFC 1950 § 9), the zlib trailer.
uint32_t adler32(const uint8_t* data, std::size_t size, uint32_t start = 1);

/// `data` as one zlib stream (header 78 9C, DEFLATE blocks — dynamic Huffman,
/// or stored where that is smaller — and the Adler-32 trailer). Inputs up to
/// 1 GiB; a larger one is refused (`false`, `out` untouched).
bool compress(const uint8_t* data, std::size_t size, std::vector<uint8_t>& out);

/// Inflates the zlib stream `stream` into `out`, which must come out at
/// EXACTLY `expectedSize` bytes. Refused (`false` + `error`, `out` cleared)
/// on: a bad header, a preset dictionary, an invalid block type or code
/// (over-subscribed, or incomplete beyond the single-code case puff allows),
/// a distance before the start of the output, a distance beyond the window
/// the header declares (CINFO), a stored block whose length
/// check fails, output past `expectedSize` (checked BEFORE it is written: the
/// bound is the allocation), a stream that ends early, an Adler-32 mismatch,
/// fewer bytes than stated, or any byte after the trailer.
bool decompress(const uint8_t* stream, std::size_t size, std::size_t expectedSize,
                std::vector<uint8_t>& out, std::string& error);

}  // namespace pom2::zlibstream
