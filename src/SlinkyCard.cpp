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

// SlinkyCard — see SlinkyCard.h. Every register below cites [D] MAME
// `src/devices/bus/a2bus/a2memexp.cpp` (@ mame0289; read at master in 2026-10, the cited lines identical).

#include "SlinkyCard.h"

#include "ByteIO.h"

#include <algorithm>

namespace pom2 {
namespace {
constexpr uint32_t kSnapMagic   = 0x4B4E4C53u;   // 'SLNK' little-endian
constexpr uint16_t kSnapVersion = 2;   // v2: + the register-enable flag
constexpr std::size_t kPages = SlinkyCard::kRamBytes / 256;
} // namespace

SlinkyCard::SlinkyCard(int slot)
    : slot_(slot), ram_(kRamBytes, 0xFF)   // device_start: memset 0xFF, :147
{
    publishPointer(0);   // $C0n2 reads $F0, not $00 — see onReset
}

bool SlinkyCard::loadRom(const std::vector<uint8_t>& bytes)
{
    if (bytes.size() != kRomBytes) return false;
    std::copy(bytes.begin(), bytes.end(), rom_.begin());
    romLoaded_ = true;
    return true;
}

// a2memexp.cpp:155-159 @ mame0289 device_reset — the latches clear, the RAM does not.
// [B] RamFactor User's Manual v1.5 p. 45 (the register-compatible clone):
// "If the card has one Megabyte or less, reading the high address byte will
// always return a value in the range $F0-FF. The top nybble can be any value
// when you write it, but it will always be "F" when you read it"; [B] Apple
// IIc Memory Expansion Card Reference Manual (1988) ch. 2: $C0C2 is the "high
// nibble (D3 to D0) of the address register" — bits 4-7 do not exist. MAME's
// `memset(m_regs, 0, …)` read them back as $00 until the pointer first
// moved (audit parite-a2memexp-2026-11-01 constat 2). Whether the counter
// itself clears on RESET is in no source [F]; MAME's zero is kept.
void SlinkyCard::onReset()
{
    regs_.fill(0);
    liveptr_ = 0;
    publishPointer(liveptr_);
    regsEnabled_ = false;   // until the next $Cn00-$CnFF access (TN MemExp #1)
}

// [B] Apple IIc Memory Expansion Card Reference Manual (1988) ch. 1, "Important":
// "Remember that the memory expansion card is a RAM device: a loss of power
// will cause the contents of the card to be erased"; ch. 2 "RAM refresh":
// the DRAM is refreshed by the gate array every 4 ms, which a powered-off
// card cannot do. The //e card's own manual says the same: [B] Apple II
// Memory Expansion Card User's Manual (1985) p. 4 (page image): "when the
// power is turned off, the information on it disappears." A
// POWER cycle (coldBoot → SlotBus::reset(true)) therefore forgets the
// megabyte, as EzColorCard's DRAM and Memory::clearRam do; the default
// onPowerCycle() = onReset() kept it (audit constat 3). The fill:
// [A] (by report) one Apple card, with a refresh fault, starts as 00 00 FF FF
// repeating (applefritter comment 102939, 2023); [F] in general.
// Here [D] MAME's device_start $FF (:147), which is
// also what the sparse snapshot treats as an untouched page.
void SlinkyCard::onPowerCycle()
{
    std::fill(ram_.begin(), ram_.end(), 0xFF);
    onReset();
}

// The three pointer bytes always mirror THE pointer, with the Apple card's
// forced high nibble on bits 16-23 ([D] a2memexp.cpp:175-177, 195-197 @ mame0289, …),
// from construction and reset on (onReset).
void SlinkyCard::publishPointer(uint32_t p)
{
    regs_[0] = static_cast<uint8_t>(p & 0xFF);
    regs_[1] = static_cast<uint8_t>((p >> 8) & 0xFF);
    regs_[2] = static_cast<uint8_t>(((p >> 16) & 0xFF) | kBankHiOr);
}

// [D] a2memexp.cpp:166-181 @ mame0289 read_c0nx.
uint8_t SlinkyCard::deviceSelectRead(uint8_t low4)
{
    if (!regsEnabled_) return openBus();   // nothing drives the bus yet
    low4 &= 0x0F;
    uint8_t v = regs_[low4];
    if (low4 == 3) {
        v = ram_[liveptr_ & kAddrMask];
        ++liveptr_;
        publishPointer(liveptr_);
    }
    return v;
}

// a2memexp.cpp:188-232 @ mame0289 write_c0nx, with ONE register where MAME keeps two.
// [B] Apple IIc Memory Expansion Card Reference Manual (1988) ch. 2: "The
// memory expansion card has a 20-bit address register and a 1-byte data
// register … the address register automatically increments after each
// access of the data register"; "RAM addressing": "an auto increment 20-bit
// address pointer". [B] RamFactor User's Manual v1.5 p. 45: load all three
// bytes "Unless, of course, you are sure of the previous contents" — advice
// that only means something if an address byte left unwritten keeps its
// CURRENT value. MAME's `m_wptr` latch (present since 2012) reloaded the
// other two bytes from the START of the last transfer instead (audit
// parite-a2memexp-2026-11-01 constat 1). NOT modelled, [F] for the 670-0024:
// the RamFactor manual's ripple carry on an address WRITE whose bit 7 falls
// ("Whenever the lower or middle address byte changes from a value with
// bit 7 = 1 to one with bit 7 = 0, the next higher byte is automatically
// incremented") — that page describes AE's clone, not the 670-0024, and the
// 341-0344A firmware formats identically either way (audit probe [1]). Two
// hints that Apple's part does it too: [B] the IIc card's Reference Manual
// p. 7 (page image), the pointer "must be loaded in the following order: low
// byte, middle byte, high byte", and [B] Apple IIc Technical Note #5 (1988,
// text), that card "is functionally identical to the card for the IIe".
// [E] A forum post (applefritter, "Apple II memory expansion card technical
// reference manual", 23 Jan 2023) gives the carry for Apple's card and says
// Apple's manuals mention it, naming none; it may repeat the RamFactor text.
// [D] GR8RAM.v @ 7e8b5ad (a clone) carries. Settled by, on a real card:
// $C0n0 = $80, $C0n1 = 0, $C0n2 = 0, $C0n0 = 0, then $C0n1 reads 1 or 0.
void SlinkyCard::deviceSelectWrite(uint8_t low4, uint8_t v)
{
    if (!regsEnabled_) return;
    low4 &= 0x0F;
    switch (low4) {
        case 0: case 1: case 2: {
            const unsigned shift = 8u * low4;
            liveptr_ = (liveptr_ & ~(0xFFu << shift)) | (static_cast<uint32_t>(v) << shift);
            publishPointer(liveptr_);
            break;
        }
        case 3:
            ram_[liveptr_ & kAddrMask] = v;
            ++liveptr_;
            publishPointer(liveptr_);
            break;
        default:
            regs_[low4] = v;
            break;
    }
}

// [C] Apple 341-0344A, slot pages 1..7 at +$100..+$700: +$19 loads X
// with $88+16*slot, then Y with $C0+slot. Each page addresses its own slot.
// a2memexp.cpp:238-247 @ mame0289 read_cnxx: `m_rom[offset + slotno() * 0x100]`.
uint8_t SlinkyCard::slotRomRead(uint8_t low8)
{
    regsEnabled_ = true;    // any $Cn00-page access wakes the registers
    uint8_t v = 0xFF;
    (void)peekSlotRom(low8, v);
    return v;
}

bool SlinkyCard::peekSlotRom(uint8_t low8, uint8_t& out) const
{
    if (!romLoaded_ || slot_ < 1 || slot_ > 7) return false;
    out = rom_[static_cast<std::size_t>(slot_) * 0x100 + low8];
    return true;
}

// [D] a2memexp.cpp:253-260 @ mame0289 read_c800: `m_rom[offset + 0x800]`.
uint8_t SlinkyCard::expansionRomRead(uint16_t offset)
{
    uint8_t v = 0xFF;
    (void)peekExpansionRom(offset, v);
    return v;
}

bool SlinkyCard::peekExpansionRom(uint16_t offset, uint8_t& out) const
{
    if (!romLoaded_) return false;
    out = rom_[0x800 + (offset & 0x7FF)];
    return true;
}

// [D] MAME save_item list (a2memexp.cpp:149-152 @ mame0289): regs, ram, wptr, liveptr.
// The `wptr` slot is kept in the blob for format stability; since the latch
// is gone it carries the pointer itself and is ignored on load.
// The RAM is written SPARSELY — only the 256-byte pages that differ from
// the power-on $FF fill — so an idle card costs ~30 bytes per rewind frame
// and a busy 1 MB RAM disk at most 1 MB + 2 bytes a page.
void SlinkyCard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    byteio::putU32(out, kSnapMagic);
    byteio::putU16(out, kSnapVersion);
    out.insert(out.end(), regs_.begin(), regs_.end());
    byteio::putU32(out, liveptr_);   // former wptr slot
    byteio::putU32(out, liveptr_);
    std::vector<uint16_t> pages;
    for (std::size_t p = 0; p < kPages; ++p) {
        const uint8_t* b = ram_.data() + p * 256;
        if (std::any_of(b, b + 256, [](uint8_t v) { return v != 0xFF; }))
            pages.push_back(static_cast<uint16_t>(p));
    }
    byteio::putU16(out, static_cast<uint16_t>(pages.size()));
    for (uint16_t p : pages) {
        byteio::putU16(out, p);
        out.insert(out.end(), ram_.begin() + p * 256, ram_.begin() + p * 256 + 256);
    }
    out.push_back(regsEnabled_ ? 1 : 0);   // v2
}

