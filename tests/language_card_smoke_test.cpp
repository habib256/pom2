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

// Language Card smoke test — pins the 16 KB LC state machine ($C080-$C08F):
//   * ROM is visible by default
//   * $C080/$C088 read-enable RAM bank 2/1 in write-protected mode
//   * $C083/$C08B require the two-access prewrite latch before writes stick
//   * $C081 can write RAM while ROM stays visible
//   * $E000-$FFFF is shared between the two $D000-$DFFF banks
//
// Runs in IIe mode: the $C011 (RDBNK2) / $C012 (RDLCRAM) status registers
// used here to observe the state machine exist only on the IIe MMU. On a
// real II/II+ the whole $C010-$C01F page is the keyboard-strobe-clear
// mirror (MAME `apple2.cpp:548` maps $C010 with `.mirror(0xf)`) — POM2
// previously answered $C011/$C012 with IIe-style LC status on II+ too,
// which this test used to pin. The $C08x state machine itself is identical
// on both machine classes (same MAME `lc_update` port).
//
// RESET. This header holds the source for the state a reset leaves; the
// code comments point here (Memory.cpp resetSoftSwitches, MemoryCpuView.cpp,
// DEV.md § Memory).
// [B] Sather, *Understanding the Apple IIe* (1985), page images read
// (archive.org Understanding_the_Apple_IIe, leaves 128-129):
//   p. 5-23, item 4: "When a system reset occurs, all MMU soft switches are
//   reset (turned off). High RAM is disabled for reading and enabled for
//   writing. PRE-WRITE is reset, and bank 2 is selected." Same page: "Bank 2
//   is the primary bank. It is selected by system resets".
//   p. 5-24: "the 16K RAM card does not respond to system resets. It is set
//   to read disable, write enable bank 2 at power up, and from that point can
//   only be reconfigured by program control. High RAM in the Apple IIe is set
//   to read disable, write enable bank 2 by any system reset, not just the
//   one that occurs at power up."
// So: a //e takes ROM-read / write-enabled / bank 2 / no prewrite on EVERY
// reset; a ][/][+ Language Card takes it at power-up only, and its warm
// reset (Memory::resetSoftSwitchesWarm) leaves the card alone.
// [D] MAME apple2e.cpp:1239-1242 (machine_reset) and :1450-1453 (reset_w)
// @ mame0289 agree for the //e. MAME ramcard16k.cpp:57-63 @ mame0289 powers
// the ][+ card up in BANK 1 (`m_dxxx_bank = 0`): against Sather, not followed.

#include "M6502.h"
#include "Memory.h"

#include <cassert>
#include <cstdio>

