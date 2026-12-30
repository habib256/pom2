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

// DiskIICard_Sequencer — POM2's own sequencer, the Disk II's read/write
// logic when there is no P6 table. A sibling of DiskIICard.cpp (whose
// lssSync calls it once per LSS cycle while lssTable_ is false), kept in its
// own translation unit by R0 (docs/decisions/project-scope.md).

#include "DiskIICard.h"
#include "DiskImage.h"

#include "Logger.h"
#include "Utf8Path.h"

#include <cstdint>
#include <fstream>

// POM2's own sequencer — what the controller does when there is no P6
// table (Apple's 341-0028-A is not redistributed). Not a re-encoding of that
// table: a data separator and a bit shifter written from the behaviour the
// guest and the disk can observe — [C] measured on Apple's P6 table
// (341-0028-A) run as a black box in POM2's own LSS (lss_window_probe,
// lss_write_probe), not on a drive.
//
// One cell clock, 8 LSS cycles (4 us). Sensing (Q6 high, Q7 low) resets it,
// as it holds the P6 in state 0 ([C] all 64 such entries of 341-0028-A are
// $0A; [B] WOZ 2.1 reference: "reading $C08D,X will reset the sequencer"):
// reading then restarts with a 1 two LSS cycles after Q6 falls. A write entered
// from there starts at 4 (DiskIICard.cpp, $C0nF): of the eight counts, 4 and 5
// lay down the P6's flux at every phase (diskii_own_sequencer).
//
// Reading (Q7 low, Q6 low):
//   [A] By report, lukazi's 24 MHz capture (Applefritter, 2023-06-28,
//   comment 103442, disk24.png): the original disk's P1-P2 gap is almost
//   twice P3-P4, yet both represent consecutive ones. The lower trace is
//   a reconstruction. The exact 4/8-cycle rule below comes from [C] P6
//   above. The screenshot alone cannot establish the decision threshold.
//   * A flux pulse marks its bit cell as a 1 and re-times the clock: the bit
//     is decided 4 LSS cycles (a half cell) after the pulse, and every 8
//     cycles after that a cell with no pulse is a 0.
//   * Bits shift into the data register until its bit 7 is set: a byte.
//   * The byte is then HELD. Zeros are ignored; the first 1 is kept aside,
//     and at the decision after it the register restarts as that 1 followed
//     by the new bit. So a byte stays readable for two bit cells (8 CPU
//     cycles), and a sync byte's two trailing zeros keep it for four (16) —
//     the windows `LDA $C08C,X / BPL` polling loops are timed against.
// Sensing (Q7 low, Q6 high): the register shifts right with the WPT line in
// bit 7.
// Writing (Q7 high): the register takes the CPU's byte every cycle from its
// write until Q6 goes low (a load). Once per cell, where a read decision
// would fall, it shifts left otherwise, and its bit 7 becomes the next bit out; five LSS cycles
// later that bit goes out — a 1 flips the write line, which becomes a flux
// transition. So a byte written every 32 CPU cycles is one load cell and
// seven shift cells, and a self-sync $FF written every 40 is eight 1s and
// two 0s. The load counts from the CPU's write, not from Q6 alone: `STA
// $C0nD,X` reads the switch one cycle before it writes (M6502.cpp,
// nmosIndexDummyRead / cmosIndexDummyRead), so Q6 is high for five
// CPU cycles, longer than a cell. Loading for all of them lost each byte's
// last bit in one write phase of four, and the sector with it (bug hunt
// 2026-12-12). With it, the bit cells are Apple's sequencer's at every phase
// [C, the P6 measured as a black box]; where in the cell a flip falls can
// differ.
//
// Its counters are in the snapshot (D2S1 v5), so a rewind or a session
// restored mid-read serves the same nibbles as the machine it was saved from.
void DiskIICard::ownSequencerStep(DiskImage& img, int qt, int64_t revStart)
{
    const bool q6 = (address & 0x04) != 0;
    const bool q7 = (address & 0x08) != 0;
    if (!q6) seqLoaded_ = false;
    if (q7) {
        const bool load = q6 && seqLoaded_;
        if (load) lssData = writeLatch;          // the CPU's byte, every cycle
        if (seqCount_ > 0) --seqCount_;
        if (seqCount_ == 0) seqCount_ = 8;
        bool curr = writeLineActive;
        if (seqCount_ == 3 && seqWriteBit_) curr = !curr;   // a 1 goes out
        if (seqCount_ == 8) {                    // 5 LSS cycles before: the
            if (!load)                           // next bit is decided
                lssData = static_cast<uint8_t>(lssData << 1);
            seqWriteBit_ = (lssData & 0x80) != 0;
        }
        recordWriteLine(img, qt, revStart, curr);
        return;
    }
    if (q6) {                                    // sense write-protect
        lssData = static_cast<uint8_t>((lssData >> 1)
                | (senseWriteProtect() ? 0x80 : 0x00));
        seqCount_ = 2; seqSeen_ = true; seqPending_ = false;
        return;
    }
    if ((address & 0x10) == 0) {                 // PULSE (active low)
        seqSeen_  = true;
        seqCount_ = 4;
    }
    if (seqCount_ > 0 && --seqCount_ > 0) return;
    const int bit = seqSeen_ ? 1 : 0;
    seqSeen_  = false;
    seqCount_ = 8;
    if (!(lssData & 0x80)) {
        lssData = static_cast<uint8_t>((lssData << 1) | bit);
    } else if (seqPending_) {
        lssData = static_cast<uint8_t>(0x02 | bit);
        seqPending_ = false;
    } else if (bit) {
        seqPending_ = true;
    }
}

