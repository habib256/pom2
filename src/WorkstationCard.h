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

// WorkstationCard — the Apple II Workstation Card, the board that put a IIe
// on LocalTalk so it could netboot from an AppleShare server and reach the
// LaserWriters on the same net.
//
// IT IS A COPROCESSOR, NOT A ROM CARD. That is the whole reason this file
// looks nothing like GrapplerCard. On board: a **65C02 of its own** (clocked
// from the bus Q3, twice Φ0 — `kCardCyclesPerBusCycle`), 28 KiB
// of its own RAM, a **Zilog 8530 SCC** doing LocalTalk's SDLC, an interval
// timer, and 64 KiB of ROM banked into a 32 KiB window. The Apple II never
// executes that firmware; it talks to the card through a shared RAM page and
// a handful of `$C0nX` strobes. So POM2 runs a second `M6502` here, over the
// card's own address space, through `Memory::ForeignBus`.
//
// [C] EVERY LINE OF THE MAP BELOW WAS READ OUT OF 341-0358-A, then confirmed by
// running the firmware — the derivation is in `docs/printer_plan_2.md` § 5.2
// and pinned by `scc8530_workstation_firmware`. It is written here as the
// card's specification, with the evidence, because there is no MAME oracle
// for this board: MAME has no Workstation Card at all.
//
//   $0000-$6FFF  RAM (28 KiB: [C] the larger of the two populations the ROM
//                accepts; the traced board has 2 x 8 KB, [A] sheet 2). The reset routine sizes it by writing
//                $40 $41 $42 $43 to $0000/$2000/$4000/$6000 and reading
//                them back — the classic aliasing probe.
//   $0200-$02FF  ...of which this page is ALSO what the Apple II sees at
//                $Cn00 (see below).
//   $7000        U15, the 74HCT175 ([A] trace, [C] below): bit 0 lets MA13 reach
//                the SRAMs, bit 1 lets the ASIC drive ROM A15, bits 2-3 light the
//                red and green LEDs. The POST writes $03, $0B, $0F, $07; $04 halted.
//   $7200        An input. `$DBCC: LDY $7200` keeps it and what changed ($59/$5A);
//                five callers ($9303, $9320, $935A, $DAC8, $F3D0), $9320 drops it at once. The `$2A` run before
//                it is text ("*"), not `ROL`s. [A] markadev trace @ c36f316b: only
//                ASIC U11, or the host's data bus through U17, can answer it.
//                [F] Which, and with what: read it on a real card.
//   $7500-$7503  Zilog 8530 SCC, wired A1 = A//B and A0 = D//C (MAME's
//                `ab_dc` ordering). `$EE14: LDA #$03 / STA $7502 /
//                LDA $7502` polls RR3, which exists in channel A only.
//   $7800-$7900  Eight-bit read/write latches; the POST checks the readback.
//   $7A00        The card page the Apple II sees at $Cn00, five bits (`#$1F`,
//                $F131-$F139). [C] $02 at rest; the RAM test copies pages 0-2 to
//                $0300-$05FF and writes 5 meanwhile (file $072C-$0770, $090C).
//   $7B00        Latch, plus the interval timer: **bit 6 reads as the timer
//                interrupt flag** and writing bit 0 = 1 acknowledges it
//                (`$EDBD: BIT $7B00 / BVC` … `LDA #$01 / TRB / TSB`).
//                [C] Bit 2 asks for an interrupt on the Apple II (updateHostIrq).
//   $7C00        **ROM bank select**, bit 1 picking the 32 KiB half. Proved
//                by the trampoline the firmware relocates into RAM at
//                $42D1: `LDA $40BB / STA $7C00 / JSR $CC32 / LDA $029A /
//                STA $7C00` — a far call that has to switch the ROM out
//                from under itself, which is exactly why it lives in RAM.
//   $8000-$FFFF  ROM, 32 KiB window over the 64 KiB dump. The power-on half
//                is the upper one (its vector table at file $FFFA gives
//                RESET $C000, and $C000 is the RAM-sizing probe).
//
// THE APPLE II SIDE.
//
//   $Cn00-$CnFF  A read/write **window onto the card's RAM page $0200**, not
//                a ROM page. Its published layout, read off a running card:
//                entry points from `$Cn14` (each `LDY #cmd` then a branch to
//                the common body at `$Cn36`), the node address at `$CnF0`,
//                and **`ATLK` at `$CnF9-$CnFC`** — the signature guest
//                software identified the card by. The page has two states.
//                [C] From the ROM copy it carries no Pascal 1.1 ID ($Cn0B = $2A).
//                Then $C4D0 copies 20 bytes from $C4BC over $Cn00-$Cn13:
//                $Cn05 = $38, $Cn07 = $18, $Cn0B = $01, $Cn0C = $31, entries
//                $Cn0D-$Cn10 = $9D $A3 $24 $1E (init, read, write, status), and
//                $Cn01 = $98, no longer bootable. $DAA2-$DAC2 does it after a
//                delay or at the first host call: 4.0 s after power-on in POM2.
//                [B] AppleTalk Technical Note #6 (July 1989) speaks of these
//                Pascal STATUS and WRITE calls. As first copied it opens with the
//                ProDOS / autostart boot signature in the `LDY #` idiom
//                (`A0 20 A0 00 A0 03 A0 3C`: $Cn01 = $20, $Cn03 = $00,
//                $Cn05 = $03, $Cn07 = $3C), so the //e scan and ProDOS see
//                a bootable slot — the network boot. Checked against the
//                dump 2026-10-21 (Apple II Technical Notes AppleTalk #4/#6
//                describe the card; an earlier comment here said it carried
//                no block-device signature). The driver proves it: the $Cn00 code sets
//                `$FB/$FC` to $Cn00 and then does `STA ($FB),Y` — it writes
//                into its own firmware page. What the host reads there is
//                what the card put there, copied out of ROM at boot
//                (`$C0DA: LDX #$E3 / LDA $C3D9,X / STA $01FF,X`, i.e. ROM
//                $C3DA-$C4BC into RAM $0200-$02E2). The correspondence is
//                checkable: the driver reads `$Cn9A` and the card's own
//                code uses `$029A`.
//   $C800-$CBFF  [C] A 1 KB window on the card's memory, read and write. The
//                host picks the page: $C0n0 = card address >> 10 (`windowAddress`).
//   $CC00-$CFFF  ROM from file $C800 (the page's `JMP $CC00`). The
//                $Cn00 page enters it with `JMP $CC00` after the usual
//                `STA $07F8` / `LDX $CFFF` dance.
//   $C0n0-$C0nF  Write registers in ASIC U11; every access is recorded by
//                `hostStrobeLog()`, reads answer $FF ([F]). $C0n0: the window
//                page above; the host hands it $71 on entry, $50 to reach the
//                card's variables, $40 on the way out, and the byte the card
//                left at `$CnEA` before a block move (`$CnB7`). $C0n1: only
//                ever $71, so $CC00 stays where it is. $C0nF: the card's ROM
//                bank (`$029A`: 0 with 28 KB, 4 with 16 KB), once with bit 4 set and
//                then clear ($CE6F-$CE76): [C] the acknowledge of the card's interrupt to
//                the host, in the routine behind $Cn19. [F] Bit 6 of
//                $C0n0; settled by: a logic analyser on U11 during a driver
//                call. Until 2026-12-25 none of them had an effect here.
//
// THE HANDSHAKE, as far as it is decoded. Read this before touching
// `deviceSelectWrite`; it is the difference between finishing the card and
// guessing at it.
//
//   * **Detection.** [B] AppleTalk Technical Note #1 (rev. March 1990): "the
//     ATLK ROM signature is no longer used"; programs issue MLI call $42,
//     GetInfo. [C] Older ones scan slots for `ATLK` at `$CnF9-$CnFC`
//     and then reads `$CnFD` as a version byte — $01 or $02. `ATINIT` does
//     exactly that at its `$31B4`. POM2's card passes.
//   * **The driver entry is `$Cn14`**, called ProDOS-MLI style:
//     `JSR $Cn14 / .BYTE command / .WORD parameter-block`. ATINIT's first
//     call is command **$42**. (The entry table starts at `$Cn14` and each
//     entry loads its own command into Y before branching to the common
//     body at `$Cn36`.)
//   * **The two CPUs rendezvous by rewriting code the other is executing.**
//     This is the part that looks impossible until you see it: the host
//     spins inside the shared page on `$Cn89: 18 90 EB` — `CLC` then a
//     branch back — and the CARD releases it by writing `$38` (`SEC`) into
//     `$0289`, so the branch stops being taken and the host falls through
//     to `$Cn8C: JMP $CC00`. The mirror image runs at `$02A9`: the card
//     writes `$38` there and then waits (`$D577-$D583`) until it reads
//     `$18`, which is the `CLC` opcode of the host's own spin loop.
//   * **`$02EE` is the request byte** (`$CnEE` to the host). The card polls
//     it from its idle loop (`$DAB2: JSR $D016`):
//         $D016: LDA $02EE / BMI      ; bit 7 = the host wants service
//         $D021: BIT $02EE / BVC $D021 ; then WAIT for bit 6
//         $D031: STZ $02EE            ; consume it
//         $D034: AND #$0F             ; low nibble = the command
//         $D045: LDA $02DB / CMP #$42 ; ...and $42 is ATINIT's call
//   * **The card steers the host by PATCHING the host's code.** This is the
//     part that makes the page make sense. Scanning every absolute write the
//     card firmware makes into `$02xx`: it writes `$CnBB`/`$CnBC` fourteen
//     times each — those are the operand bytes of the host's
//     `$CnBA: JMP $Cn95` — and `$CnC3`/`$CnC6` four times and `$CnC4`/`$CnC7` twice each, which are
//     the address operands of the host's block-move loop `$CnC2: LDA $FFFF,X / STA $FFFF,X`
//     (shipped with `FF FF` placeholders).
//     So the card decides where the host jumps and what it copies, by
//     rewriting the instructions before releasing it.
//   * **Data slots.** The card writes `$CnEA` (the byte the host then hands
//     back through `$C080,X`), `$CnE8`, `$CnEC`, `$CnED`, `$CnE6`; it reads
//     `$CnDB` (the command — `$42` for ATINIT), `$CnDC`/`$CnDD` (the
//     parameter-block pointer the host wrote), `$CnE4`, `$CnE9`, `$CnF1`.
//     A card-to-host byte stream looks like `STA $02EA / LDA #$38 /
//     STA $02A9` — put the byte, then release the host's spin.
//   * **`$0289` is written exactly once in the whole firmware** (`$D01E`),
//     and never restored to `$18`. So the first rendezvous is a one-shot per
//     transaction, not a repeating gate — which is why a host that keeps
//     re-entering the page is a symptom of the transaction never completing,
//     not of a missing restore.
//   * **Bit 6 of `$02EE` was a red herring, and the story is worth
//     keeping.** The card waits on `BIT $02EE / BVC` for a bit the host's
//     page code never writes, which looked like proof that the `$C08x`
//     strobe must set it. Wiring that did move the card one step further —
//     which made it look righter still. It was not: the real fault was the
//     `$C800-$CFFF` window being based $400 too high, so the host's
//     `JMP $CC00` landed on a block-copy loop instead of the driver
//     prologue. With the base corrected the call returned **with no strobe
//     modelling at all** — and with error $88, unread until 2026-12-25: the
//     block had never crossed ($C0n0). The lesson: a change that moves a
//     stuck system one step is not evidence that it is correct.
//
// WHAT THIS COSTS. The card runs a second 6502 at Q3, twice the Apple II's
// Φ0 (see `kCardCyclesPerBusCycle`), so plugging it roughly triples the
// emulation work of the CPU side: two card cycles per host cycle. That is
// what a coprocessor card is; it is not a defect to optimise away.

