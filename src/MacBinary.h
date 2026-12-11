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

// MacBinary — the 128-byte header legacy Mac downloads wrap a disk image in.
// One predicate for the two loaders that unwrap it: DiskImage (5.25") and
// Disk35Image (3.5", since 2026-11-07 — bug hunt 2026-11-01 round 4: only
// the 5.25" loader stripped it, and a wrapped 800K image was refused).
//
// [B] MacBinary II standard (files.stairways.com/other/
// macbinaryii-standard-info.txt, read as plain text by the bug hunt of
// 2026-12-09): byte 0 = 0, byte 1 the name length 1..63, bytes 74 and 82
// = 0; bytes 122/123 are 0 in MacBinary I, and in MacBinary II the
// uploader's version (129 and up; MacBinary III writes 130) and the minimum
// version needed (129). Only the declared name bytes are significant.
// Byte 65 starts the Finder type immediately after a 63-byte name.
// [D] AppleWin DiskImageHelper.cpp:1419-1436 @ d3c98bae accepts MacBinary
// II only (122/123 == $81, name length < 120); this predicate said it
// required 122-123 == 0, citing it, and refused every MacBinary II header.
// All of it fits inside an ordinary image's first sector, and ordinary
// images DO hit it by chance: a caller strips only when that turns an
// unrecognised length into a recognised one.

#ifndef POM2_MAC_BINARY_H
#define POM2_MAC_BINARY_H

#include <cstddef>
#include <cstdint>

namespace pom2::macbinary {

constexpr std::size_t kHeaderBytes = 128;

inline bool looksLike(const std::uint8_t* p, std::size_t n)
{
    if (n < kHeaderBytes || p[0] != 0x00) return false;
    const std::uint8_t nameLen = p[1];
    if (nameLen == 0 || nameLen >= 64) return false;
    if (p[74] != 0x00 || p[82] != 0x00) return false;
    return (p[122] == 0x00 && p[123] == 0x00) ||          // MacBinary I
           (p[122] >= 0x81 && p[123] == 0x81);            // MacBinary II / III
}

// [B] MacBinary II, offset 120: the optional secondary header occupies
// whole 128-byte blocks before the data fork. Version I has no such field.
inline std::size_t dataForkOffset(const std::uint8_t* p, std::size_t n)
{
    if (!looksLike(p, n)) return 0;
    const std::size_t secondary = p[122] >= 0x81 ? (p[120] << 8) | p[121] : 0;
    const std::size_t offset = kHeaderBytes + ((secondary + 127) / 128) * 128;
    return offset <= n ? offset : 0;
}

/// The header's data-fork length (big-endian u32 at bytes 83-86). The spec
/// pads the fork to a multiple of 128 and a resource fork may follow, so
/// "everything after the header" is not the image. 0 = absent or implausible.
inline std::size_t dataForkLength(const std::uint8_t* p, std::size_t n)
{
    const auto offset = dataForkOffset(p, n);
    if (!offset) return 0;
    const std::size_t len = (std::size_t(p[83]) << 24) | (std::size_t(p[84]) << 16) |
                            (std::size_t(p[85]) << 8)  |  std::size_t(p[86]);
    return len > 0 && len <= n - offset ? len : 0;
}

}  // namespace pom2::macbinary

#endif  // POM2_MAC_BINARY_H
