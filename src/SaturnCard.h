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

// SaturnCard — Saturn Systems 128K extended language card (later Titan):
// eight 16 KB language cards on one board, in any slot. Ported from [D] MAME
// `src/devices/bus/a2bus/ramcard128k.cpp` @ mame0289 (R. Belmont, BSD-3-Clause) and
// [D] izapple2's `cardSaturn.go` @ 9d8aafa5 (GPL-3.0), after the Saturn 128K manual.
//
//  - **DEVSEL $C0n0-$C0nF**, read or write, A2 picks the meaning:
//        A2 = 0 ($C0n0-3, $C0n8-B): a language-card switch, the Apple
//          card's rules — A0-A1 = 0/3 read RAM, 1/2 read ROM; A3 = 0 the
//          $D000 bank 2, 1 bank 1; write-enable needs two odd accesses in
//          a row, and unlike Apple's card a WRITE counts as one ("either
//          reading or writing to the location", Operations Manual p. 70;
//          "accessed twice", p. 72); an even access drops the pre-write
//          latch and write-enable. [D] MAME ramcard128k.cpp sets write-enable on
//          the first odd access since master ed5d66c1 (:94-97, 2026-10-28); at mame0289
//          (:79-85) it too wanted the same offset twice (m_last_offset). Saturn's own
//          RAM test refuses a card that wants reads only (VCF forum thread 69188).
//        A2 = 1: the 16 KB block — $C0n4-7 blocks 0-3, $C0nC-F blocks 4-7.
//  - **INH**: while it reads RAM the card takes $D000-$FFFF reads from
//    the ROM and the motherboard language card, while writes are enabled
//    it takes the writes (`Memory::LcInhibitor`); with neither, it is
//    invisible and the machine's own language card answers.
//  - **Power-up**: [B] Saturn Operations Manual p. 71, note * (page image):
//    ROM read, write protect, "and Bank 1 is selected" (block 0). [F] The 4K
//    bank: the * marks $C0N2 (bank A) and $C0NA (B) alike; POM2 takes A.
//    **Reset** changes nothing: a card reading RAM still reads RAM, so the
//    6502 takes its reset vector there. [A] Photos of a 1982 board, both
//    sides (mirrors.apple2.org.za, Interface Cards/Memory/Saturn systems
//    Saturn 128K RAM): slot pin 31 (RES') ends at one hole of the jumper P2,
//    which is open; two more boards (Rev B, and Titan's) show P2 open too.
//    [B] Saturn's 32K board had a switch for it (its manual pp. 59-60, page
//    images): "down", RESET gives the ROM back; "up", a card reading RAM
//    "will remain so". An owner's //e agrees (comp.sys.apple2, 3 June 2012,
//    "Saturn 128k Problems"): read LED lit, Ctrl-Reset dead, power cycle
//    needed, on a board its owner thought faulty. POM2 has no setting for a fitted P2. [D] MAME
//    reset_from_bus (ramcard128k.cpp:64-71 @ mame0289) applies the power-up
//    state, POM2's rule until 2026-12-25.

#ifndef POM2_SATURN_CARD_H
#define POM2_SATURN_CARD_H

#include "Memory.h"
#include "SlotPeripheral.h"

#include <cstdint>
#include <vector>

class SaturnCard : public SlotPeripheral, public Memory::LcInhibitor
{
public:
    static constexpr int kBlocks = 8;

    /// The bus whose INH line the card drives. Wire before plugging.
    void setMemory(Memory* mem) { mem_ = mem; }

    std::string_view name() const override { return "Saturn 128K"; }

    uint8_t deviceSelectRead(uint8_t low4) override { access(low4, false); return openBus(); }   // drives no data: the floating bus
    void    deviceSelectWrite(uint8_t low4, uint8_t) override { access(low4, true); }
    /// Seats / unseats the card on Memory's INH hook (SlotBus calls both on
    /// every plug, unplug and clear).
    void onPlug() override;
    void onUnplug() override;
    void onReset() override;
    /// RESET keeps the 128 KB; a power-off does not (unbatteried RAM, as the
    /// motherboard's language card that Memory::clearRam wipes).
    void onPowerCycle() override;

    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    void loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// Its switches and a digest of its 128 KB: the 6502 writes a bank under
    /// the ROM and reads it back later, where a replay must find the same.
    void appendReplayWitness(std::vector<uint8_t>& out) const override;

    // Memory::LcInhibitor
    bool    inhibitsRead() const override { return readRam_; }
    bool    inhibitsWrite() const override { return writeEnable_; }
    uint8_t inhRead(uint16_t addr) const override { return ram_[offset(addr)]; }
    void    inhWrite(uint16_t addr, uint8_t v) override { ram_[offset(addr)] = v; }

    // Test/debug hooks.
    int  block() const { return block_; }
    bool bank2() const { return bank2_; }

private:
    void access(uint8_t low4, bool isWrite);
    std::size_t offset(uint16_t addr) const
    {
        const std::size_t base = std::size_t(block_) * 0x4000;
        if (addr >= 0xE000) return base + 0x2000 + (addr - 0xE000);
        return base + (bank2_ ? 0x1000 : 0) + (addr - 0xD000);
    }
    void publish() { if (mem_ && mem_->lcInhibitor() == this) mem_->refreshLcInhibit(); }

    Memory* mem_ = nullptr;
    std::vector<uint8_t> ram_ = std::vector<uint8_t>(kBlocks * 0x4000, 0);
    bool readRam_     = false;
    bool writeEnable_ = false;
    bool prewrite_    = false;
    bool bank2_       = true;
    int  block_       = 0;
};

#endif // POM2_SATURN_CARD_H