#ifndef POM2_WORKSTATION_CARD_H
#define POM2_WORKSTATION_CARD_H

#include "M6502.h"
#include "Memory.h"
#include "Scc8530Device.h"
#include "SlotPeripheral.h"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace pom2 {

class WorkstationCard : public SlotPeripheral
{
public:
    // No sessionReplacementReady() override (2026-11-29): the card holds no
    // host worker and no host link (POM2 attaches no LocalTalk network), so
    // a session load may replace it under the lock like any card.
    /// The card's crystal, derived rather than assumed: the firmware ends up
    /// with WR12/WR13 = 6 and WR4's x1 clock, and 3686400 / (6 + 2) / 2 is
    /// exactly 230400 — the LocalTalk bit rate. [A] markadev AppleII-RevEng
    /// `Apple-II-Workstation-Card/Schematic.pdf` @ c36f316b (a trace of a
    /// real 820-0204-B), sheet 1: Y1 at the SCC is labelled "3.6864 MHz"
    /// (read from the PDF's text by the bug hunt of 2026-12-17). Y1 sits on
    /// the SCC's /RTxCA and /SYNCA, and /RTxCB is tied to /SYNCA, so it is
    /// the /RTxC clock of BOTH channels.
    ///
    /// It is NOT the SCC's PCLK, though POM2 passes it as one. [A] The same
    /// trace, read from its KiCad source (`scc_and_memories.kicad_sch` @
    /// c36f316b, netlisted 2026-12-17): PCLK (U1 pin 20) is the card CPU's
    /// Φ2 output (U10 pin 39), ~2.04 MHz. Kept at 3.6864 MHz as a stand-in
    /// because it is also the UNIT `Scc8530Device::tick` counts in, and
    /// because PCLK sets no rate this firmware uses: [C] every WR14 it
    /// writes (POST `$71`, final `$41`) has bit 1 = 0, the baud-rate
    /// generator taking /RTxC. [B] Zilog Z85C30 CPS DC-4158-02 (8.5 MHz
    /// grade): TcPC 118-4000 ns, so the real 2.04 MHz PCLK is legal.
    static constexpr uint32_t kSccClockHz = 3686400;
    /// Card-CPU cycles per Apple II bus (Φ0) cycle. [A] markadev
    /// AppleII-RevEng @ c36f316b, the 820-0204-B trace read from its KiCad
    /// source: edge pin 37 (Q3) → U2 7405 open-collector inverter (pull-up
    /// R12 680 Ω) → U10 G65SC02P-3 pin 37 (Φ0IN); the ASIC U11 also sits on
    /// that net (pins 22/23, "~Q3"). [B] Apple IIe Technical Reference
    /// Manual Table 7-5 (archive.org djvu text — OCR, page image not read):
    /// Q3 is an "Intermediate timing signal, 2.045 MHz with asymmetrical
    /// duty cycle". [C] 341-0358-A agrees: its LocalTalk transmit loop
    /// (`$DE3E-$DE54` + `$DE95-$DEAD`) takes 61 card cycles a byte against
    /// a 34.7 µs byte and a one-byte transmit buffer, so it underruns below
    /// ~1.76 MHz — at Φ0 a real card could not send an LLAP data frame.
    /// Until 2026-12-17 POM2 ran the card at Φ0 (one for one).
    static constexpr uint64_t kCardCyclesPerBusCycle = 2;
    /// Extra card cycles each access to the SCC (`$7500-$75FF`) costs.
    /// [F] The size and the mechanism are unknown: the trace gives the ASIC
    /// a wait line to the card CPU (U11 pin 70 LRDY → U10 pin 2 RDY, RP1
    /// 3.3 kΩ pull-up) and puts it on the Φ0IN net, but what the gate array
    /// does with them is inside it. [C] The firmware brackets it to 1..4:
    /// with none, the POST's SCC loopback (`$EFFF-$F09E`, 8000 polls of 31
    /// cycles against 255 characters at 19200 baud) closes only below about
    /// 1.99 × Φ0 on NTSC, so at Q3 a POST Apple shipped would fail on every
    /// US card (POM2's did, halting at `$C174`); with more than 4 the
    /// transmit loop above (61 + 2w cycles a byte) underruns at 2.04 MHz.
    /// 1 is the smallest value that passes, and gives the firmware's back-off
    /// slot (`$DF36-$DF43`, 188 + 14w cycles) 98.8 us, 91.9 without and 105.6
    /// with 2, for the 100 us of [B] Inside AppleTalk 2nd ed. p. B-3 (page
    /// image): an indication, not a proof. Settled by: a logic analyser on
    /// U10 pins 2 (RDY) and 37 (Φ0IN) and the Z85C30's /RD and /WR (U1 pins
    /// 36 and 35) during the POST on a real card.
    static constexpr int kSccAccessWaitCycles = 1;
    /// The wait above, settable so `workstation_card_smoke` can show why it
    /// exists (a card without it fails its POST). Nothing else calls it.
    void setSccAccessWaitCycles(int cycles) { sccWait_ = cycles < 0 ? 0 : cycles; }
    /// The largest card-CPU debt the card ever carries (`cpuDebt_`), and the
    /// bound a rewind frame's and a session's pacing are checked against.
    static constexpr int kMaxCpuDebt = 64;
    /// Size of the dump the card needs.
    static constexpr std::size_t kRomBytes = 0x10000;
    /// Card RAM, $0000-$6FFF.
    static constexpr std::size_t kRamBytes = 0x7000;
    /// Where the Apple II's $Cn00 window lands in that RAM.
    static constexpr uint16_t kSharedPage = 0x0200;
    /// Where the host's `$C800` would fall in the dump; only its upper half,
    /// `$CC00-$CFFF`, is always there (the lower one is paged, `windowAddress`).
    /// Determined by experiment, not by reading: with the card plugged and a
    /// `JSR $Cn14 / .BYTE $42 / .WORD block` call driven at it, **0xC400 is
    /// the only base at which the transaction completes** — the host returns
    /// past its inline parameters, `$CnDB` receives the command byte and
    /// both semaphores come back to rest. Nine candidates were swept
    /// (0xC000, 0xC200, 0xC3DA, 0xC400, 0xC4BD, 0xC4DA, 0xC600, 0xC800,
    /// 0xCC00); the other eight deadlock. The host enters
    /// this window at `$CC00` (file 0xC800), where the prologue
    /// `CLD / PHP / SEI / LDA #$50 / STA $C080,X` lives.
    static constexpr std::size_t kExpansionRomOffset = 0xC400;