// The write line at one LSS cycle, recorded as the table path records it.
void DiskIICard::recordWriteLine(DiskImage& img, int qt, int64_t revStart, bool level)
{
    if (writeLineActive != level) {
        writeLineActive = level;
        if (writePosition < kWriteBufferSize)
            writeBuffer[writePosition++] = static_cast<int64_t>(lssCycle);
    } else if (writePosition >= 30) {
        const int64_t now = static_cast<int64_t>(lssCycle);
        if (writeBackEnabled && !writingInhibited()) {
            img.writeFlux(qt, writeStartTime, now, writePosition, writeBuffer, revStart);
            ++writeFlushCount;
        }
        writeStartTime = now;
        writePosition  = 0;
    }
}

// ── The IWM's asynchronous write, mode bit 1 ─────────────────────────────
// [B] IWM Device Specification rev 19 (Apple, 1982-09-24), pp. 2, 3, 6, 7, 9 (page
//     images): the byte
//     goes to a buffer, the shift register takes it when it has sent the last
//     one, and the handshake register's bit 7 says the buffer is empty; bit 6
//     falls on an underrun, which also ends /WRREQ: nothing more is written or
//     erased, whatever the CPU gives, until Q7 falls. P. 2: the first load is
//     seven CLK (2 us) after the write begins. P. 6: a transition for each one
//     bit; [E] that it falls at the start of the cell.
// [C] apple2cp.rom bank 1: its 5.25" WriteBlock ($CBE5-$CC7E, entry $C64E) and
//     Format ($F5D6) pace every nibble by bit 7 alone. Until 2026-12-30 POM2
//     always answered "empty" and the track did not decode.
// One bit cell is 8 LSS cycles, 4 us, as on the 5.25" side of that ROM. [F]
// What is left of a cell when Q7 falls: it moves no bit.
void DiskIICard::iwmAsyncWriteStep(DiskImage& img, int qt, int64_t revStart)
{
    if (!(iwmWhd & 0x40)) return;                // underrun: nothing goes out
    bool level = writeLineActive;
    if (seqCount_ == 0) {
        if ((iwmWhd & 0x0F) == 0) {              // the register is sent
            if (iwmWhd & 0x80) {                 // and nothing follows
                endWriteBurst();
                iwmWhd &= ~uint8_t{0x40};
                return;
            }
            lssData = writeLatch;
            iwmWhd  = 0xC0 | 8;
        }
        if (lssData & 0x80) level = !level;
        lssData = static_cast<uint8_t>(lssData << 1);
        --iwmWhd;
        seqCount_ = 8;
    }
    --seqCount_;
    recordWriteLine(img, qt, revStart, level);
}

