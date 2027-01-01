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

// TranswarpCard — the Applied Engineering **TransWarp** accelerator (1986).
// Ported from [D] MAME `src/devices/bus/a2bus/transwarp.cpp` @ mame0289 (R. Belmont,
// BSD-3-Clause), with ONE deliberate structural divergence, explained below.
//
// ─── What the hardware is ────────────────────────────────────────────────
//
// A 65C02 running at 3.58 MHz on a card, plus its own 4 KB ROM. At power-up
// it takes the bus away from the Apple's own 6502 and runs the SAME program
// — it is not a coprocessor doing separate work, it is the machine's CPU
// relocated onto a faster clock. Everything else in the Apple still runs at
// 1 MHz, which is where all of its complications come from.
//
// [B] AE TransWarp User's Manual v1.1 pp. 2, 7 (page images) and Apple
// Assembly Line 6:6, March 1986 (B. Sander-Cederlof, "Review of Applied
// Engineering Transwarp", txbobsc.com/aal/1986/aal8603.html): the card also
// has 256 KB of its own RAM, which holds a copy of the Apple ROM
// ($D000-$FFFF) and stands in for main and, by AAL alone, the first two aux
// banks. POM2 keeps one memory and models what that arrangement costs: see
// "The 1 MHz cycles" below.
//
// ─── The divergence from MAME, and why ───────────────────────────────────
//
// MAME instantiates a SECOND `W65C02` on the card and has it DMA the Apple's
// bus for every access (`dma_r`/`dma_w` → `slot_dma_read`/`slot_dma_write`).
// It does that because a MAME a2bus card cannot retime the host CPU — the
// only way to make the machine run faster is to substitute a faster CPU.
//
// POM2 can retime the host CPU: the emulation worker's per-frame budget is
// `cyclesPerFrame`, and multiplying it IS running the 6502 faster. So this
// card publishes a multiplier (`cpuSpeedMultiplier`) and keeps the Apple's
// own `M6502`, which is closer to what the board does — same program, same
// memory, faster clock — and costs nothing on the hot path. The price is
// that the multiplier is SAMPLED at each CPU slice start, and a change of speed ends the slice (Memory::requestSliceEnd); see "When the speed is read" below for
// why that is exact in aggregate rather than merely close.
//
// The multiplier values are exact rationals, not fitted constants. [D] MAME
// `transwarp.cpp:172,221-228 @ mame0289` clocks the card's 65C02 from the
// slot 7M line (14.31818 / 2 MHz):
//
//     full acceleration = 7.159 / 2 = 3.579545 MHz    (MAME `clock() / 2`)
//     half acceleration = 7.159 / 4 = 1.789773 MHz    (MAME `clock() / 4`)
//     Apple II          = 14.31818 / 14 = 1.022727 MHz
//
// giving 14/4 = 3.5 and 14/8 = 1.75. [B] Manual v1.1 p. 5 Fig. 1 (page image)
// says "3.6 MHz" and "1.7 MHz". That is the clock, not the speed: [B] AAL 6:6,
// the refresh of the card's 256K RAM takes one whole 1 MHz cycle in every 16,
// so "in the time a normal Apple would execute 16 clock cycles, the full-speed
// Transwarp will execute 53 clock cycles" (52 whole ones in 15, and the slow
// one), and [A] "the very highest factor I
// could coax out of my board was about 3.3". kFullSpeed is that 53/16, as an
// average: POM2 does not place each refresh, nor the card's wait for it. [F] Half speed is the same count
// at 1.75, 26 + 1 in 16; no source gives or measures it. Settled by a counted loop
// against the VBL on a real card with block 1 switch 8 CLOSED.
// [A] The card takes its clock from the bus:
// the component side of a v1.4 board (photo, M6502::ncrDispatch) has no
// crystal and no oscillator. That it is 7M is MAME's reading, and the ratio's.
//
// [B] A documented limit POM2 does not reproduce: manual v1.1 p. 7 (OCR), "The
// TransWarp card must be deactivated before running CP/M software on Z-80 cards
// which do use the DMA bus". Here a SoftCard runs beside it.
//
// ─── Software interface ─────────────────────────────────────────────────
//
//   write $C074 = 0   full speed (per DSW1 bit 7)
//   write $C074 = 1   drop to 1 MHz
//   write $C074 = 3   halt the card's CPU, hand the bus back to the Apple's
//                     — the machine stays at 1 MHz until the next POWER-UP
//   write $C072       stop shadowing $F000-$FFFF with the card's ROM ([D]
//                     MAME dma_w transwarp.cpp:294-297, dma_r:273-276 @
//                     mame0289; [C] ROM v1.4 writes it at +$146, +$215 and
//                     +$2C6 — the manual does not mention it)
//
// [D] MAME `transwarp.cpp:14-18 @ mame0289` (the $C074 values). [B] AE
// TransWarp User's Manual v1.1 p. 7 "Software Control" (asimov
// documentation/hardware/ae/Transwarp Manual v1.1.pdf, page image): "The
// valid values which can be written to this location are 0, 1, or 3. A zero
// enables the maximum hardware default speed. A one will cause the TransWarp
// card to run at 1 MHz. Writing a three will disable the TransWarp card
// completely and pass processing control to the Apple's processor until the
// TransWarp is again activated by cold-booting the system." p. 6: "The only
// way to activate TransWarp is by powering-up, or "cold-booting", the
// computer." [B] AAL 6:6: after 3 "the motherboard processor will take over
// when you hit CTRL-RESET. In order to turn Transwarp back on, you have to
// turn the computer off and back on again with the power switch." [C] The
// v1.4 firmware is power-up only: it overwrites $1000-$1FFF and the language
// card and zeroes $03F4 (code at $1279 once copied), forcing a cold start.
// So a RESET leaves the card as it is (halt, shadow, $C072 passthrough) and
// only onPowerCycle — or a fresh plug — re-engages the shadow and clears the
// halt. [D] MAME reset_from_bus (transwarp.cpp:214-234 @ mame0289)
// re-enables on any reset, Ctrl-Reset included: POM2 diverges on purpose
// (until 2026-12-22 it followed MAME, and every Ctrl-Reset re-ran the
// firmware and cold-started the Apple). [F] How the Apple's own 6502 takes
// over when the card lets go (AAL: "when you hit CTRL-RESET") is not
// modelled: POM2's one CPU carries on at the next instruction.
//
// $C074 is CONSUMED by the card (MAME's `dma_w` returns before
// `slot_dma_write`), so it never reaches the Apple's paddle-reset latch;
// $C072 is snooped and passed through, so it rearms the paddles like any
// other $C07x access. That asymmetry is in the MAME source and is kept.
//
// There is deliberately NO way to detect the card by reading a register —
// MAME's header comment says so outright ("There's no way I can tell to
// detect it besides maybe measuring how many cycles between vblanks"). It
// has no slot ROM and no $C0nX window; it occupies a slot for power and bus
// access only.
//
// ─── The slowdowns ───────────────────────────────────────────────────────
//
// A card at 3.58 MHz talking to 1 MHz peripherals breaks their timing, so
// the board watches the bus and drops itself to 1 MHz around the accesses
// that care (MAME `hit_slot` / `hit_slot_joy`):
//
//   $C090-$C0FF   slot 1-7 device select  → 0.5 s at 1 MHz (kSlotSlowMicros)
//   $C100-$C7FF   slot 1-7 ROM window     → 0.5 s at 1 MHz
//   $C070         paddle strobe           → 11 × 257 µs (a full PREAD)
//
// per-slot, gated on DSW2. They are modelled because they are what the board
// does. The slot length is the board's (kSlotSlowMicros); until 2026-12-25 it
// was MAME's: [D] hit_slot (transwarp.cpp:338-351 @ mame0289) says of its
// 20 µs "should be more than enough", a guess. Neither the manual nor AAL
// mentions the paddle window, which is MAME's own reasoning: [F] whether the
// board has one, and its length; settled by timing a loop after one $C070
// read, all block 2 switches CLOSED but 8, on a real card.
// A //e's INTERNAL-ROM accesses to $C100-$C7FF do not open the window. [D]
// MAME's dma_r (transwarp.cpp:259-279 @ mame0289) sees every address the card
// drives, but for 20 µs; with the board's half second, 40-column text output
// ($C1xx-$C2xx) would hold at 1 MHz a //e set as [B] manual p. 5 Fig. 2 draws
// it (slots 2, 4, 6), where p. 3 promises "a very small effect on the overall
// TransWarp speed". [F] what the board's decoder does; settled by switch 2 of
// block 2 OPEN and a long 40-column listing timed against the VBL.
// The Disk II keeps its own real time under the card (setMachineCpuClock
// against setStandardClock), so the fast 6502 meets it that much more often.
// A change of speed acts from the next instruction: in the one that opens a
// window, the accesses after the first are not charged (§ below), 1.5 Apple
// cycles at most.
//
// ─── The 1 MHz cycles ───────────────────────────────────────────────────
//
// [B] AAL 6:6: "Reads from and writes to any address in the range $C000-$CFFF
// will slow down to 1 MHz for one cycle", and a write to $400-$BFF or
// $2000-$5FFF "is "written through" to the motherboard RAM" ([F] the aux bank
// too: the article says "any address"). [B] Manual v1.1 p. 7 (OCR): "The
// Apple's memory is used only for video display of text and graphics, which
// requires the 1 MHz rate." Reads there come from the card's RAM at full speed.
// slowBusCycle() gives what such a cycle costs in the card's own, and Memory
// lengthens the instruction by it (noteSlowBusCycle; screen writes reach it by
// the `writable[]` diversion, setScreenWriteThrough). Nothing is charged while
// the card runs at 1 MHz.
// The card waits for the Apple's next cycle to begin, then takes a whole one.
// No text says so; the speeds measured on real cards do. [A by report]
// ReActiveMicro, wiki.reactivemicro.com/Accelerator_Speeds, SpeedTest 2.2.2 on
// a //e, "AE TransWarp 3.6MHz", read 2027-01-01; stock time / card time:
//
//     test                      real    POM2   without the wait
//     memory write ($4000)      2.02x   2.06   2.21
//     direct text writes        1.72x   1.76   2.33
//     direct lo-res writes      2.31x   2.35   2.68
//     hi-res fill               2.73x   2.74   2.74
//     memory read               3.22x   3.31   3.31
//
// and [A] AAL 6:6 measured 2.0x on a loop storing into $800: 2.00 here. The
// wait is counted from the end of the last such access, in the card's own
// cycles (3.5 to an Apple cycle), not at the average speed: ten cycles between
// two stores fit in three of the Apple's (2.86), which the average (3.02)
// would miss by a hair and lose a whole one. [F] That $C000-$CFFF waits too: the same
// bus, but none of these tests shows it; settled by LDA $C000 in a loop with
// 0 to 3 NOPs, timed.
// Not modelled: RamWorks banks past the second. AAL: "usable but at
// "only" 1 MHz"; manual v1.1 p. 7 says all run fast. A third [B], A+ April 1989
// p. 24 (page image), gives the card "main memory and the first 64K bank" only;
// settled by the same loop run from bank 3.
//
// ─── When the speed is read ──────────────────────────────────────────────
//
// `cpuSpeedMultiplier()` is read at the start of each CPU slice, and every
// change of speed ends the slice at the instruction that makes it
// (Memory::requestSliceEnd, 2026-11-30): a window opens and closes on an
// instruction boundary. Before that it was sampled per 4096-cycle chunk
// (2026-09-09), and once per frame before that. Pinned by
// `transwarp_chunk_sampling`.
//
// ─── ROM shadow ──────────────────────────────────────────────────────────
//
// The board overlays $F000-$FFFF with its own 4 KB ROM until software writes
// $C072. [C] That ROM (roms/ae_transwarp_1.4.bin) is NOT a patched Monitor: it is
// the card's boot firmware, W65C02 code (STZ, BRA) with all three vectors at $F000.
// Disassembled (v1.4, and the v1.3 it grew from by $218 bytes): it tests RAM, copies
// itself to $1000 and runs there, writes $C072 to drop the overlay, reads
// the Apple ROM through the language-card switches ($C081/$C08B), checks
// it ($F800 must read 4A 08 20 — v1.3 looked for $DE $ED at $FFF8
// instead), points the IRQ vector ($FFFE) at $FFE0 and boots through the
// Apple's reset vector. A failure prints READ ROM / BANK SWITCH / RAM
// MEMORY / SLOT TIMEOUT ERR or ROM COPY FAILED (v1.4 only); the banner is
// "TRANSWARP TEST V1.4". Being 65C02 code, it only runs on a 65C02 — see
// `applyBusOwnership`. POM2 implements the overlay as a straight 4 KB swap in the
// ROM mirror (`Memory::loadRomBytes`), which is free at run time, keeping a
// copy of the displaced Apple ROM to put back.
//
// ROM-GATED: needs `roms/ae_transwarp_1.4.bin` (4096 bytes, CRC32
// afe37f55 — MAME `ROM_START(warprom)`), which the ROM catalogue downloads; the repository does not
// hold it. With no ROM the card plugs and accelerates normally and simply never shadows: the
// machine
// boots straight into the Apple ROM, without the card's power-on test.