    explicit WorkstationCard(int slot);
    ~WorkstationCard() override;

    WorkstationCard(const WorkstationCard&) = delete;
    WorkstationCard& operator=(const WorkstationCard&) = delete;

    /// Load the 64 KiB firmware (Apple 341-0358-A). Returns false — and
    /// leaves the card inert — if the file is missing or the wrong size.
    /// Without it the card CPU has nothing to run, so `plug` sites should
    /// treat a false return as "do not plug".
    bool loadRom(const std::string& path);
    /// The same from memory — what a session rebuilds the card from, with no
    /// roms/ folder (SessionCardsCpu.cpp). False unless exactly 64 KiB.
    bool installRom(std::vector<uint8_t> image);
    bool romLoaded() const { return romLoaded_; }
    const std::vector<uint8_t>& rom() const { return rom_; }
    uint64_t cpuClockHz() const { return cpuClockHz_; }
    uint64_t standardClockHz() const { return standardClockHz_; }

    /// What the rewind blob leaves out and a session's exact resume needs:
    /// the card CPU's debt against the next slice (`cpuDebt_`), the host →
    /// card clock remainder (`cardAcc_`) and the card bus's own cycle
    /// counter. SessionCardsCpu.cpp; apply AFTER loadSnapshotState. A rewind
    /// frame carries the same three beside the blob, and the CPU's pending
    /// interrupt decision (appendReplayPacing).
    struct SessionPacing { int cpuDebt = 0; uint64_t cardAcc = 0; uint64_t cardCycles = 0; };
    SessionPacing sessionPacing() const
    {
        return { cpuDebt_, cardAcc_, cardMem_ ? cardMem_->getCycleCounter() : 0 };
    }
    /// The interrupt decision its CPU made before a CLI, SEI or PLP changed I
    /// (bits 0-1, M6502::IrqPoll) and whether it stands right after a one-cycle
    /// NOP (bit 2). 0 almost always. A rewind frame's pacing carries it, a
    /// session its WSKPOLL section; set it last, after the cycle counter.
    uint8_t interruptDecision() const;
    bool setInterruptDecision(uint8_t decision);   ///< false: no such value
    void setSessionPacing(const SessionPacing& p)
    {
        cpuDebt_ = p.cpuDebt; cardAcc_ = p.cardAcc;
        if (cardMem_) cardMem_->setCycleCounter(p.cardCycles);
    }

