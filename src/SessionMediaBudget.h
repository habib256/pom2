// POM2 — GPL-3.0-or-later
// SessionMediaBudget — what a session's sparse block record will expand to,
// read from its header BEFORE the loader allocates it.
//
// A session caps the media its records expand to at 128 MiB across the
// machine (docs/session-format.md § Limits). Block512Backing::loadSessionMedia
// allocates `blocks × 512` bytes — up to 32 MiB — from a record whose sparse
// form may be 14 bytes long, so a budget counted AFTER the load let a crafted
// file allocate one more 32 MiB image past the cap before it was refused
// (bug hunt 2026-12-22, round 3). The record's layout is the writer's
// (Block512Backing_Session.cpp): "BMS" 1, u8 flags, u8 loaded, u32 blocks,
// u32 records, then the records.
#pragma once
#include <cstdint>
#include <vector>

namespace pom2 {

/// The bytes the block record `media` expands to once loaded; 0 when it is
/// not one (an empty bay — and a malformed record, which its loader refuses).
/// 64-bit: a crafted count times 512 does not wrap on a 32-bit build.
inline uint64_t sessionBlockMediaBytes(const std::vector<uint8_t>& media)
{
    if (media.size() < 10 || media[0] != 'B' || media[1] != 'M' || media[2] != 'S' || media[3] != 1)
        return 0;
    const uint32_t blocks = uint32_t(media[6]) | uint32_t(media[7]) << 8 |
                            uint32_t(media[8]) << 16 | uint32_t(media[9]) << 24;
    return uint64_t(blocks) * 512u;
}

}  // namespace pom2