#ifndef POM2_TRANSWARP_CARD_H
#define POM2_TRANSWARP_CARD_H

#include "CpuClock.h"
#include "SlotPeripheral.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

class Memory;

namespace pom2 {

class TranswarpCard : public SlotPeripheral
{
public:
    /// Cycles run per Apple cycle, refresh included — see the header.
    static constexpr double kFullSpeed = 53.0 / 16.0;
    static constexpr double kHalfSpeed = 27.0 / 16.0;

    /// [D] MAME INPUT_PORTS (transwarp.cpp:90-142 @ mame0289): DSW1 = $7F,
    /// DSW2 = $5F. A set bit is the switch CLOSED.
    ///  - DSW1 bits 0-6 = switch block 1: OPEN = a memory card in slot n
    ///    that uses the language-card bank switching ([B] Manual v1.1
    ///    pp. 3-5, page images). The real card needs it because it emulates
    ///    the language card in its own RAM; POM2, like MAME, has one memory
    ///    and does not read them. Bit 7 = block 1 switch 8: OPEN (0) full,
    ///    CLOSED (1) half speed.
    ///  - DSW2 bits 0-6 = block 2: whether each slot may run accelerated.
    ///    Bit 7 = block 2 switch 8: CLOSED (1) = default speed 1 MHz — the
    ///    card's 65C02 still runs the program ([B] Manual pp. 5-6; AAL 6:6).
    ///
    /// DSW2 bit 5 = 0 puts slot 6 (the Disk II) at stock speed. [B] Manual
    /// p. 3 and the sample configuration of Fig. 2 p. 5 recommend 1 MHz for
    /// a floppy controller, serial and clock cards; [F] the factory setting
    /// is not in the manual. A lead: ReactiveMicro's sheet for the v1.4 ROM (a
    /// reseller, not AE) says "Normally all switches are CLOSED" for 1-7.
    static constexpr uint8_t kDsw1Default = 0x7F;
    static constexpr uint8_t kDsw2Default = 0x5F;