    // ─── SlotPeripheral ──────────────────────────────────────────────────
    std::string_view name() const override { return "Apple II Workstation Card"; }
    int getSlot() const { return slot_; }

    uint8_t deviceSelectRead (uint8_t low4) override;
    void    deviceSelectWrite(uint8_t low4, uint8_t v) override;
    uint8_t slotRomRead (uint8_t low8) override;
    void    slotRomWrite(uint8_t low8, uint8_t v) override;
    uint8_t expansionRomRead (uint16_t offset) override;
    void    expansionRomWrite(uint16_t offset, uint8_t v) override;
    /// Side-effect-free views for the debugger and the stepper (both reads
    /// are pure): without them $Cn00 and $C800 disassembled as $00.
    bool peekSlotRom(uint8_t low8, uint8_t& out) const override;
    bool peekExpansionRom(uint16_t offset, uint8_t& out) const override;
    /// The Workstation Card's $C800 page is real firmware, so it drives
    /// /IOSTB — [D] MAME `a2bus.h:136` @ mame0289 `take_c800()` (default false, overridden
    /// true by every card with an expansion ROM, e.g. `a2ssc.cpp:50 @ mame0289`).
    bool takesC800() const override { return true; }

    void onPlug()  override;
    /// The bus RESET (Ctrl-Reset): the card's 65C02, its ROM-half latch and
    /// the ASIC — NOT its RAM, which has no reset input, so the firmware's
    /// warm-start mark at $01FB-$01FD sends it down the warm path. Sources
    /// at the definition.
    void onReset() override;
    /// Power off and on: RAM back to the power-on stand-in (which fails the
    /// warm-start mark — a cold start), then onReset().
    void onPowerCycle() override;
    void advanceCycles(int cycles) override;
    void setCpuClock(double hz) override;
    void setMachineCpuClock(double hz) override { setCpuClock(hz); }
    /// The un-accelerated bus clock: the card's 65C02 and its interval timer
    /// keep the bus's own pace (its Q3) whatever accelerator the HOST runs.
    void setStandardClock(double hz) override;

    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    void loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// SessionPacing, beside the blob in a rewind frame.
    void appendReplayPacing(std::vector<uint8_t>& out) const override;
    void loadReplayPacing(const uint8_t* data, std::size_t len) override;

