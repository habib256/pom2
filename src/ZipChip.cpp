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

// ZipChip — see ZipChip.h. Line numbers cite MAME src/mame/apple/apple2e.cpp.

#include "ZipChip.h"

#include "ByteIO.h"

#include <algorithm>

namespace pom2 {
namespace {
constexpr uint32_t kSnapMagic   = 0x5049505Au;   // 'ZPIP'
constexpr uint16_t kSnapVersion = 1;
constexpr std::size_t kSnapBytes = 4 + 2 + 7 + 8;
} // namespace

// accel_temp_delay (:1547-1556). "C05B status bit toggles even when the
// accelerator is disabled" — the window opens whether or not we are fast.
void ZipChip::tempDelay(int ms, bool condition, uint64_t now)
{
    if (disableDelay_ || !condition) return;
    // RE-ARMED from now, as MAME's `m_acceltimer->adjust(from_msec(ms))`
    // does: the last event wins, so a 5 ms speaker click inside a 52 ms slot
    // window shortens it. POM2 kept the max — the comment above cited the very
    // line that re-arms. (No Zip documentation settles it; MAME is the
    // project's reference.)
    slowUntil_ = now + static_cast<uint64_t>(ms * stockHz_ / 1000.0);
}

// accel_update_speed (:1515-1525).
double ZipChip::cpuSpeedMultiplier(uint64_t now) const
{
    if (!fast_ || now < slowUntil_) return 1.0;
    return kFastHz / stockHz_;
}

// The span at 1x up to the slow window's end, at kFastHz past it. The window
// is the one in force now: one that ended inside the span and was re-armed
// before this call reads as slow throughout, the error on the safe side.
uint64_t ZipChip::stockCyclesBetween(uint64_t from, uint64_t to) const
{
    if (to <= from) return 0;
    if (!fast_) return to - from;
    const uint64_t slowEnd = std::clamp(slowUntil_, from, to);
    const double fastPart = static_cast<double>(to - slowEnd) * (stockHz_ / kFastHz);
    return (slowEnd - from) + static_cast<uint64_t>(fastPart);
}

// accel_reset (:1527-1545), from reset_w (:1438-1439).
void ZipChip::onReset(uint64_t /*now*/)
{
    unlocked_ = false;
    stage_ = 0;
    slotSpk_ = kResetSlotSpk;
    gameIo_ = kResetGameIo;
    disableDelay_ = false;
    fast_ = bootFast_;
    slowUntil_ = 0;
}

CpuSocketAccelerator::ReadResult
ZipChip::ioRead(uint8_t low, uint64_t now, uint8_t stateByte, uint64_t stockNow)
{
    ReadResult r;
    if ((low & 0xF0) == 0x30) {                       // speaker, :1914
        tempDelay(kShortDelayMs, (slotSpk_ & 1) != 0, now);
        return r;
    }
    // PTRIG. $C070 ONLY, not the $C071-$C07F mirrors Memory honours for
    // the paddle timers (bug hunt 2026-11-01 round 2, CPU-4):
    // [A] Measured on a Zip Chip-8 and a //c+ (T. Greene, D. Schmidt;
    //     ZIPTEST / ZIPSCAN), reported in MAME PR #15387 (arekkusu42,
    //     merged 2026-05-27): "ZipGS optional paddle delay on C020/70, Zip
    //     only on C070".
    // [B] Zip Technology, ZIP CHIP instruction manual, pp. 22 and 24 (PDF
    //     pp. 14-15; $C05B bit 5, $C05F bit 6): "accesses to $C070 cause a 5
    //     millisecond synchronous sequence" — $C070 is the only address named.
    // [D] MAME master b2a182f0b7 apple2e.cpp:2042-2046: accel_temp_delay on
    //     `case 0x70`, then a fall-through to 0x71-0x7f WITHOUT it. Tag
    //     mame0287 :2012-2025 took it on all sixteen; #15387 is the
    //     change, already in mame0289 (:2008-2011).
    if (low == 0x70) {
        tempDelay(kShortDelayMs, (gameIo_ & 0x40) != 0, now);
        return r;
    }
    if (low >= 0x90) {                                // slot n $C0nX, :2898
        tempDelay(kSlotDelayMs, ((slotSpk_ >> (low >> 4 & 7)) & 1) != 0, now);
        return r;
    }
    if (!unlocked_ || (low & 0xF8) != 0x58) return r;

    // :2242-2244 — the annunciator side effect is skipped when unlocked AND
    // fast; :2247-2279 — the register values.
    r.answer = true;
    r.skipMotherboard = fast_;
    switch (low) {
        case 0x58: r.value = 0xC0; break;     // "undocumented, not floating bus"
        case 0x59: r.value = 0x20; break;
        case 0x5A: case 0x5D: case 0x5F: r.value = 0x00; break;
        case 0x5B: {
            // PH0 / 1024 — the crystal's clock (MAME :2266 as_ticks at the
            // 1 MHz clock / 512), not the 6502's: at 4 MHz the CPU count ran
            // 3.9x fast and a loop timed against it measured 1 MHz.
            const uint8_t b7 = ((stockNow >> 9) & 1) ? 0x80 : 0x00;
            // [B] ZIP CHIP manual p. 22 (page image): bit 5 = the paddle
            // delay, $C05F bit 6. [D] MAME (:2266-2275) shows $C05F bit 7
            // here; the manual wins (ZipChip.h § divergences).
            const uint8_t b5 = (gameIo_ & 0x40) ? 0x20 : 0x00;   // paddle delay
            const uint8_t b4 = fast_ ? 0x00 : 0x10;              // Zip disabled
            const uint8_t b3 = now < slowUntil_ ? 0x08 : 0x00;   // delay active
            r.value = static_cast<uint8_t>(b7 | b5 | b4 | b3 | 0x03);
            break;
        }
        case 0x5C: r.value = slotSpk_; break;
        case 0x5E: r.value = stateByte; break;
        default: break;
    }
    return r;
}

void ZipChip::ioWrite(uint8_t low, uint8_t value, uint64_t now)
{
    // The unlock window: any write other than $5A to $C05A between the
    // first and the fourth cancels it (:2570-2590; see the header for what
    // POM2 can and cannot see).
    if (stage_ > 0 && !unlocked_) {
        if (low != 0x5A || value != 0x5A) {
            stage_ = 0;
        } else if (++stage_ == 4) {
            unlocked_ = true;
            stage_ = 0;
            return;
        } else {
            return;
        }
    }

    // Speaker and PTRIG: both delays live in do_io (:1914, :2041-2044), and
    // c000_w calls do_io for $C030 and for $C070-$C07F as c000_r does — so
    // a STA / STZ $C070 opens the paddle delay too. The note here used to
    // say the write side had none (bug hunt 2026-10-23).
    if ((low & 0xF0) == 0x30) { tempDelay(kShortDelayMs, (slotSpk_ & 1) != 0, now); return; }
    // $C070 only, as on the read side (CPU-4, see ioRead).
    if (low == 0x70) { tempDelay(kShortDelayMs, (gameIo_ & 0x40) != 0, now); return; }
    if (low >= 0x90) {                                // c080_w, :2934
        tempDelay(kSlotDelayMs, ((slotSpk_ >> (low >> 4 & 7)) & 1) != 0, now);
        return;
    }

    switch (low) {
        case 0x5A:                                    // :2562-2607
            if (value == 0x5A) {
                if (stage_ == 0 && !unlocked_) stage_ = 1;
            } else if (value == 0xA5) {
                unlocked_ = false;
                stage_ = 0;
            } else if (unlocked_) {
                fast_ = false;
            }
            break;
        case 0x5B: if (unlocked_) fast_ = true; break;          // :2609-2616
        case 0x5C: if (unlocked_) slotSpk_ = value; break;      // :2618-2624
        case 0x5E:                                              // :2626-2640
            if (unlocked_) {
                disableDelay_ = (value & 0x80) != 0;
                if (disableDelay_) slowUntil_ = 0;              // accel_stop_delay
            }
            break;
        case 0x5F: if (unlocked_) gameIo_ = value; break;       // :2642-2648
        default: break;
    }
}

// MAME save_item list (:1214-1223), with the timer as a deadline.
void ZipChip::appendSnapshotState(std::vector<uint8_t>& out) const
{
    byteio::putU32(out, kSnapMagic);
    byteio::putU16(out, kSnapVersion);
    out.push_back(unlocked_ ? 1 : 0);
    out.push_back(static_cast<uint8_t>(stage_));
    out.push_back(fast_ ? 1 : 0);
    out.push_back(disableDelay_ ? 1 : 0);
    out.push_back(slotSpk_);
    out.push_back(gameIo_);
    out.push_back(bootFast_ ? 1 : 0);
    byteio::putU64(out, slowUntil_);
}

bool ZipChip::validateSnapshotState(const uint8_t* data, std::size_t len) const
{
    if (!data || len < kSnapBytes) return false;
    byteio::Reader r(data, len);
    return r.u32() == kSnapMagic && r.u16() == kSnapVersion &&
           data[6] <= 1 && data[7] <= 3 && data[8] <= 1 && data[9] <= 1 && data[12] <= 1;
}

bool ZipChip::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    if (!validateSnapshotState(data, len)) return false;
    if (soldered_ && data[12] == 0) { onReset(0); return true; }   // setSoldered
    byteio::Reader r(data, len);
    (void)r.u32(); (void)r.u16();
    unlocked_     = r.u8() != 0;
    stage_        = r.u8() & 3;
    fast_         = r.u8() != 0;
    disableDelay_ = r.u8() != 0;
    slotSpk_      = r.u8();
    gameIo_       = r.u8();
    (void)r.u8();                 // bootFast_ is a host setting, not machine state
    slowUntil_    = r.u64();
    return true;
}

} // namespace pom2