    static constexpr uint8_t kDsw1HalfSpeed   = 0x80;
    static constexpr uint8_t kDsw2AccelOff    = 0x80;

    /// [B] AAL 6:6: "about 1/2 second after any access to either the slot ROM
    /// or the slot registers". [A] The v1.4 board photo agrees: beside pins
    /// 14-16 of its one 74LS123 sit a capacitor marked "10uF 16V" and a
    /// brown-green-yellow-gold resistor, 150 kohm 5 %. [B] The '123's data
    /// sheets give K x R x C: TI SDLS043 p. 8, K = 0.33 from 1 uF up, 0.495 s;
    /// Motorola 1983 p. 4-89 Fig. 4 (the maker on the photo), K about 0.28 at
    /// 10 uF, 0.42 s. Retriggerable: it runs from the LAST access. [F] That
    /// these two parts time this window is read from their place, the traces
    /// run under the chips; settled by timing a loop after one $C0E0 access.
    /// [C] The card's ROM v1.4 self-test (+$5CE) wants three whole fields
    /// (~50 ms) at 1 MHz after one $C0E0 read, else SLOT TIMEOUT ERR.
    /// [D] MAME (transwarp.cpp:347-348 @ mame0289) guesses 20 us.
    static constexpr int kSlotSlowMicros = 500000;
    /// [D] MAME `hit_slot_joy` (transwarp.cpp:353-363 @ mame0289): "PREAD
    /// main loop counts up to 11*256 uSec, add 1 to cover the setup".
    static constexpr int kJoySlowMicros  = 11 * 257;