    // ─── Inspection (tests, debug panel) ─────────────────────────────────

    /// Where the card's own CPU is.
    uint16_t cardPc() const { return cardCpu_ ? cardCpu_->getProgramCounter() : 0; }
    bool cardHalted() const { return cardCpu_ && cardCpu_->isHalted(); }
    /// The card 65C02's asserted IRQ sources (bit 1 timer, bit 2 SCC).
    uint32_t cardIrqSources() const { return cardCpu_ ? cardCpu_->getIrqSourceMask() : 0; }
    /// [C] 341-0358-A $C14A-$C174: the POST error accumulator at $0100; 0 means
    /// every test passed. It halts at $C174 when a bit survives its `AND #$EF`.
    uint8_t postErrors() const { return ram_[0x0100]; }
    static constexpr uint16_t kPostHaltPc = 0xC174;
    /// True once the card has run far enough to have finished its self-test
    /// without reporting a fault.
    bool postPassed() const { return started_ && postErrors() == 0 && !postFailed_; }

    uint8_t cardRam(uint16_t addr) const
    { return addr < kRamBytes ? ram_[addr] : 0; }
    /// [C] 341-0358-A's reset dispatch: $C0F9 tests the warm-start mark, and
    /// $C103 (`JMP ($01FB)`) is the warm path, $C106 the cold one.
    static constexpr uint16_t kWarmStartPc = 0xC103;
    static constexpr uint16_t kColdStartPc = 0xC106;
    const Scc8530Device& scc() const { return scc_; }
    Scc8530Device& scc() { return scc_; }
    /// Which 32 KiB half of the dump is currently at $8000-$FFFF.
    bool romHighHalf() const { return romBase_ == 0x8000; }
    /// The $7000 progress code the firmware last wrote.
    uint8_t statusCode() const { return latch_[0x0]; }

