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

// TranswarpCard — see the header for the port's provenance and the one
// structural divergence from MAME `a2bus/transwarp.cpp`.

#include "TranswarpCard.h"

#include "ByteIO.h"
#include "CpuClock.h"
#include "Logger.h"
#include "M6502.h"
#include "Memory.h"
#include "ResourcePaths.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

namespace pom2 {
namespace {

constexpr uint32_t kSnapMagic   = 0x50525754u;   // 'TWRP' little-endian
// v2 appends the displaced $F000 window (see appendSnapshotState). v1 blobs
// still load — they simply leave `displaced_` at whatever the live card has.
// v3 appends stall16_ and lastSlowEnd_, always: a byte that came and went moved every section
// after this one, and the rewind ring, which compares at equal offsets, kept
// them whole (6.5 MB became 54 in a minute, bug hunt 2027-01-01).
constexpr uint16_t kSnapVersion = 3;

/// Microseconds → 6502 cycles at the Apple's own clock. The slowdown
/// windows are given in real time (a one-shot on the board, see
/// kSlotSlowMicros), so they are converted here rather than written as cycle
/// constants. The
/// clock is the machine's STANDARD one (setStandardClock): 1 015 625 Hz on a
/// PAL machine, where the NTSC constant made every window 0.7 % too long.
int microsToCycles(int us, double standardHz)
{
    return static_cast<int>((static_cast<long long>(us) * std::llround(standardHz)
                             + 500000) / 1000000);
}

} // namespace

// The slot is bookkeeping the base class already does (`busSlot()`); the
// card decodes nothing slot-relative — it has no ROM and no $C0nX window.
TranswarpCard::TranswarpCard(int) {}

// ─── DIP switches ────────────────────────────────────────────────────────

void TranswarpCard::setFullAcceleration(bool full)
{
    if (full) dsw1_ = static_cast<uint8_t>(dsw1_ & ~kDsw1HalfSpeed);
    else      dsw1_ = static_cast<uint8_t>(dsw1_ |  kDsw1HalfSpeed);
}

void TranswarpCard::setAccelerationEnabled(bool on)
{
    if (on) dsw2_ = static_cast<uint8_t>(dsw2_ & ~kDsw2AccelOff);
    else    dsw2_ = static_cast<uint8_t>(dsw2_ |  kDsw2AccelOff);
}

void TranswarpCard::setSlotAccelerated(int s, bool on)
{
    if (s < 1 || s > 7) return;
    const uint8_t bit = static_cast<uint8_t>(1u << (s - 1));
    if (on) dsw2_ = static_cast<uint8_t>(dsw2_ |  bit);
    else    dsw2_ = static_cast<uint8_t>(dsw2_ & ~bit);
}

bool TranswarpCard::slotAccelerated(int s) const
{
    if (s < 1 || s > 7) return false;
    return (dsw2_ & (1u << (s - 1))) != 0;
}

// ─── Speed ───────────────────────────────────────────────────────────────

double TranswarpCard::cpuSpeedMultiplier() const
{
    // MAME expresses all of these by calling set_unscaled_clock() on its
    // own CPU; here they are the reasons the Apple's own CPU is not sped
    // up. Order matters only in that each is independently sufficient.
    if (!enabled_ || halted_)          return 1.0;   // $C074 = 3
    if (!accelerationEnabled())        return 1.0;   // DSW2 bit 7
    if (in1MHz_)                       return 1.0;   // $C074 = 1
    if (slowCycles_ > 0)               return 1.0;   // inside a slot window
    return fullAcceleration() ? kFullSpeed : kHalfSpeed;
}

int TranswarpCard::slowBusCycle(uint64_t at)
{
    const double speed = cpuSpeedMultiplier();
    if (speed <= 1.0) return 0;
    // The cycles run since the last such access, which ended as an Apple cycle
    // did: 3.5 of them make one (1.75 at half speed). The card waits for the
    // next to begin, then takes it whole. `speed` counts the refresh too; where
    // that alone runs past the beginning, the wait has hidden none of it.
    // All in 16ths of the card's cycle, 53 (27) to an Apple cycle.
    const uint64_t apple  = static_cast<uint64_t>(speed * 16.0);
    const uint64_t clocks = speed == kFullSpeed ? 2 : 4;       // 7ths of an Apple cycle each
    const uint64_t run    = at > lastSlowEnd_ ? at - lastSlowEnd_ : 0;
    const uint64_t begin  = std::max((run * clocks + 6) / 7 * apple, run * 16);
    const uint64_t total  = static_cast<uint64_t>(stall16_) + begin + apple;
    stall16_     = static_cast<int>(total % 16);
    lastSlowEnd_ = at - run + total / 16;
    return static_cast<int>(total / 16 - run) - 1;
}

void TranswarpCard::advanceCycles(int cycles)
{
    // The countdown that replaces MAME's emu_timer. Cycles here are 6502
    // cycles at the Apple's clock, which is the domain the windows are
    // specified in — during a slowdown the machine IS at 1 MHz, so a
    // cycle of budget is a microsecond of real time and the two agree.
    if (slowCycles_ > 0) {
        slowCycles_ -= cycles;
        if (slowCycles_ < 0) slowCycles_ = 0;
        // The window ran out: full speed from this instruction boundary,
        // not from wherever the next chunk happens to start (Memory::
        // requestSliceEnd — the host-pacing law, and one cycle exact).
        if (slowCycles_ == 0 && memory_) memory_->requestSliceEnd();
    }
}

void TranswarpCard::hitSlot(int slot)
{
    // MAME `hit_slot`: only slow down when acceleration is on at all, and
    // then only for a slot whose DSW2 bit says "stock speed".
    if (!accelerationEnabled()) return;
    if (slot < 1 || slot > 7) return;
    if (slotAccelerated(slot)) return;
    const bool opening = slowCycles_ == 0;
    slowCycles_ = microsToCycles(kSlotSlowMicros, standardHz_);
    if (opening && memory_) memory_->requestSliceEnd();   // 1 MHz from this instruction
}

void TranswarpCard::hitJoystick()
{
    // MAME `hit_slot_joy`: no per-slot gate — a paddle read is a paddle
    // read. The window covers a whole PREAD sweep. It never cuts a slot
    // window short: that one runs its full length from the last slot access.
    if (!accelerationEnabled()) return;
    const bool opening = slowCycles_ == 0;
    slowCycles_ = std::max(slowCycles_, microsToCycles(kJoySlowMicros, standardHz_));
    if (opening && memory_) memory_->requestSliceEnd();   // 1 MHz from this instruction
}

// ─── Bus snoop (MAME dma_r / dma_w) ──────────────────────────────────────

bool TranswarpCard::busSnoop(uint16_t addr, bool isWrite, uint8_t value)
{
    if (halted_) return false;   // the card's CPU is off; it watches nothing

    if (addr == 0xC070) {
        hitJoystick();
        return false;            // MAME falls through to slot_dma_*
    }

    if (isWrite && addr == 0xC072) {
        // Stop shadowing the Apple's F8 ROM. MAME sets the flag and falls
        // through to slot_dma_write, so the paddle latch still rearms.
        readA2Rom_ = true;
        releaseShadow();
        return false;
    }

    if (isWrite && addr == 0xC074) {
        // [C] TransWarp 1.4 ROM offsets +$14B, +$2C9 and +$4C3 write
        // 1, 0 and 3 here (STA, STZ, STA). This confirms the firmware's
        // command values independently of the bus timing.
        // A change of speed: it takes effect at this instruction's end.
        if (memory_) memory_->requestSliceEnd();
        // MAME `dma_w`: this one RETURNS — the Apple never sees the access.
        switch (value) {
        case 0:
            in1MHz_ = false;
            break;
        case 1:
            in1MHz_ = true;
            break;
        case 3:
            // [D] MAME `transwarp.cpp:317-323 @ mame0289`: HALT the card's 65C02 **and**
            // `lower_slot_dma()` — the Apple takes its bus back, which means
            // it reads its OWN $F000-$FFFF again (the shadow lived on the
            // card's DMA map, `dma_r:273 @ mame0289`). POM2 has one CPU, so the halt is
            // just "multiplier 1"; the bus hand-back is the shadow release,
            // and without it the machine kept running the card's firmware
            // after the accelerator switched itself off. `readA2Rom_` stays
            // false so the next power-up (powerUp; MAME `reset_from_bus:217`,
            // which clears `m_bReadA2ROM` and `raise_slot_dma()`s) re-covers
            // it. A RESET does not (onReset).
            halted_ = true;
            releaseShadow();
            applyBusOwnership();
            break;
        default:
            // Undocumented value: MAME ignores it and still swallows the
            // write. Keep both halves of that.
            break;
        }
        return true;
    }

    if (addr >= 0xC090 && addr <= 0xC0FF) {
        // MAME: `((offset >> 4) & 0xf) - 8` → $C09x = slot 1 … $C0Fx = 7.
        hitSlot(((addr >> 4) & 0x0F) - 8);
        return false;
    }

    if (addr >= 0xC100 && addr <= 0xC7FF) {
        hitSlot((addr >> 8) & 0x07);
        return false;
    }

    return false;
}

// ─── ROM shadow ──────────────────────────────────────────────────────────

bool TranswarpCard::setRom(std::vector<uint8_t> bytes)
{
    if (bytes.size() != kRomSize) return false;
    rom_ = std::move(bytes);
    if (shadowing_ && memory_) {
        // Already covering $F000-$FFFF: engageShadow() would early-return on
        // `shadowing_` and leave the PREVIOUS dump mapped, so swap the new
        // bytes in here. `displaced_` must NOT be re-captured — it holds the
        // Apple's own F8 ROM, and re-capturing would store the outgoing
        // TransWarp image and hand THAT back on $C072.
        memory_->loadRomBytes(rom_.data(), kRomSize, 0xF000);
    } else if (busSlot() >= 0 && !readA2Rom_ && !halted_) {
        // Not while halted: $C074=3 handed the bus back to the Apple, and a
        // ROM arriving then (the ROM Status panel's fetch) covered its
        // Monitor again with the card switched off (bug hunt 2026-09-16).
        // The next power-up takes the bus and engages.
        engageShadow();
    }
    return true;
}

std::string TranswarpCard::loadRomFromDisk()
{
    // findResource, not a cwd ladder: it is the probe every other ROM
    // consumer uses, and the only one that looks in the per-user data dir —
    // where RomFetch writes and where the ROM Status panel resolves. A dump
    // there read as "present" in the panel and missing here, and inside an
    // installed bundle the cwd ladder found nothing at all. Both spellings,
    // because RomCatalog advertises both. (SlotCardCatalog.h says why.)
    const std::string path = pom2::findFirstResource(
        { kRomPath, "roms/ae transwarp rom v1.4.bin" });
    if (path.empty())
        return std::string("no ") + kRomPath
             + " — the card accelerates but will not shadow $F000-$FFFF "
               "(dump: 4096 bytes, CRC32 afe37f55)";

    std::ifstream f(pom2::fsPath(path), std::ios::binary | std::ios::ate);
    if (!f) return std::string("cannot open ") + path;
    const auto size = static_cast<std::size_t>(f.tellg());
    if (size != kRomSize)
        return path + " is " + std::to_string(size) + " bytes, expected "
             + std::to_string(kRomSize);

    std::vector<uint8_t> bytes(kRomSize);
    f.seekg(0);
    f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(kRomSize));
    if (!f) return std::string("short read on ") + path;