    /// The dump the shadow needs, and what it must be.
    static constexpr const char* kRomPath  = "roms/ae_transwarp_1.4.bin";
    static constexpr std::size_t kRomSize  = 4096;

    explicit TranswarpCard(int slot);

    std::string_view name() const override { return "TransWarp (Applied Engineering)"; }
    bool peekDisplacedRom(uint16_t addr, uint8_t& out) const override
    {
        if (!shadowing_ || addr < 0xF000) return false;
        out = displaced_[addr - 0xF000];
        return true;
    }

    // ─── Configuration (the physical DIP blocks) ─────────────────────────
    void    setDsw1(uint8_t v) { dsw1_ = v; }
    void    setDsw2(uint8_t v) { dsw2_ = v; }
    uint8_t dsw1() const { return dsw1_; }
    uint8_t dsw2() const { return dsw2_; }

    /// Convenience over the two switches that users actually reach for.
    void setFullAcceleration(bool full);
    bool fullAcceleration() const { return (dsw1_ & kDsw1HalfSpeed) == 0; }
    void setAccelerationEnabled(bool on);
    bool accelerationEnabled() const { return (dsw2_ & kDsw2AccelOff) == 0; }
    /// Whether slot `s` (1..7) is allowed to run accelerated.
    void setSlotAccelerated(int s, bool on);
    bool slotAccelerated(int s) const;