    // ─── What the card publishes to the Apple II ─────────────────────────
    // The shared page carries more than the driver image; these are the two
    // fields guest software actually looks at, and they are how the card is
    // found at all.

    /// Offsets inside the `$Cn00` window, read out of the published page.
    static constexpr uint8_t kPageNodeId   = 0xF0;  ///< LocalTalk node address
    static constexpr uint8_t kPageSignature = 0xF9; ///< four bytes: "ATLK"

    /// True once the card has published its driver page — i.e. once the
    /// `ATLK` signature guest software identifies it by is on the bus.
    bool signaturePublished() const;

    /// The LocalTalk node address the card acquired, or 0 before it has one.
    /// The same value ends up in the SCC's WR6 as its SDLC address filter.
    uint8_t localTalkNode() const
    { return ram_[kSharedPage + kPageNodeId]; }

    /// The host `$C0nX` accesses seen so far, oldest first, as
    /// `(register, value, isWrite)`. Empty until the guest touches them, and
    /// capped so a polling guest cannot grow it without bound. This exists
    /// because only $C0n0 is established ($C0nF's bit 4 is not); it is the evidence a
    /// future session needs, not a feature. Written by the CPU worker, so a
    /// UI reader takes `stateMutex` like any other emulated state.
    struct HostStrobe { uint8_t reg; uint8_t value; bool write; };
    const std::vector<HostStrobe>& hostStrobeLog() const { return strobes_; }

private:
    /// The card CPU's address space. Handed to its private `Memory` through
    /// `Memory::ForeignBus`, which costs the Apple II's own bus nothing —
    /// see Memory.h § Foreign bus.
    struct Bus final : Memory::ForeignBus {
        explicit Bus(WorkstationCard& o) : owner(o) {}
        uint8_t read(uint16_t addr) override  { return owner.busRead(addr); }
        void write(uint16_t addr, uint8_t v) override { owner.busWrite(addr, v); }
        WorkstationCard& owner;
    };