void SlinkyCard::appendReplayWitness(std::vector<uint8_t>& out) const
{
    out.insert(out.end(), regs_.begin(), regs_.end());
    byteio::putU32(out, liveptr_);
    out.push_back(regsEnabled_ ? 1 : 0);
    putReplayWitnessHash(out, ram_.data(), ram_.size());
}

void SlinkyCard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    // All or nothing: the whole blob is validated before anything is applied,
    // so a short, foreign or corrupt blob leaves the card untouched.
    constexpr std::size_t kHead = 4 + 2 + 16 + 4 + 4 + 2;
    if (!data || len < kHead) return;
    byteio::Reader r(data, len);
    if (r.u32() != kSnapMagic) return;
    const uint16_t version = r.u16();
    if (version != 1 && version != kSnapVersion) return;
    std::array<uint8_t, 16> regs{};
    for (auto& b : regs) b = r.u8();
    (void)r.u32();                   // former wptr slot (see append)
    const uint32_t live = r.u32();
    const std::size_t count = r.u16();
    if (count > kPages || len < kHead + count * 258) return;
    const uint8_t* body = data + kHead;
    for (std::size_t i = 0; i < count; ++i) {
        const unsigned p = body[i * 258] | (body[i * 258 + 1] << 8);
        if (p >= kPages) return;
    }
    // v2 appends the register-enable flag; a v1 blob predates it (on).
    bool enabled = true;
    if (version >= 2) {
        if (len < kHead + count * 258 + 1) return;
        enabled = data[kHead + count * 258] != 0;
    }
    regs_ = regs;
    liveptr_ = live;
    regsEnabled_ = enabled;
    std::fill(ram_.begin(), ram_.end(), 0xFF);
    for (std::size_t i = 0; i < count; ++i) {
        const uint8_t* e = body + i * 258;
        const unsigned p = e[0] | (e[1] << 8);
        std::copy(e + 2, e + 258, ram_.begin() + p * 256);
    }
}

} // namespace pom2