    setRom(std::move(bytes));
    return {};
}

void TranswarpCard::engageShadow()
{
    if (shadowing_ || !memory_ || !hasRom()) return;
    // Keep the bytes we are covering so $C072 can put them back. The ROM
    // mirror lives in Memory's flat array at $F000, so this is a plain
    // 4 KB swap and costs nothing once done.
    std::memcpy(displaced_.data(), memory_->data() + 0xF000, kRomSize);
    memory_->loadRomBytes(rom_.data(), kRomSize, 0xF000);
    shadowing_ = true;
}

void TranswarpCard::releaseShadow()
{
    if (!shadowing_ || !memory_) return;
    memory_->loadRomBytes(displaced_.data(), kRomSize, 0xF000);
    shadowing_ = false;
}

// ─── Lifecycle ───────────────────────────────────────────────────────────

void TranswarpCard::onPlug()
{
    powerUp();
}

void TranswarpCard::onUnplug()
{
    // Never leave the machine running someone else's firmware — or on
    // someone else's CPU.
    releaseShadow();
    if (memory_) memory_->setScreenWriteThrough(false);
    if (M6502* cpu = memory_ ? memory_->hostCpu() : nullptr)
        cpu->setCmosSubstitute(false);
}

void TranswarpCard::applyBusOwnership()
{
    // Whoever holds the bus runs the program. Until $C074=3 that is the
    // card's own 65C02, a Rockwell R65C02P4 ([A] M6502::ncrDispatch), and the AE
    // firmware is 65C02 code: on a ][+ or an unenhanced //e the Apple's NMOS
    // table ran its `STZ $C072` ([C] ROM v1.4 +$146: 9C) as a 3-byte NOP, the shadow
    // never dropped and the boot hung in 1 MHz mode. The ROM is not the reason —
    // with no dump the card's CPU still runs the program — so neither it
    // nor the DIP switches gate this.
    const bool holds = busSlot() >= 0 && !halted_;
    if (memory_) memory_->setScreenWriteThrough(holds);
    if (M6502* cpu = memory_ ? memory_->hostCpu() : nullptr)
        cpu->setCmosSubstitute(holds);
}