    /// Adopt the card's own 4 KB ROM. Takes effect immediately if the card
    /// is already plugged and still shadowing. Returns false (and shadows
    /// nothing) unless `bytes.size() == kRomSize`.
    bool setRom(std::vector<uint8_t> bytes);
    const std::vector<uint8_t>& sessionRom() const { return rom_; }
    bool hasRom() const { return rom_.size() == kRomSize; }
    /// True while $F000-$FFFF is the card's ROM rather than the Apple's.
    bool shadowActive() const { return shadowing_; }

    /// The Memory whose $F000-$FFFF mirror the shadow swaps. Must be set
    /// before plugging for the shadow to engage; the accelerator itself
    /// works without it.
    void setMemory(Memory* m) { memory_ = m; }

    // ─── What the rest of the machine asks the card ──────────────────────
    double cpuSpeedMultiplier() const override;
    /// The card holds the bus from power-up until $C074 = 3 — also while it
    /// runs at 1 MHz ($C074 = 1, a slot or paddle window, DSW2 bit 7): slow
    /// is the card's 65C02 on a slower clock, not the socket CPU released.
    /// [B] AE TransWarp manual v1.1 "Software Control" (OCR): 1 = "run at
    /// 1 MHz", only 3 passes "processing control to the Apple's processor".
    /// [D] MAME transwarp.cpp @ mame0289, as the header reads it.
    bool holdsHostCpu() const override { return enabled_ && !halted_; }

