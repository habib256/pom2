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

// ApplicardCard implementation — [D] MAME a2applicard.cpp @ mame0289
// (f34f0250): read_c0nx :176-217, write_c0nx :219-239, z80_io_r :241-269,
// z80_io_w :271-290; see the header.

#include "ApplicardCard.h"

#include "Z80StateBlob.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
// Snapshot blob: "APC1", flags (bit0 romOn, bit1 toZ80Full, bit2
// fromZ80Full), toZ80, fromZ80, the Z80 register file, then the 64 KB.
// The ROM is not saved: it is the card's, reloaded at plug time.
constexpr char kMagic[4] = { 'A', 'P', 'C', '1' };
} // namespace

ApplicardCard::ApplicardCard() : z80_(*this)
{
    resetZ80();
}

bool ApplicardCard::loadRom(const std::vector<uint8_t>& bytes)
{
    if (bytes.size() != kRomBytes) return false;
    std::copy(bytes.begin(), bytes.end(), rom_.begin());
    return true;
}

// [B] PCPI schematic DWG 7039012 rev A (2-28-83, page image): $C0n5 (U29 Y5)
// goes through U17, U20, U21 and U19 to RESET(L), which clears both handshake
// flip-flops (U30, through U32) and presets the shadow-ROM one (U22): latches
// empty, ROM on. It does not reach the RAM.
void ApplicardCard::resetZ80()
{
    z80_.reset();
    romOn_ = true;
    toZ80Full_ = false;
    fromZ80Full_ = false;
}

void ApplicardCard::control(uint8_t low4)
{
    switch (low4) {
    case 5: resetZ80(); break;
    case 7: z80_.triggerNmi(); break;
    default: break;                            // 6: the CTC is not fitted
    }
}

uint8_t ApplicardCard::deviceSelectRead(uint8_t low4)
{
    low4 &= 7;                                 // A3 is not decoded (header)
    switch (low4) {
    case 0: fromZ80Full_ = false; return fromZ80_;
    // [B] PCPI schematic: one 74LS125 gate each, on AD7 alone.
    case 2: return uint8_t((toZ80Full_   ? 0x80 : 0x00) | (openBus() & 0x7F));
    case 3: return uint8_t((fromZ80Full_ ? 0x80 : 0x00) | (openBus() & 0x7F));
    // Nothing drives the data bus on 1 and 4-7: the strobes act, the byte floats.
    default: control(low4); return openBus();
    }
}

void ApplicardCard::deviceSelectWrite(uint8_t low4, uint8_t v)
{
    low4 &= 7;
    switch (low4) {
    case 0: fromZ80Full_ = false; break;       // the decoder does not see R/W
    case 1: toZ80_ = v; toZ80Full_ = true; break;
    case 5: case 6: case 7: control(low4); break;
    default: break;
    }
}

uint8_t ApplicardCard::z80MemRead(uint16_t addr)
{
    if (romOn_) waitT_ += kRomWaitT;
    return z80Peek(addr);
}

void ApplicardCard::z80MemWrite(uint16_t addr, uint8_t v)
{
    if (romOn_) waitT_ += kRomWaitT;
    if (romOn_ && addr < 0x8000)
        return;
    ram_[addr] = v;
}

uint8_t ApplicardCard::z80IoRead(uint16_t port)
{
    switch (port & 0xE0) {
    case 0x00: fromZ80_ = 0xFF; fromZ80Full_ = true; return 0xFF;   // [F] the byte (header)
    case 0x20: toZ80Full_ = false; return toZ80_;
    // [B] OEM manual pp. 15-16 (page images), port 40H: bit 7 = a byte from the
    // 6502 waits, bit 0 = the 6502 has not taken the last one.
    // [C] Appli-Card v9 +$27C: IN A,($40) / RLA / JR C to IN A,($20).
    // Its receive loop expects bit 7 set when a host byte is ready.
    case 0x40: return uint8_t((toZ80Full_ ? 0x80 : 0) | (fromZ80Full_ ? 0x01 : 0));
    default:   return 0xFF;
    }
}

void ApplicardCard::z80IoWrite(uint16_t port, uint8_t v)
{
    switch (port & 0xE0) {
    case 0x00: fromZ80_ = v; fromZ80Full_ = true; break;
    case 0x20: toZ80Full_ = false; break;      // /RD does not gate the decoder
    // [B] OEM manual p. 16 (page image), port 60H bit 0: 0 = ROM off, 1 = ROM on.
    // [C] Appli-Card v9 at +$11E and +$261: LD A,0 / OUT ($60),A in
    // relocated code and LD A,1 / OUT ($60),A before JP $026C in ROM.
    case 0x60: romOn_ = (v & 1) != 0; break;
    default: break;
    }
}

void ApplicardCard::advanceCycles(int cycles)
{
    if (cycles <= 0) return;
    tOwed_ += cycles * (kZ80Hz / cpuHz_);
    while (tOwed_ > 0.0) {
        waitT_ = 0;
        const int t = z80_.step();
        tOwed_ -= t + waitT_;
    }
}

void ApplicardCard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    out.insert(out.end(), kMagic, kMagic + 4);
    out.push_back(uint8_t((romOn_ ? 1 : 0) | (toZ80Full_ ? 2 : 0) | (fromZ80Full_ ? 4 : 0)));
    out.push_back(toZ80_);
    out.push_back(fromZ80_);
    pom2::appendZ80State(out, z80_.getState());
    out.insert(out.end(), ram_.begin(), ram_.end());
}

void ApplicardCard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    if (len < 4 + 3 + pom2::kZ80StateBlobBytes + ram_.size()
        || std::memcmp(data, kMagic, 4) != 0)
        return;
    // Not in the blob: the Z80's sub-instruction debt to the 6502. A file
    // starts it at zero, never with the live debt (bug hunt 2026-11-07: the
    // live debt survived the restore); a session puts its own back after
    // this, and a rewind frame the one it recorded (loadReplayPacing), so a
    // replay runs the Z80 exactly as the run it repeats.
    tOwed_ = 0.0;
    const uint8_t* p = data + 4;
    const uint8_t flags = *p++;
    romOn_       = (flags & 1) != 0;
    toZ80Full_   = (flags & 2) != 0;
    fromZ80Full_ = (flags & 4) != 0;
    toZ80_   = *p++;
    fromZ80_ = *p++;
    z80_.setState(pom2::readZ80State(p));
    p += pom2::kZ80StateBlobBytes;
    std::memcpy(ram_.data(), p, ram_.size());
}

void ApplicardCard::appendReplayPacing(std::vector<uint8_t>& out) const
{
    pom2::putReplayPacing(out, kMagic, { pom2::pacingBits(tOwed_) });
}

void ApplicardCard::loadReplayPacing(const uint8_t* data, std::size_t len)
{
    uint64_t owed = 0;
    if (!pom2::getReplayPacing(data, len, kMagic, &owed, 1)) return;
    if (std::isfinite(pom2::pacingValue(owed))) tOwed_ = pom2::pacingValue(owed);
}
