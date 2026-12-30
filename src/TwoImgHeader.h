// POM2 — GPL-3.0-or-later
#ifndef POM2_TWO_IMG_HEADER_H
#define POM2_TWO_IMG_HEADER_H

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace pom2 {

/// The payload length a 2IMG header declares (bytes 28-31, little-endian).
/// Sweet-16 writes its images (creator 'WOOF') with 0 there; [D] CiderPress
/// repairs any non-nibble one to block count × 512 (`diskimg/TwoImg.cpp:381-387` @ b42cc8efe9: "fix
/// broken 'WOOF' images from Sweet-16"), and so does every loader here —
/// refusing them left a whole emulator's output unmountable. `hdr` holds at
/// least 32 bytes.
inline uint32_t twoImgDataLength(const uint8_t* hdr)
{
    auto rd32 = [hdr](int o) {
        return static_cast<uint32_t>(hdr[o]) | (static_cast<uint32_t>(hdr[o + 1]) << 8) |
               (static_cast<uint32_t>(hdr[o + 2]) << 16) | (static_cast<uint32_t>(hdr[o + 3]) << 24);
    };
    const uint32_t len = rd32(28);
    if (len == 0 && std::memcmp(hdr + 4, "WOOF", 4) == 0 && rd32(12) != 2 &&
        rd32(20) <= 0xFFFFFFFFu / 512u)   // blocks × 512 stays in 32 bits
        return rd32(20) * 512u;
    return len;
}

// ── POM2's own creator chunk ────────────────────────────────────────────────
//
// [B] 2MG (2IMG) format, GS WorldView (Summer 2003): "Creator" (bytes 4-7)
// "refers to application creating the image"; the optional Creator-specific
// data chunk comes after the data and the Comment (offset at $28, length at
// $2C). A 2IMG POM2 itself writes says "POM2" there, and its chunk is
// "DC42" + DiskCopy's diskFormat byte + its formatByte: written when a
// DiskCopy 4.2 image is converted (ExchangeMedia.cpp), so the 3.5" drive
// still knows the disk was formatted 4:1 by an Apple II (sony35::formatFor).
// Another creator's chunk is never read as POM2's.
constexpr char kTwoImgPom2Creator[4] = {'P', 'O', 'M', '2'};
constexpr std::size_t kTwoImgPom2ChunkBytes = 6;

/// The DiskCopy formatByte a POM2-created 2IMG carries, -1 when none.
/// `header` is the file from byte 0 to the data (at least 48 bytes);
/// `trailer` the file after the data, which begins at `dataEnd`.
inline int twoImgDiskCopyFormatByte(const uint8_t* header, std::size_t headerLen,
                                    const uint8_t* trailer, std::size_t trailerLen,
                                    uint64_t dataEnd)
{
    if (!header || headerLen < 48 || std::memcmp(header + 4, kTwoImgPom2Creator, 4) != 0) return -1;
    auto rd32 = [header](int o) {
        return static_cast<uint32_t>(header[o]) | (static_cast<uint32_t>(header[o + 1]) << 8) |
               (static_cast<uint32_t>(header[o + 2]) << 16) | (static_cast<uint32_t>(header[o + 3]) << 24);
    };
    const uint64_t off = rd32(40), len = rd32(44);
    if (len < kTwoImgPom2ChunkBytes || off < dataEnd || off - dataEnd + kTwoImgPom2ChunkBytes > trailerLen)
        return -1;
    const uint8_t* chunk = trailer + (off - dataEnd);
    return std::memcmp(chunk, "DC42", 4) == 0 ? chunk[5] : -1;
}

} // namespace pom2

#endif // POM2_TWO_IMG_HEADER_H