    uint8_t busRead(uint16_t addr);
    void    busWrite(uint16_t addr, uint8_t value);
    uint8_t ioRead(uint16_t addr);
    void    ioWrite(uint16_t addr, uint8_t value);
    void    updateIrqLine();
    void    updateHostIrq();
    static constexpr uint8_t kHostIrqBit = 0x04;   // of $7B00
    void    startCardCpu();
    /// Card RAM behind the host's `$Cn00` page ($7A00 picks the page).
    uint16_t hostPage() const { return static_cast<uint16_t>((latch_[0xA] & 0x1F) << 8); }
    /// Card address behind the host's `$C800 + offset`, from $C0n0's page.
    uint16_t windowAddress(uint16_t offset) const;
    /// $C0n0 is kept in the latch slot of $7500 (the SCC, which stores none):
    /// the blob's format is frozen and has no room of its own for it.
    static constexpr std::size_t kHostWindowLatch = 0x5;

    int slot_;
    bool romLoaded_ = false;
    bool started_   = false;
    bool postFailed_ = false;

    std::vector<uint8_t> rom_;              ///< the 64 KiB dump
    std::vector<uint8_t> ram_;              ///< card RAM, $0000-$6FFF
    std::size_t romBase_ = 0x8000;          ///< which half is at $8000