void TranswarpCard::beforeMainRomReload()
{
    // Put the Apple's bytes back where they were, so the load that follows
    // overwrites a plain ROM window rather than landing under our image.
    reengageAfterReload_ = shadowing_;
    if (shadowing_) releaseShadow();
}

void TranswarpCard::afterMainRomReload()
{
    // Re-capture what is at $F000 NOW — the new firmware — and cover it
    // again. engageShadow's own guards (a ROM, a bus) still apply.
    if (reengageAfterReload_) engageShadow();
    reengageAfterReload_ = false;
}

void TranswarpCard::powerUp()
{
    // [D] MAME `reset_from_bus` (transwarp.cpp:214-234 @ mame0289): re-enable,
    // drop the ROM-passthrough flag, take the bus, and set the clock from the
    // DIPs. POM2 runs it at power-up only (header § Software interface).
    enabled_   = true;
    readA2Rom_ = false;
    halted_    = false;
    slowCycles_ = 0;
    stall16_ = 0;
    lastSlowEnd_ = 0;
    // Full speed at power-up: the firmware itself writes $C074 = 0 before it
    // boots the Apple ([C] ROM v1.4 +$2C9). MAME keeps m_bIn1MHzMode across
    // reset_from_bus and does not cancel m_timer, so its next slot-window
    // expiry would go back to 1 MHz (clock_adjust_tick, :236-257 @ mame0289).
    in1MHz_ = false;
    engageShadow();
    applyBusOwnership();
}