// ── DRIVES OFF: what the MOTOR ON line does to the sequencer ─────────────
// [B] Apple, "Disk II Interface Circuit Schematic", drawing 050-0005-01
//     rev 01 (4/78), page image (David T. Craig's scan, Apple II
//     Documentation Project mirror, "Apple Disk II - Schematics
//     050-0005-01.pdf", p. 2). The 556 D2 delay half's output (pin 9,
//     "MOTOR ON") drives:
//       * the 74LS174 A3's R (pin 1) — the common clear of ALL SIX of its
//         flip-flops: the four sequencer-state ones (Q0 pin 2 -> P6 A7 and
//         WR DATA, Q1 pin 5 -> A6, Q2 pin 7 -> A5, Q5 pin 15 -> A0) and the
//         two that synchronise RD DATA (D4 pin 13, Q4 pin 12 -> D3 pin 11,
//         Q3 pin 10; 74LS132 A2 pins 12/13 -> pin 11 -> P6 A4, which reads
//         "no pulse" with both cleared);
//       * the sequencer clock: 74LS132 A2 pin 2, with Q3 on pin 1, pin 3 ->
//         LS174 CP (pin 9) and 74LS323 CP (pin 12) — no edge while it is low;
//       * through 74LS05 B2 pin 11 and Q3 (MPSU51) the +5 V of the P6 (pin
//         20) and of the LS174 (pin 16), and the P6's E2 (pin 16).
//     The phase latches are not on that net: the 9334 C2's Q0-Q3 (pins
//     4-7; ECO 320: "9334 WAS 74LS259") go straight to the cable (pins 2, 4, 6, 8) and its R (pin 15) is
//     RES (slot pin 31) only.
// [B] Sather, Understanding the Apple II (1983), page images (archive.org
//     `utaii`, UnderstandingTheAppleII_jp2.zip members _0241 = p. 9-12,
//     Fig. 9.8, the same wiring; _0242 = p. 9-13): turning a drive on
//     "2. Applies Q3' to the clockpulse inputs of the data register and the
//     sequencer control flip-flops. ... (DRIVES OFF forces the control
//     flip-flops to clear.) ... 4. Enables sequencer control of the data
//     register. (DRIVES OFF forces the data register to hold its present
//     state.)" — the "control flip-flops" are the LS174's (p. 9-14: P6
//     D4-D7 "connected through flip-flops" to A5, A0, A6, A7).
// [A] Measured: AppleWin issue #926, comments of 2024-09-22 and 2024-09-28
//     (logic analyser on a real card's drive connector): $C0E8 does not
//     change PH0 (pin 2) nor /DRVEN (pin 14); the phases follow the CPU
//     with the drives off. (A first probe, 2024-06-23, had seen PH0 cleared;
//     its author could not reproduce it.)
//
// So, while MOTOR ON is low (the 556 timed out, or RESET cleared it): state
// 0, no pulse, WR DATA low, and the data register keeps its byte: MOTOR ON
// reaches the 74LS323 C3 only at its clock and, through 74LS05 B2 pin 8, at
// its S0 (pin 1, held low) — its CLR (pin 9) is the P6's O3, a sequencer
// command. At enable the card's sequencer starts from P6 address
// 0x10 | Q7 | Q6 | QA: state 0, Q6/Q7 as latched, QA the held byte's MSB.
// POM2 runs this here, when the 556 times out (stopSpindle), at RESET and
// at enable (lssStart) — but lssStart and onReset still zero the data
// register first, as MAME does: a known divergence from the card, kept for
// the owner's decision (lssStart says why), so QA starts at 0 there.
// [D] MAME wozfdc.cpp lss_start @ f34f0250 keeps the state bits (a
//     deliberate divergence: do not align it); AppleWin Disk.cpp:507-514 @
//     d3c98bae clears the stepper magnets on $C0E8 — the measurement above
//     contradicts it, and POM2 leaves `phaseOn` alone (`diskii_drives_off`).
// POM2's own sequencer (no P6) follows the same rule: its counters are its
// state, cleared to the power-on zero.
void DiskIICard::clearSequencerFlipFlops()
{
    address = static_cast<uint8_t>(0x10 | (writeMode ? 0x08 : 0x00) |
                                   (loadMode ? 0x04 : 0x00) |
                                   ((lssData & 0x80) ? 0x02 : 0x00));
    writeLineActive = false;                     // WR DATA = state bit A7
    seqCount_ = 0;
    seqSeen_ = seqPending_ = seqWriteBit_ = false;
    // Not seqLoaded_: what the CPU last put on the bus, with Q6 still high,
    // is no flip-flop of the card. A write window opened with the drive off
    // loads that byte once the motor runs (diskii_write_window D).
}

