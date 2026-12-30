// POM2 Apple II Emulator
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "Logger.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace pom2 {

// [C] Apple Liron ROM $CDE3: low seven bits of each standard command's
// table entry. The controller checks this count only for calls to unit 0.
// [B] Apple's listing of the //c's version (Protocol Converter Code for A//c,
// 04-JUN-85, PAGE 45, p. 223, page image), parmctab $CF86: the same ten bytes.
inline constexpr std::array<uint8_t, 10> kLironParameterCounts{3, 3, 3, 1, 3, 1, 1, 1, 3, 3};

// The UniDisk 3.5's own table, not the Liron's: INIT takes 2 (the host's scan
// sends 2, [C] Liron ROM $CE06), READ $08 and WRITE $09 take 4.
// [C] UniDisk 3.5 drive ROM (unidisk.bin), table $E892, compared at
//     $E857-$E871: another count is $04 BADPCNT, before anything else the
//     drive looks at, and after the data packet of $02, $04 and $09.
// [B] Apple IIc Technical Reference Manual (Addison-Wesley, 1987) p. 132 (page
//     image): $04 BadPCnt among the drive's STATUS errors.
// [D] a2m2053_controller firmware/src/sp_dev.c @ 9eb1d0f7: the same ten values.
inline constexpr std::array<uint8_t, 10> kUniDiskParameterCounts{3, 3, 3, 1, 3, 2, 1, 1, 4, 4};

constexpr bool uniDiskCountOk(uint8_t cmd, uint8_t count)
{
    return cmd >= kUniDiskParameterCounts.size() || kUniDiskParameterCounts[cmd] == count;
}

// READ $08 and WRITE $09 on a UniDisk 3.5: a Macintosh block, always 524 bytes.
// [B] UniDisk 3.5 Technical Note #4 (Nov. 1988, text layer): four parameters,
//     "Always transfer 524 bytes".
// [C] Drive ROM $E96E / $E987, run: the 12 tag bytes first, then the 512; the
//     caller's byte count is overwritten ($E998), so a READ asked for 512
//     bytes still returns 524. The checks are those of READ and WRITE block.
inline constexpr std::size_t kUniDiskTagBytes  = 12;
inline constexpr std::size_t kUniDiskLongBlock = kUniDiskTagBytes + 512;

/// POM2's block images (.po, .2mg, a decoded capture) have no room for the 12
/// tags: a READ $08 answers them as zeros, and a WRITE $09 keeps the 512 data
/// bytes and LOSES the tags. The call still succeeds (POM2's policy: a refusal
/// would lose the data too); the loss is logged, once a run.
inline void noteUniDiskTagsDropped()
{
    static std::atomic<bool> said{false};
    if (!said.exchange(true))
        log().warn("SmartPort", "a program wrote sector tags (WRITE $09): the 512 data bytes "
                                "are kept, the 12 tag bytes are not, a block image has no "
                                "room for them");
}

} // namespace pom2