// The bus RESET leaves the card as it is ([B] Manual v1.1 pp. 6-7, AAL 6:6:
// only a power-up activates it). [F] Whether a $C074 = 1 survives a RESET
// is unknown — nothing says, and the flag is kept. [F] Nor whether RESET
// ends a slow window; it ends here, as it always has.
void TranswarpCard::onReset()
{
    slowCycles_ = 0;
    applyBusOwnership();
}

// ─── Snapshot ────────────────────────────────────────────────────────────

void TranswarpCard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    byteio::putU32(out, kSnapMagic);
    byteio::putU16(out, kSnapVersion);
    out.push_back(dsw1_);
    out.push_back(dsw2_);
    out.push_back(enabled_   ? 1 : 0);
    out.push_back(readA2Rom_ ? 1 : 0);
    out.push_back(in1MHz_    ? 1 : 0);
    out.push_back(halted_    ? 1 : 0);
    byteio::putU32(out, static_cast<uint32_t>(slowCycles_));
    // The shadow flag is NOT written: whether $F000 currently holds the
    // card's ROM is a property of Memory, which the snapshot captures
    // wholesale. Restoring it here would swap 4 KB a second time.
    //
    // `displaced_` IS written (v2). It is the Apple's OWN $F000-$FFFF, saved
    // aside while the card shadows it, and the only copy that exists —
    // Memory holds the card's ROM there. Without it a restore + a later
    // `$C072` (readA2Rom) put 4 KB of zeroes over Applesoft + Monitor. It is
    // only meaningful while shadowing, so a flag byte keeps the cost at one
    // byte otherwise; while shadowing the bytes never change, so the rewind
    // XOR delta codec collapses them to nothing after the first keyframe.
    out.push_back(shadowing_ ? 1 : 0);
    if (shadowing_) out.insert(out.end(), displaced_.begin(), displaced_.end());
    out.push_back(static_cast<uint8_t>(stall16_));   // v3
    byteio::putU64(out, lastSlowEnd_);
}