// One P6 PROM step's effect: the next state into `address` and the ALU op
// on the data register. Shared by the read/write walker (lssSync) and the
// empty drive (stepEmptyDrive).
void DiskIICard::applyLssOp(uint8_t op)
{
    // Update state bits of address (7,6,5,0) from opcode bits
    // (7,6,4,5) using MAME's exact PROM-pin pack.
    address = static_cast<uint8_t>((address & 0x1E)
            | (op & 0xC0)
            | ((op & 0x20) >> 5)
            | ((op & 0x10) << 1));

    // ALU dispatch — MAME's full opcode range, no fall-through.
    switch (op & 0x0F) {
        case 0x0: case 0x1: case 0x2: case 0x3:
        case 0x4: case 0x5: case 0x6: case 0x7:
            lssData = 0;
            break;
        case 0x8: case 0xC:
            break;
        case 0x9:
            lssData = static_cast<uint8_t>(lssData << 1);
            break;
        case 0xA: case 0xE:
            // The WPT line, not the medium's flag: [D] MAME
            // `floppy_image_device::wpt_r()` (floppy.cpp:803-806 @ f34f0250) is
            // `m_wpt || (m_phases & 2)` — stepper phase 1 drives the
            // same wire, which is why RWTS drops all phases before it
            // asks. POM2 already modelled the WRITE half of this
            // (`writingInhibited()`, DiskIICard.h) and not the SENSE
            // half, so a guest that asked with phase 1 on was told
            // the disk was writable and then found its write silently
            // inhibited (bug hunt 4 #12).
            lssData = static_cast<uint8_t>((lssData >> 1)
                | (senseWriteProtect() ? 0x80 : 0x00));
            break;
        case 0xB: case 0xF:
            lssData = writeLatch;
            break;
        case 0xD:
            lssData = static_cast<uint8_t>((lssData << 1) | 0x01);
            break;
    }

    // QA = data MSB.
    if (lssData & 0x80) address |= 0x02; else address &= ~0x02;
}