int main()
{
    Memory mem;
    mem.setIIEMode(true);
    const uint8_t romBytes[] = { 0xD0, 0xE0 };
    assert(mem.loadRomBytes(&romBytes[0], 1, 0xD000));
    assert(mem.loadRomBytes(&romBytes[1], 1, 0xE000));

    // Default after construction/reset: ROM visible, LC writes protected.
    assert(mem.memRead(0xD000) == 0xD0);
    assert(mem.memRead(0xE000) == 0xE0);
    assert(mem.memRead(0xC012) == 0x00);

    // One $C083 access selects RAM bank 2 for reads but does not enable writes.
    (void)mem.memRead(0xC083);
    mem.memWrite(0xD000, 0x22);
    assert(mem.memRead(0xD000) == 0x00);

    // Second consecutive write-enable access arms writes.
    (void)mem.memRead(0xC083);
    mem.memWrite(0xD000, 0x22);
    assert(mem.memRead(0xD000) == 0x22);
    assert(mem.memRead(0xC011) == 0x80); // bank 2 selected
    assert(mem.memRead(0xC012) == 0x80); // RAM visible

    // Bank 1 is a separate 4 KB window at $D000-$DFFF.
    (void)mem.memRead(0xC08B);
    (void)mem.memRead(0xC08B);
    mem.memWrite(0xD000, 0x11);
    assert(mem.memRead(0xD000) == 0x11);
    assert(mem.memRead(0xC011) == 0x00); // bank 1 selected

    (void)mem.memRead(0xC083);
    assert(mem.memRead(0xD000) == 0x22);

    // $E000-$FFFF is shared high LC RAM, not duplicated per bank.
    mem.memWrite(0xE000, 0xEE);
    assert(mem.memRead(0xE000) == 0xEE);
    (void)mem.memRead(0xC08B);
    assert(mem.memRead(0xE000) == 0xEE);

    // $C081 write-only mode: reads come from ROM, writes still target LC RAM.
    (void)mem.memRead(0xC081);
    (void)mem.memRead(0xC081);
    assert(mem.memRead(0xD000) == 0xD0);
    mem.memWrite(0xD000, 0x44);
    (void)mem.memRead(0xC080);
    assert(mem.memRead(0xD000) == 0x44);

    // ROM-only switches protect the LC again.
    (void)mem.memRead(0xC082);
    assert(mem.memRead(0xD000) == 0xD0);
    mem.memWrite(0xD000, 0x99);
    (void)mem.memRead(0xC080);
    assert(mem.memRead(0xD000) == 0x44);

    // ── II+ machine class: same $C08x state machine, observed through
    // ROM/RAM visibility only — $C011/$C012 are the keyboard-strobe
    // mirror on II/II+, so the IIe status registers used above don't
    // exist there. Keeps the II+ LC path pinned end-to-end (the IIe-mode
    // switch above would otherwise leave it covered by zero tests).
    {
        Memory m2;   // default = II/II+ mode
        const uint8_t romBytes2[] = { 0xD0, 0xE0 };
        assert(m2.loadRomBytes(&romBytes2[0], 1, 0xD000));
        assert(m2.loadRomBytes(&romBytes2[1], 1, 0xE000));
        assert(m2.memRead(0xD000) == 0xD0);   // ROM by default
        (void)m2.memRead(0xC083);             // 1st: read-RAM bank 2, no write
        m2.memWrite(0xD000, 0x22);
        assert(m2.memRead(0xD000) == 0x00);   // prewrite not armed
        (void)m2.memRead(0xC083);             // 2nd consecutive: writes armed
        m2.memWrite(0xD000, 0x22);
        assert(m2.memRead(0xD000) == 0x22);
        (void)m2.memRead(0xC08B);             // bank 1, double access
        (void)m2.memRead(0xC08B);
        m2.memWrite(0xD000, 0x11);
        assert(m2.memRead(0xD000) == 0x11);   // bank 1 is a separate window
        (void)m2.memRead(0xC083);
        assert(m2.memRead(0xD000) == 0x22);   // bank 2 contents retained
        (void)m2.memRead(0xC082);
        assert(m2.memRead(0xD000) == 0xD0);   // ROM-only protects again
        std::printf("Language Card II+ machine class: OK\n");
    }

    // ── RESET (Sather UTAIIe pp. 5-23/5-24, header above) ───────────────
    {
        // //e: any reset → ROM read, bank 2, writes enabled, prewrite off.
        Memory m3;
        m3.setIIEMode(true);
        const uint8_t rb[] = { 0xD0 };
        assert(m3.loadRomBytes(&rb[0], 1, 0xD000));
        (void)m3.memRead(0xC088);                 // RAM read, bank 1, writes off
        assert(m3.memRead(0xC011) == 0x00 && m3.memRead(0xC012) == 0x80);
        m3.resetSoftSwitches(/*warm=*/true);      // the reset key
        assert(m3.memRead(0xC011) == 0x80);       // bank 2
        assert(m3.memRead(0xC012) == 0x00);       // ROM read
        assert(m3.memRead(0xD000) == 0xD0);
        m3.memWrite(0xD000, 0x5A);                // write-enabled at once
        (void)m3.memRead(0xC080);                 // read RAM bank 2
        assert(m3.memRead(0xD000) == 0x5A);
        // An even access turns the reset's write-enable off (Table 5.5).
        (void)m3.memRead(0xC082);
        m3.memWrite(0xD000, 0x66);
        (void)m3.memRead(0xC080);
        assert(m3.memRead(0xD000) == 0x5A);

        // ][/][+: the 16K card ignores RESET — the warm path keeps it.
        Memory m4;
        assert(m4.loadRomBytes(&rb[0], 1, 0xD000));
        m4.resetSoftSwitches(/*warm=*/false);     // power-up state
        m4.memWrite(0xD000, 0x77);                // power-up: write-enabled bank 2
        (void)m4.memRead(0xC088);                 // RAM read, bank 1, writes off
        m4.memWrite(0xD000, 0x11);                // dropped
        m4.resetSoftSwitchesWarm();               // the reset key
        assert(m4.memRead(0xD000) != 0xD0);       // still RAM, not ROM
        (void)m4.memRead(0xC080);                 // bank 2 RAM
        assert(m4.memRead(0xD000) == 0x77);
        std::printf("Language Card reset state: OK\n");
    }

    // ── The prewrite counts the CPU's own bus cycles ────────────────────
    // INC abs reads twice on a 65C02 (R R W) and once on an NMOS 6502
    // (R W W); INC abs,X reads the operand twice on both (the indexing cycle
    // first, and at $C083 + 0 it falls on $C083). One LDA is one read; STA
    // abs,X reads once, then its write clears the prewrite.
    {
        struct Case { const char* what; uint8_t op; M6502::CpuMode mode; bool enables; };
        constexpr auto kNmos = M6502::CpuMode::NMOS;
        constexpr auto kCmos = M6502::CpuMode::CMOS;
        const Case cases[] = {
            { "INC $C083, 65C02",   0xEE, kCmos, true  },
            { "INC $C083, NMOS",    0xEE, kNmos, false },
            { "INC $C083,X, 65C02", 0xFE, kCmos, true  },
            { "INC $C083,X, NMOS",  0xFE, kNmos, true  },
            { "LDA $C083, 65C02",   0xAD, kCmos, false },
            { "LDA $C083, NMOS",    0xAD, kNmos, false },
            { "STA $C083,X, 65C02", 0x9D, kCmos, false },
            { "STA $C083,X, NMOS",  0x9D, kNmos, false },
        };
        for (const Case& c : cases) {
            Memory m;
            M6502  cpu(&m);
            m.setCpu(&cpu);
            cpu.setCpuMode(c.mode);
            cpu.hardReset();
            (void)m.memRead(0xC080);              // read RAM bank 2, writes off
            const uint8_t before = m.memRead(0xD000);
            const uint8_t prog[] = { 0xA2, 0x00, c.op, 0x83, 0xC0 };
            for (unsigned i = 0; i < sizeof prog; ++i)
                m.memWrite(static_cast<uint16_t>(0x300 + i), prog[i]);
            cpu.setProgramCounter(0x300);
            cpu.step();
            cpu.step();
            assert(cpu.getProgramCounter() == 0x305);
            const auto probe = static_cast<uint8_t>(before ^ 0x5A);
            m.memWrite(0xD000, probe);
            const bool enabled = m.memRead(0xD000) == probe;
            if (enabled != c.enables)
                std::fprintf(stderr, "%s: LC writes %s\n", c.what, enabled ? "enabled" : "off");
            assert(enabled == c.enables);
        }
        std::printf("Language Card prewrite by CPU instruction: OK\n");
    }

    std::printf("Language Card smoke: OK\n");
    return 0;
}