    std::array<uint8_t, 16> latch_{};       ///< the $7x00 selects

    // Interval timer, in card (Q3) cycles: 2048 = 1024 Φ0, ~996.6 Hz on
    // NTSC. [C] 341-0358-A's IRQ handler (`$EDBD-$EDF4`) corrects its
    // counter at $52-$54 through prescalers of 37, 56 and 48, so one tick
    // adds 1 + 1/37 + 1/(37·56) + 1/(37·56·48) = 1.0275197 units of
    // 1/1024 s; 2^20 / 1 020 484 (a 1024-count of the average NTSC Φ0, long
    // cycle included) is 1.0275281 — 8 ppm. A 7M- or 14M-derived tick, or
    // the nominal 1.0227 MHz, misses by 0.24 %, PAL by 0.5 % (the cascade
    // was tuned on an NTSC //e). So the timer counts the bus clock; counting
    // Q3 cycles here is the same time and keeps an accelerator out of it.
    // [F] The divider's phase and reset value: the firmware cannot see them.
    // Until 2026-12-17 the period was 1020 card cycles at Φ0, ~1 ms.
    static constexpr int kTimerPeriodCycles = 2048;
    /// How finely `advanceCycles` interleaves the card CPU with the SCC and
    /// the timer, in HOST cycles: 12, so 24 card cycles at Q3 (~120 under a
    /// 0.2 MHz host), below one 31-cycle poll iteration of the firmware's
    /// self-test loop at stock — see the note in advanceCycles: correctness,
    /// not tuning; the POST fails only at far coarser grains.
    static constexpr int kSliceCycles = 12;
    int  timerAcc_   = 0;
    /// Card-CPU cycles already run against a FUTURE slice. `M6502::run(n)`
    /// finishes the instruction it is in, so it returns n..n+6 and the
    /// overshoot used to be thrown away: the card's 65C02 then ran at
    /// whatever rate the CALLER's granularity produced. `SlotBus` is fanned
    /// out from `M6502::step()`, one call per host instruction with THAT
    /// instruction's 2-7 cycles, so on a real machine the card ran +22 %
    /// fast against its own SCC and interval timer (+3.5 % at the 4096-cycle
    /// granularity the pins used, +65 % at a grain of 3). Carrying the debt
    /// makes the rate the same at every granularity. It also takes the SCC
    /// wait cycles (`busStall_`): card time spent with no instruction run.
    /// Bounded by one 65C02 instruction plus the waits of one slice — under
    /// 20 cycles, clamped at kMaxCpuDebt — so it is not in the snapshot
    /// blob; a rewind frame and a session carry it beside the blob.
    int  cpuDebt_    = 0;
    /// SCC wait cycles run up by the current `run()`, folded into
    /// `cpuDebt_` as soon as it returns, so never state between slices.
    int  busStall_   = 0;
    int  sccWait_    = kSccAccessWaitCycles;
    bool timerFlag_  = false;
    /// Free-running counter behind $7200, POM2's stand-in ([F], header map).
    uint8_t entropy_ = 0;

    bool sccInt_ = false;
    uint64_t sccAcc_ = 0;                   ///< PCLK accumulator
    uint64_t cpuClockHz_ = 1020000;
    /// Host cycles → card cycles (2 × standard / host clock), remainder
    /// kept. Equal clocks (no accelerator) leave it at zero: two for one.
    uint64_t standardClockHz_ = 1020000;
    uint64_t cardAcc_ = 0;

    std::unique_ptr<Bus>    bus_;
    std::unique_ptr<Memory> cardMem_;
    std::unique_ptr<M6502>  cardCpu_;
    Scc8530Device scc_;

    std::vector<HostStrobe> strobes_;
};

} // namespace pom2

#endif // POM2_WORKSTATION_CARD_H
