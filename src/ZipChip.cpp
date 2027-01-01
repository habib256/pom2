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

// ZipChip — see ZipChip.h. Bare line numbers cite MAME src/mame/apple/apple2e.cpp
// at tag mame0289 ([D]); a cite at another revision names it.

#include "ZipChip.h"

#include "ByteIO.h"

#include <algorithm>

namespace pom2 {
namespace {
constexpr uint32_t kSnapMagic   = 0x5049505Au;   // 'ZPIP'
// Version 2 appends the $C05D byte. A version 1 blob (saved before the
// register existed here) still loads, at $C05D = $00: the 4 MHz it ran at.
// The writer keeps version 1 while $C05D holds its reset value, so a state
// that never set a speed stays readable by 1.3.3 and older (they require
// version 1): every //c Plus session, and every ][ / ][+ / //e one with a Zip.
// Version 3 appends cachedPc_, written only when one is known, likewise.
constexpr uint16_t kSnapVersion = 3;
constexpr std::size_t kSnapBytesV1 = 4 + 2 + 7 + 8;
constexpr std::size_t kSnapBytesV2 = kSnapBytesV1 + 1;
constexpr std::size_t kSnapBytes   = kSnapBytesV2 + 32 * 2;

std::size_t snapBytesFor(uint16_t version)
{
    return version == 1 ? kSnapBytesV1 : version == 2 ? kSnapBytesV2
         : version == kSnapVersion ? kSnapBytes : 0;
}
} // namespace

// ZipChip.h § Speed register: 4 MHz / D x F, from Table 2 p. 19's bits; the
// highest of bits 5-2 wins (Table 3 p. 23).
double ZipChip::speedHzFor(uint8_t c05d)
{
    static constexpr double kDivider[4] = {1.0, 2.0, 4.0, 3.0};   // bits 7-6
    double f = 1.0;
    if      (c05d & 0x20) f = 5.0 / 6.0;   // Clk5/6
    else if (c05d & 0x10) f = 4.0 / 5.0;   // Clk4/5
    else if (c05d & 0x08) f = 3.0 / 4.0;   // Clk3/4
    else if (c05d & 0x04) f = 2.0 / 3.0;   // Clk2/3
    return kFastHz / kDivider[c05d >> 6] * f;
}

// accel_temp_delay (:1513-1521). "C05B status bit toggles even when the
// accelerator is disabled" — the window opens whether or not we are fast.
void ZipChip::tempDelay(int ms, bool condition, uint64_t now)
{
    if (disableDelay_ || !condition) return;
    // The later end wins: a 5 ms speaker click inside a 52 ms slot window
    // does not shorten it. Not measured on either part.
    // [B] //c Plus: Apple IIc Technical Reference, 2nd ed., p. 330 (page
    //     image), no return to 4 MHz until "approximately 50 ms after the
    //     last access to $C0nx (or 5 ms after the last access to the speaker
    //     or game paddle)".
    // [B] Zip Chip: ZIP.MANUAL (text file), $C05B bit 3: a slot access "begins
    //     a 52 to 54 millisecond period during which all Reads come from the
    //     Apple". Neither text names a click inside that period.
    // [D] MAME @ mame0289 re-arms its one timer instead: the last event wins.
    slowUntil_ = std::max(slowUntil_, now + static_cast<uint64_t>(ms * stockHz_ / 1000.0));
}

// accel_update_speed (:1481-1491), at the $C05D speed rather than MAME's
// fixed 4 MHz. A window is the stock clock even when the set speed is below
// it (manual p. 21, ZipChip.h § Speed and slow-downs).
double ZipChip::cpuSpeedMultiplier(uint64_t now) const
{
    if (!fast_ || now < slowUntil_) return 1.0;
    return speedHzFor(speed_) / stockHz_;
}

// The span at 1x up to the slow window's end, at the set speed past it. The
// window is the one in force now: one that ended inside the span and was
// re-armed before this call is counted 1:1 throughout — a little too much
// stock time under a speed above stock, a little too little under one below.
uint64_t ZipChip::stockCyclesBetween(uint64_t from, uint64_t to) const
{
    if (to <= from) return 0;
    if (!fast_) return to - from;
    const uint64_t slowEnd = std::clamp(slowUntil_, from, to);
    const double fastPart = static_cast<double>(to - slowEnd) * (stockHz_ / speedHzFor(speed_));
    return (slowEnd - from) + static_cast<uint64_t>(fastPart);
}

// accel_reset (:1493-1511), from reset_w (:1412-1413).
void ZipChip::onReset(uint64_t /*now*/)
{
    unlocked_ = false;
    stage_ = 0;
    slotSpk_ = kResetSlotSpk;
    gameIo_ = kResetGameIo;
    disableDelay_ = false;
    speed_ = kResetSpeed;         // ZipChip.h § Speed register: reset
    fast_ = bootFast_;
    slowUntil_ = 0;
    cachedPc_.fill(0);
}

// ZipChip.h § Register interface: the manual's p. 24 rule.
bool ZipChip::staysInChip(uint8_t low, uint64_t now, uint16_t pc)
{
    if (soldered_ || !unlocked_ || low < 0x5A || low > 0x5F) return false;
    if (!fast_ || now < slowUntil_) return false;   // fetched from the Apple
    if ((gameIo_ & 0x80) && pc >= 0xD000) return false;   // language card not cached
    uint16_t& tag = cachedPc_[pc % cachedPc_.size()];
    const bool cached = pc != 0 && tag == pc;
    tag = pc;
    return cached;
}

CpuSocketAccelerator::ReadResult
ZipChip::ioRead(uint8_t low, uint64_t now, uint8_t stateByte, uint64_t stockNow)
{
    ReadResult r;
    if ((low & 0xF0) == 0x30) {                       // speaker, :1880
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
    //     pp. 14-15; $C05F bit 6): "accesses to $C070 cause a 5
    //     millisecond synchronous sequence" — $C070 is the only address named.
    // [D] MAME apple2e.cpp:2008-2011: accel_temp_delay on `case 0x70`,
    //     then a fall-through to 0x71-0x7f WITHOUT it (master b2a182f0b7
    //     :2042-2046, the same). Tag mame0287 :2012-2025 took it on all
    //     sixteen; #15387 is the change, already in mame0289.
    if (low == 0x70) {
        tempDelay(kShortDelayMs, (gameIo_ & 0x40) != 0, now);
        return r;
    }
    if (low >= 0x90) {                                // slot n $C0nX, c080_r :2848
        tempDelay(kSlotDelayMs, ((slotSpk_ >> (low >> 4 & 7)) & 1) != 0, now);
        return r;
    }
    if (!unlocked_ || (low & 0xF8) != 0x58) return r;

    // :2186-2195 — the annunciator side effect is skipped when unlocked AND
    // fast. Kept for the soldered part, and for $C058/$C059, which the manual
    // does not name; a socket Zip's registers follow the manual (staysInChip).
    // :2197-2233 — the register values.
    r.answer = true;
    r.skipMotherboard = fast_ && (soldered_ || low < 0x5A);
    switch (low) {
        case 0x58: r.value = 0xC0; break;     // "undocumented, not floating bus"
        case 0x59: r.value = 0x20; break;
        case 0x5A: case 0x5D: case 0x5F: r.value = 0x00; break;
        case 0x5B: {
            // PH0 / 1024 — the crystal's clock (MAME :2216 as_ticks at the
            // 1 MHz clock / 512), not the 6502's: at 4 MHz the CPU count ran
            // 3.9x fast and a loop timed against it measured 1 MHz.
            const uint8_t b7 = ((stockNow >> 9) & 1) ? 0x80 : 0x00;
            // [B] + [A by report] $C05F bit 7, whatever the paper manual
            // says (ZipChip.h § divergences).
            const uint8_t b5 = (gameIo_ & 0x80) ? 0x20 : 0x00;   // LC caching off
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
    // first and the fourth cancels it (:2520-2541; see the header for what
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

    // Speaker and PTRIG: both delays live in do_io (:1880, :2007-2011), and
    // c000_w calls do_io for $C030 and for $C070-$C07F as c000_r does — so
    // a STA / STZ $C070 opens the paddle delay too. The note here used to
    // say the write side had none (bug hunt 2026-10-23).
    if ((low & 0xF0) == 0x30) { tempDelay(kShortDelayMs, (slotSpk_ & 1) != 0, now); return; }
    // $C070 only, as on the read side (CPU-4, see ioRead).
    if (low == 0x70) { tempDelay(kShortDelayMs, (gameIo_ & 0x40) != 0, now); return; }
    if (low >= 0x90) {                                // c080_w, :2885
        tempDelay(kSlotDelayMs, ((slotSpk_ >> (low >> 4 & 7)) & 1) != 0, now);
        return;
    }

    switch (low) {
        case 0x5A:                                    // :2512-2557
            if (value == 0x5A) {
                if (stage_ == 0 && !unlocked_) stage_ = 1;
            } else if (value == 0xA5) {
                unlocked_ = false;
                stage_ = 0;
            } else if (unlocked_) {
                fast_ = false;
            }
            break;
        case 0x5B: if (unlocked_) fast_ = true; break;          // :2559-2566
        case 0x5C: if (unlocked_) slotSpk_ = value; break;      // :2568-2574
        // [B] manual Table 2 p. 19 / Table 3 p. 23; MAME has no case here.
        // The new speed acts from the next instruction: Memory::accelWrite
        // ends the slice when the multiplier changes.
        case 0x5D: if (unlocked_) speed_ = value; break;
        case 0x5E:                                              // :2576-2590
            if (unlocked_) {
                disableDelay_ = (value & 0x80) != 0;
                // accel_stop_delay. [B] ZIP.MANUAL (text file): "If this bit is
                // set to one while a delay is active then the delay is
                // terminated immediately." [A by report] MAME PR #15387.
                if (disableDelay_) slowUntil_ = 0;
            }
            break;
        case 0x5F: if (unlocked_) gameIo_ = value; break;       // :2592-2598
        default: break;
    }
}

// MAME save_item list (:1188-1197), with the timer as a deadline.
void ZipChip::appendSnapshotState(std::vector<uint8_t>& out) const
{
    const bool v3 = std::any_of(cachedPc_.begin(), cachedPc_.end(), [](uint16_t p) { return p != 0; });
    const bool v1 = !v3 && speed_ == kResetSpeed;       // the old layout exactly
    byteio::putU32(out, kSnapMagic);
    byteio::putU16(out, v1 ? uint16_t{1} : v3 ? kSnapVersion : uint16_t{2});
    out.push_back(unlocked_ ? 1 : 0);
    out.push_back(static_cast<uint8_t>(stage_));
    out.push_back(fast_ ? 1 : 0);
    out.push_back(disableDelay_ ? 1 : 0);
    out.push_back(slotSpk_);
    out.push_back(gameIo_);
    out.push_back(bootFast_ ? 1 : 0);
    byteio::putU64(out, slowUntil_);
    if (!v1) out.push_back(speed_);              // version 2
    if (v3) for (uint16_t p : cachedPc_) byteio::putU16(out, p);
}

bool ZipChip::validateSnapshotState(const uint8_t* data, std::size_t len) const
{
    if (!data || len < kSnapBytesV1) return false;
    byteio::Reader r(data, len);
    if (r.u32() != kSnapMagic) return false;
    const std::size_t need = snapBytesFor(r.u16());
    return need != 0 && len >= need &&
           data[6] <= 1 && data[7] <= 3 && data[8] <= 1 && data[9] <= 1 && data[12] <= 1;
}

bool ZipChip::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    if (!validateSnapshotState(data, len)) return false;
    if (soldered_ && data[12] == 0) { onReset(0); return true; }   // setSoldered
    byteio::Reader r(data, len);
    (void)r.u32();
    const uint16_t version = r.u16();
    unlocked_     = r.u8() != 0;
    stage_        = r.u8() & 3;
    fast_         = r.u8() != 0;
    disableDelay_ = r.u8() != 0;
    slotSpk_      = r.u8();
    gameIo_       = r.u8();
    (void)r.u8();                 // bootFast_ is a host setting, not machine state
    slowUntil_    = r.u64();
    speed_        = version >= 2 ? r.u8() : kResetSpeed;
    for (uint16_t& p : cachedPc_) p = version >= 3 ? r.u16() : uint16_t{0};
    return true;
}

} // namespace pom2