// A drive with no disk: no flux, so no read pulse; the sequencer runs on.
// [C] 4am's Anti-M (woz-a-day `00playable.woz`, $20E3): motor on drive 2,
//     then 256 x `EOR $C0EC` — a result of 0 means "no disk in drive 2" and
//     it asks for the original in drive 1. Written for and used on real
//     machines with an empty drive 2, so on the iron that register does not
//     change. The old model served a fresh random byte every 32 us instead,
//     and Anti-M waited for a $D5 that never came (black screen; MAME shows
//     the prompt). [D] MAME: an empty floppy device has no transitions.
// [B]/[C] The P6 PROM (roms/diskii_p6.rom) run with PULSE never asserted
//     settles on a constant register, bit 7 set from any byte in progress;
//     only a register already at $00 stays $00. POM2's own sequencer has the
//     same shape (DiskIICard_Sequencer.cpp). Nothing here writes: there is no
//     medium to take the flux.
//
// With no pulse and the switches still, the sequencer is a closed loop of a
// few states. A long catch-up — a state restored from an older POM2, which
// synced an empty drive only when it was read (a session's clock could stand
// minutes behind, and a crafted one 2^62 cycles: an endless loop under the
// state lock, bug hunt 2026-12-04) — settles, measures that loop's period
// and skips whole periods of it: the same state, exactly, for a few hundred
// cycles of work.
void DiskIICard::stepEmptyDrive(uint64_t extraCycles)
{
    const uint64_t target = cpuCycleTotal * 2 + extraCycles;
    address = static_cast<uint8_t>(address | 0x10);   // PULSE inactive
    const auto step = [this] {
        if (lssTable_) {
            applyLssOp(p6Rom[address]);
        } else {
            writePosition = 0;                          // a write goes nowhere
            ownSequencerStep(images[activeDrive], headQuarterTrack[activeDrive], 0);
        }
        ++lssCycle;
    };
    // Everything the next step depends on (lssCycle aside: no op reads it).
    const auto state = [this] {
        return uint64_t{address} | uint64_t{lssData} << 8 |
               uint64_t(static_cast<uint8_t>(seqCount_)) << 16 |
               uint64_t((seqSeen_ ? 1 : 0) | (seqPending_ ? 2 : 0) |
                        (seqWriteBit_ ? 4 : 0) | (writeLineActive ? 8 : 0) |
                        (seqLoaded_ ? 16 : 0)) << 24;
    };
    constexpr uint64_t kSettle = 256, kLongestLoop = 64;
    if (lssCycle < target && target - lssCycle > 4 * (kSettle + kLongestLoop)) {
        for (uint64_t i = 0; i < kSettle; ++i) step();
        const uint64_t mark = state();
        for (uint64_t p = 1; p <= kLongestLoop; ++p) {
            step();
            if (state() == mark) { lssCycle += (target - lssCycle) / p * p; break; }
        }
    }
    while (lssCycle < target) step();
}

bool DiskIICard::loadLssRom(const std::string& path, bool selectBitLss)
{
    std::ifstream f(pom2::fsPath(path), std::ios::binary);
    if (!f) {
        pom2::log().info("Disk II",
            "P6 LSS PROM not found at " + path +
            " — using legacy 32-cycle gate");
        return false;
    }
    f.seekg(0, std::ios::end);
    const auto size = static_cast<size_t>(f.tellg());
    f.seekg(0, std::ios::beg);
    if (size != 256) {
        pom2::log().warn("Disk II",
            "P6 LSS PROM must be 256 bytes, got " + std::to_string(size) +
            " — using legacy 32-cycle gate");
        return false;
    }
    f.read(reinterpret_cast<char*>(p6Rom.data()), 256);
    if (!f) {
        pom2::log().warn("Disk II", "Short read on " + path);
        return false;
    }
    lssTable_ = true;
    if (!selectBitLss) return true;
    p6RomLoaded = true;
    pom2::log().debug("Disk II", "P6 LSS PROM loaded: " + path);
    return true;
}

bool DiskIICard::loadLssRom13(const std::string& path)
{
    std::ifstream f(pom2::fsPath(path), std::ios::binary);
    if (!f) return false;                      // optional — silent when absent
    f.seekg(0, std::ios::end);
    const auto size = static_cast<size_t>(f.tellg());
    f.seekg(0, std::ios::beg);
    if (size != 256) {
        pom2::log().warn("Disk II",
            "13-sector LSS PROM must be 256 bytes, got " + std::to_string(size));
        return false;
    }
    f.read(reinterpret_cast<char*>(p6Rom13.data()), 256);
    if (!f) return false;
    p6Rom13Loaded = true;
    pom2::log().debug("Disk II", "13-sector LSS PROM loaded: " + path);
    return true;
}