    /// Bus snoop. Returns true when the card CONSUMED the access and the
    /// Apple must not also act on it — true only for a $C074 write, exactly
    /// as MAME's `dma_w` returns early there. Called from
    /// `Memory::softSwitchAccess` for $C070-$C07F and from `SlotBus` for the
    /// slot windows.
    bool snoopsBus() const override { return true; }
    bool busSnoop(uint16_t addr, bool isWrite, uint8_t value) override;

    int  slowBusCycle(uint64_t at) override;
    void advanceCycles(int cycles) override;
    /// The standard's clock (1 022 727 NTSC / 1 015 625 PAL): what a
    /// microsecond of a slow window is worth in 1 MHz cycles.
    void setStandardClock(double hz) override { if (hz > 0.0) standardHz_ = hz; }
    /// A fresh plug is a power-up (powerUp).
    void onPlug()   override;
    void onUnplug() override;
    /// The bus RESET: the card stays as it is — halted after $C074 = 3, its
    /// shadow released after $C072 — and only the slow window ends. [B]
    /// Manual v1.1 pp. 6-7, AAL 6:6, [C] the firmware (header § Software
    /// interface).
    void onReset()  override;
    /// Power off and on: the only thing that activates the card.
    void onPowerCycle() override { powerUp(); }
    void beforeMainRomReload() override;
    void afterMainRomReload()  override;

    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    void loadSnapshotState(const uint8_t* data, std::size_t len) override;

    /// Diagnostics for the UI / tests.
    bool     inOneMhzMode() const { return in1MHz_; }
    bool     cpuHalted()    const { return halted_; }
    bool     readsAppleRom() const { return readA2Rom_; }
    int      slowCyclesRemaining() const { return slowCycles_; }

    /// Load `kRomPath` (probing the usual relative bases) into a fresh card.
    /// Returns an empty string on success, or a human-readable reason the
    /// shadow will be inactive.
    std::string loadRomFromDisk();

private:
    /// Today's power-up: enabled, ROM shadow over $F000-$FFFF, full speed
    /// ([D] MAME reset_from_bus, transwarp.cpp:214-234 @ mame0289).
    void powerUp();
    void hitSlot(int slot);
    void hitJoystick();
    void engageShadow();
    void releaseShadow();
    /// What the host CPU and Memory do for the card while it holds the bus:
    /// a 65C02, and screen writes that go through at 1 MHz.
    void applyBusOwnership();

    uint8_t dsw1_ = kDsw1Default;
    uint8_t dsw2_ = kDsw2Default;

    // MAME's m_bEnabled / m_bReadA2ROM / m_bIn1MHzMode, plus the halt that
    // MAME expresses as INPUT_LINE_HALT + lower_slot_dma().
    bool enabled_   = true;
    bool readA2Rom_ = false;
    bool in1MHz_    = false;
    bool halted_    = false;

    // MAME's emu_timer, in CPU cycles instead of attotime: counted down by
    // advanceCycles, which is the only clock a slot card gets here.
    int slowCycles_ = 0;
    int stall16_ = 0;      // slowBusCycle: 16ths of a cycle left over, 0..15
    uint64_t lastSlowEnd_ = 0;   // the 6502 cycle its last 1 MHz access ended on
    double standardHz_ = POM2_CPU_CLOCK_HZ;   // setStandardClock; NTSC until told

    bool    shadowing_ = false;
    bool    reengageAfterReload_ = false;   // see beforeMainRomReload
    Memory* memory_    = nullptr;
    std::vector<uint8_t>            rom_;
    std::array<uint8_t, kRomSize>   displaced_{};   // the Apple ROM we cover
};

} // namespace pom2

#endif // POM2_TRANSWARP_CARD_H