void TranswarpCard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    if (!data) return;
    byteio::Reader r(data, len);
    if (!r.has(4 + 2 + 6 + 4)) return;
    if (r.u32() != kSnapMagic)   return;
    const uint16_t version = r.u16();
    if (version == 0 || version > kSnapVersion) return;

    // Validate the complete variable-length v2 record before changing DIP
    // switches, timing, CPU ownership or the physical ROM window. A partial
    // displaced-ROM section must not leave a half-restored card running.
    if (version >= 2) {
        byteio::Reader tail = r;
        tail.pos += 6 + 4;  // flags/DIPs + slow-cycle count, checked above
        if (!tail.has(1)) return;
        const bool carriesRom = tail.u8() != 0;
        if (!tail.has((carriesRom ? kRomSize : 0) + (version >= 3 ? 1 + 8 : 0))) return;
    }

    dsw1_      = r.u8();
    dsw2_      = r.u8();
    enabled_   = r.u8() != 0;
    readA2Rom_ = r.u8() != 0;
    in1MHz_    = r.u8() != 0;
    halted_    = r.u8() != 0;
    // Clamp: a crafted/corrupt blob must not park the card in a slow window
    // that never expires (advanceCycles only counts down).
    slowCycles_ = static_cast<int>(r.u32());
    if (slowCycles_ < 0) slowCycles_ = 0;
    // The bound is the longest window on either standard: a record is loaded
    // before or after the card is told its machine's clock depending on the
    // path, and an NTSC window must not be cut on the way.
    const int longest = std::max(microsToCycles(kSlotSlowMicros, standardHz_),
                                 microsToCycles(kSlotSlowMicros, POM2_CPU_CLOCK_HZ));
    if (slowCycles_ > longest) slowCycles_ = longest;
    // WHAT THE WRITER RECORDED, not a value derived from `readA2Rom_`.
    bool wantShadow = !readA2Rom_ && hasRom();
    std::array<uint8_t, kRomSize> blobDisplaced{};
    bool haveBlobDisplaced = false;
    if (version >= 2 && r.has(1)) {
        wantShadow = r.u8() != 0;
        if (wantShadow && r.has(kRomSize)) {
            std::memcpy(blobDisplaced.data(), r.p + r.pos, kRomSize);
            r.pos += kRomSize;
            haveBlobDisplaced = true;
        }
    }
    stall16_ = version >= 3 ? r.u8() & 15 : 0;
    lastSlowEnd_ = version >= 3 ? r.u64() : 0;
    // RECONCILE THE PHYSICAL WINDOW, don't just believe a flag. A snapshot
    // or rewind restore goes through `Memory::restoreMainRam`, which skips
    // every byte `writable[]` says is ROM — so $F000-$FFFF is NOT part of
    // the restore and still holds whichever of the two ROMs the last
    // engage/release left there. Deriving `shadowing_` therefore desynced
    // the card from the machine: a rewind across a `$C072` release came back
    // with the CARD's ROM live and the card believing it was the Apple's,
    // and the next `engageShadow()` then captured the CARD's ROM as
    // `displaced_` — Applesoft + the Monitor gone for the session, with
    // `$C072` unable to put them back (bug hunt #9). `shadowing_` is only
    // ever moved by engage/release, so it is an accurate description of the
    // live window; swapping on the difference is what makes the two agree.
    if (!memory_ || !hasRom()) {
        // Nothing to swap with (a card with no Memory, or no dump): keep the
        // recorded flag so the blob still round-trips, and take its copy of
        // the displaced bytes since nothing else can supply them.
        shadowing_ = wantShadow && hasRom();
        if (haveBlobDisplaced) displaced_ = blobDisplaced;
    } else if (wantShadow != shadowing_) {
        if (wantShadow) engageShadow();   // captures the live Apple ROM
        else            releaseShadow();  // puts the live copy back
    }
    // `halted_` just changed under the CPU's feet: a blob taken after
    // $C074=3 runs on the Apple's own chip again, and vice versa.
    applyBusOwnership();
}

} // namespace pom2
