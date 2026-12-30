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

// MockingboardCard — Sweet Microsystems Mockingboard A/C-compatible sound
// card. Two 6522 VIAs, each driving an AY-3-8913 PSG (an 8910 on the
// earliest boards; 3 tone channels + noise + envelope). The part's read-back
// (`Ay3_8910::chip`) and its voicing (`ay::Voicing`) are separate choices. The cards plug into any free slot (4 by convention);
// most software hard-codes slot 4. Ported in spirit from MAME
// `bus/a2bus/a2mockingboard.cpp` + `machine/6522via.cpp` + `sound/ay8910.cpp`,
// but trimmed to the subset music drivers and SFX engines actually use.
//
// Address map (all in the slot ROM window; the device-select range
// $C0(8+N)X is unused):
//
//   $Cn00..$Cn0F   VIA #1  (16 registers, partial decode — high bits 0..7
//                           mirror across $Cn10..$Cn7F)
//   $Cn80..$Cn8F   VIA #2  (16 registers, partial decode — mirrors across
//                           $Cn90..$CnFF)
//
//   The //c's Mockingboard 4c / 4c+ has ONE 6522 behind both halves, its two
//   AYs on that 6522's port A — `setMockingboard4c`, where the evidence is.
//
// 6522 → AY wiring ([B] Sweet Micro Systems, Mockingboard manual, Appendix F
// pp. A-9..A-11, text transcription, downloads.reactivemicro.com: INIT
// writes DDRB = $07; LATCH = ORB $07 then $04, WRITE = $06 then $04, RESET =
// $00 then $04; VIAs at $C400 / $C480; Appendix E: fCLOCK = 1.023 MHz;
// [D] AppleWin Mockingboard.cpp:350-353 (BDIR = b1, BC1 = b0, BC2 = +5 V)
// and :253 (b2 = /RESET) @ 6c579da5; MAME a2mockingboard.cpp:391-410,
// :441-451 @ a2b6ba2d):
//
//   VIA Port A (8 bits)  → AY data bus  D0..D7
//   VIA Port B bit 0     → AY BC1
//   VIA Port B bit 1     → AY BDIR
//   VIA Port B bit 2     → AY !RESET (active low: PB2=0 zeroes AY regs)
//
// [B] Bill Garber, GarberStreet Mockingboard Clone rev. 1 (2004-01-13),
// sheet 1: PB0, PB1 and PB2 as above. PB2 alone drives each AY reset.
// T. Arnold's v1.0 clone (2010), sheet 1, adds D1/D2 to the reset paths.
//
// (Earlier POM2 had PB0=/RESET and PB2=BC1 — every INACTIVE strobe a
// music driver emitted between LATCH and WRITE looked like /RESET-
// asserted and wiped the AY bank, silencing Nox Archaist, Ultima IV
// and Total Replay. Fixed 2026-05-14.)
//
// [C] French Touch DIX b7a6f23, MENU/player_vgm.a: its slot-4 driver
// writes ORB $00 then $04 at initialization. For both VIAs it drives
// $07, $04, $06, $04 to latch an address, idle, write data and idle.
// This verifies the software sequence independently of the pin wiring.
// Control sequence (BDIR, BC1):
//
//     00  inactive   (no bus action)
//     01  read       (rare — drivers don't usually read AY back)
//     10  write      (write Port A to the latched register)
//     11  latch addr (latch Port A as the next register address)
//
// IRQ routing. [B] Arnold v1.0, sheet 1: U2 and U5 pin 21 both go to
// /IRQ, as modelled here. Garber rev. 1 routes U1 pin 21 to /IRQ and
// U3 pin 21 to /NMI. POM2 does not model that variant. Neither drawing
// establishes the wiring of an original Sweet Micro Systems board.
// The Mockingboard music driver convention is to clock VIA #1 timer 1
// (T1) in continuous mode at the music tick rate (~50 Hz, 25 Hz or some
// multiple) and update AY registers from the IRQ handler. This makes T1
// the single most important VIA feature — the timer + IFR + IER subset
// is what we model precisely; CB1/CB2/SR are stubbed, PCR only partly (CA1
// edge select, CA2-mode IFR masking).
//
// Audio path. The card owns an inner AudioSource that AudioDevice mixes
// into the same float32 buffer as the speaker / cassette. The audio
// callback runs on miniaudio's thread; it takes the card's mutex to splice
// the cycle-stamped register-write queue and snapshot the banks, releases,
// then synthesises n samples using its own (audio-thread-resident) tone /
// noise / envelope state, replaying each write at its true sample offset.
// The card is STEREO, as the hardware is: AY1 (VIA1) goes left, AY2 (VIA2)
// right, each through its own DC blocker — the mono fold-down this comment
// used to describe went away with the stereo bus on 2026-08-01.
//
// What's NOT modelled (deliberate, scope-bounded omissions):
//
//   * 6522 serial data shifts. Selecting T2 as the shift clock affects
//     its counter and IFR5 (Via6522.h).
//   * 6522 CA2/CB1/CB2 outputs + handshake/pulse modes. CA1 *input*
//     edges (Sound II SSI263 A/!R wiring) and the MAME reg-1/ORA
//     IFR-clear rule ARE modelled — see Via6522::clearPaInt().
//   * AY-3-8910 I/O ports A/B (R14/R15). Mockingboard wires them as
//     unused; some Phasor / SuperMusicSynth boards use them for
//     channel routing but those are out of scope here.
//
// (T2 one-shot phase-2 mode IS modelled since the Via6522 extraction —
// see Via6522.h; Echo+/Ultima IV speech drivers and French Touch demos
// rely on it.)

#ifndef POM2_MOCKINGBOARD_H
#define POM2_MOCKINGBOARD_H

#include "Ay3_8910.h"
#include "AyMusicExport.h"
#include "AyEventRing.h"
#include "AyInspector.h"
#include "AudioSource.h"
#include "SlotBusClock.h"
#include "MegaAudioSlot.h"
#include "Ssi263.h"
namespace pom2 { class Sc01a; }
#include "Via6522.h"

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string_view>
#include <vector>
#include <utility>

class M6502;

class MockingboardCard : public pom2::MegaAudioSlot
{
public:
    pom2::AyInspector inspectAy(int socket) const;

    double busClockFraction() const override { std::lock_guard<std::mutex> lk(mtx); return busClock_.fraction(); }
    void setBusClockFraction(double f) override { std::lock_guard<std::mutex> lk(mtx); busClock_.setFraction(f); }
    static constexpr int kDefaultSlot = 4;

    /// Hardware variant:
    ///   AC      = vanilla Mockingboard A or C (2× 6522 + 2× AY-3-8913, no
    ///             speech). Slot ROM is just the two VIAs with partial
    ///             address decode mirroring.
    ///   SoundII = Mockingboard "C" / Sound II — adds an SSI263A speech
    ///             synth selected by address bit A6 ($Cs40-$Cs7F and
    ///             $CsC0-$CsFF; the register is the low 3 bits, and the
    ///             write also lands in the VIA the address selects). Its
    ///             A/R pin wires straight to the SECOND 6522's CA1
    ///             — AppleWin: "SSI263's IRQ (A/!R) is routed via the 2nd
    ///             6522's CA1 input (at $Cn80)" — so a phoneme-end edge
    ///             latches IFR.CA1 in VIA2 and (if IER.CA1 is enabled by
    ///             the host) drives the slot IRQ. Stock Sound II software
    ///             configures PCR.0 = 0 (negative-edge active) to match
    ///             the pin, which falls on a request.
    ///   MegaAudio = one Mockingboard as a2heaven's MEGA Audio emulates it:
    ///             an A/C (two 6522s, two AY-3-8913s, no speech) whose
    ///             6522s are the card's FPGA ones — T1 interrupt a cycle
    ///             late, and the read-back differences
    ///             `Via6522::setMegaAudio` lists with their evidence.
    ///             [B] *MEGA Audio User's Guide* v0.01 (a2heaven,
    ///             2017-11-26), pp. 4-5 and 13: the card "Emulate[s] 2 x
    ///             Mockingboard-cards (no support for SSI-263)", each placed
    ///             in a slot of its own by the card's control panel
    ///             ("#4 Mockingboard 1 (M), #5 Mockingboard 2 (m)") —
    ///             whichever slot the MEGA Audio itself sits in. So one POM2
    ///             card of this variant is ONE of those two emulated
    ///             Mockingboards, in the slot the panel gave it; a second is
    ///             another card of this variant in another slot. The board's
    ///             optional $C800 ROM attaches only to the physical slot.
    ///             MegaAudioPlan assigns ALF and SAM to logical slots.
    ///   SoundI  = Sound/Speech I: a Votrax SC-01A on the first 6522 and ONE
    ///             AY-3-8910 on the second. [A] Photo of the board's front
    ///             (ReactiveMicro downloads, Mockingboard_Sound-Speech_I/Pics):
    ///             a single "AY-3-8910" beside U2, only the SC-01-A beside U1;
    ///             "there's no AY attached to 6522-A" (tomcw, mb-audit issue
    ///             #41, 2025-11-04). [F] Which speaker the AY feeds: right
    ///             here, as MAME's second AY. Settled by: its output traces,
    ///             or a tone on the card.
    enum class Variant { AC, SoundII, MegaAudio, SoundI };

    explicit MockingboardCard(int slot = kDefaultSlot, Variant variant = Variant::AC);
    ~MockingboardCard() override;

    Variant getVariant() const { return variant_; }
    bool loadSc01a(const std::string& path);
    /// The Sound/Speech I's SC-01A phoneme ROM as a session carries it (kind
    /// 2 identity `03` + these 512 bytes): empty when the card runs none.
    /// Defined in SessionMachine.cpp, beside the identity that uses them.
    std::vector<uint8_t> sc01aRom() const;
    bool loadSc01aRom(const std::vector<uint8_t>& bytes);   ///< false: not 512 bytes / CRC
    bool    hasSsi263()  const { return ssi_ != nullptr; }

    int getSlot() const { return slot_; }

    /// Inject the host CPU. Used for the lazy-sync timer back-channel
    /// (`getCycleCountNow()` — VIA T1/T2 counters need sub-instruction
    /// catch-up between MMIO touches; see `syncToCpuCycle()`). IRQ
    /// routing does NOT go through this pointer — `SlotPeripheral::
    /// assertIrq()` fans out via SlotBus's installed router. Safe to
    /// leave null in headless tests (the card falls back to legacy
    /// batched timer advance).
    void setCpu(M6502* cpu) { cpu_ = cpu; }

    /// Pointer to the inner AudioSource. The caller (MainWindow) is
    /// responsible for registering / deregistering it with AudioDevice
    /// and for keeping it alive past the last audio callback — the
    /// AudioSource lives inside the card, so it must be removed from
    /// AudioDevice before the card is destroyed.
    AudioSource* audioSource() override;

    /// Audio output sample rate negotiated with the OS device. Default
    /// is AudioDevice::kSampleRate; override before plugging if your
    /// device picked a different rate (Apple Silicon often picks 48 kHz).
    void setSampleRate(uint32_t hz);

    /// Volume in [0, 2]. UI thread sets, audio thread reads.
    void  setVolume(float v);
    float getVolume() const;

    void setMuted(bool m);
    bool isMuted() const;

    /// Emulated CPU clock, for the audio thread's emuCycles replay cursor.
    /// MUST follow the video standard: under PAL the CPU produces
    /// 1 015 625 cycles/s, and a cursor advancing at the NTSC nominal
    /// outruns the producer by 0.7 % — every queued AY write then lands
    /// at the START of its buffer instead of its true sample offset,
    /// silently undoing the sub-buffer timing on exactly the PAL demos
    /// (French Touch / DIX) that need it. Wired from
    /// `EmulationController::setVideoStandard`, same as the speaker and
    /// cassette, AND from `applyAcceleratorClock` — so under a TransWarp
    /// or the //c+'s 4x this is the ACCELERATED clock, and under the speed
    /// menu the PACED one. It drives only the conversion of emulated time
    /// into host samples — the replay cursor (HostPacing.h). The SSI263's
    /// phoneme length counts the MACHINE clock (setMachineCpuClock below),
    /// so neither the speed menu nor the record ever sees the pacing.
    void setCpuClock(double hz) override;
    /// CPU clock without the speed menu's pacing: VIA timers keep machine
    /// time, so x2/x4 fast-forward them along with the rest of the machine.
    /// A hardware accelerator still divides CPU cycles into phase-0 ticks.
    void setMachineCpuClock(double hz) override;
    /// The slot bus's phase-0 clock (the video standard's nominal, never
    /// accelerated). The AYs' pin-20 CLOCK and the two 6522s run from it,
    /// as in MAME (a2bus clock): an accelerator must not raise the pitch
    /// or speed up VIA-T1-paced music. Until this is first called the card
    /// follows `setCpuClock` (SlotBusClock.h).
    void setStandardClock(double hz) override;

    // ─── SlotPeripheral overrides ────────────────────────────────────────
    std::string_view name() const override { return "Mockingboard"; }
    uint8_t slotRomRead (uint8_t low8) override;
    void    slotRomWrite(uint8_t low8, uint8_t v) override;
    /// The debugger's view of the page (`Memory::peekCpuView`: the Watch,
    /// the Memory Viewer, a read breakpoint's value): the 6522 register the
    /// CPU would read at `low8`, through `slotRomRead`'s decode, with nothing
    /// acknowledged, synced or clocked (`Via6522::peek`). The counters are
    /// those of the current cycle: the card syncs its 6522s at the end of
    /// every instruction (`advanceCycles`) and the inspectors read between
    /// instructions, so nothing is stale — but an instruction's own read
    /// lands on its DATA cycle, so `LDA $Cs04` executed now reads T1CL four
    /// lower than the view (pinned by mockingboard_t1_irq_phase). Never
    /// called with `mtx` held. A //c's dormant 4c never gets here: the page
    /// is the //c's firmware until a write wakes it (Memory::peekCpuView).
    bool    peekSlotRom(uint8_t low8, uint8_t& out) const override;
    /// Registers, not firmware: the debugger never patches the page.
    bool    slotPageIsRegisters() const override { return true; }

    /// The card decodes no DEVICE SELECT: $C0(8+n)X is open bus, the
    /// floating video byte — [D] MAME's ayboard base ends its `read_c0nx` on
    /// `return get_open_bus();` (a2mockingboard.cpp:48 @ a2b6ba2d; $FF at mame0289), and CLAUDE.md's standing rule says the
    /// same. A hard $FF (the base class default) froze the floating bus for
    /// any guest sampling it through this window: VBL detection by comparing
    /// successive reads never sees a change.
    uint8_t deviceSelectRead(uint8_t) override { return openBus(); }
    /// The Mockingboard 4c: the //c-class build of this card, on the
    /// machine's internal expansion connector, answering at $C400-$C4FF.
    /// DIGIDREAM ("SPECIAL IIc/MB4C") wakes it with two writes to
    /// $C403/$C404 and then DETECTS it by reading the 6522's T1 counter
    /// there, so the window has to carry reads as well as writes.
    int iicRomWindowPage() const override { return 4; }
    /// Which PSG sits in the two sockets. Slot cards carry AY-3-8913s; the
    /// Mockingboard 4c carries an AY-3-8912 ([A] tomcw, mb-audit issue #22,
    /// 2026-07-26: two Microchip AY38912A/P pulled from a 4c). Read-back differs per part —
    /// `Ay3_8910.h`. Set by whoever seats the card as a 4c.
    void setAyChip(pom2::Ay3_8910::Chip chip);
    bool heldCoarseReadback() const {
        std::lock_guard<std::mutex> lk(mtx);
        return mb4c_ && ay_[0]->chip == pom2::Ay3_8910::Chip::HeldCoarse;
    }

    /// Seat this card as the Mockingboard 4c / 4c+ (Ian Kim), the //c-class
    /// build in the 65C02 socket — ONE 6522 behind both halves of the page,
    /// defaulting to AY-3-8912s. Configuration, not state: whoever seats the card on a
    /// //c's internal connector calls it (Slot Config, `Pom2Core`, a session
    /// restore), and it is not in the snapshot. A Sound II (speech) card
    /// ignores it: the 4c has no speech chip.
    ///
    /// What is established, and how well:
    ///  * [A] One 6522, seen at $C400-$C47F AND $C480-$C4FF: tomcw/mb-audit
    ///    `DetectMB4CorEchoPlusorSDM` writes DDRB/DDRA through $C480 and reads
    ///    them back through $C400; a real MB4c+ (Jeff Mazur, mb-audit issue
    ///    #39, 2025-08-10) takes that single-6522 branch, and Tom Charlesworth
    ///    there: "the real MB4c only has 1" (MAME's two-VIA 4c identifies as a
    ///    "C"). French Touch's DIGIDREAM v0.06 (03/2020) runs its //c player
    ///    on "Timer1 and Timer2 from the first (and only on the MB4C) 6522"
    ///    (AppleWin issue #770, 2020-03-08). So one T1, one T2, one IFR/IER,
    ///    one IRQ, one port A, one port B.
    ///  * [A] The two AYs share that one port A as their data bus, and are
    ///    told apart by A7 of the ORB store ($C400 = AY1, $C480 = AY2):
    ///    DIGIDREAM v0.06 programs each AY through its own half "sequentially
    ///    because there's only one 6522"; French Touch's DIX
    ///    `MENU/player_fym.a` (fenarinarsa): poking $CF0x then $CF8x "works on
    ///    the original Mockingboard and emulators but does not on Mockingboard
    ///    4c ... only one AY is actually set up with the right data,
    ///    resulting in a mono sound"; and Grouik (French Touch), e-mail of
    ///    2026-11-29: players that open both AYs' ports, send the data to
    ///    both, then close both, do not work on an MB4c — one AY must be
    ///    opened, written and closed before the other.
    ///  * [B] Mockingboard 4c User Manual (Ian Kim): a write anywhere in
    ///    $C400-$C4FF makes the CPLD take slot 4 from the mouse firmware —
    ///    `Memory::iicExpansionAwake_`, not this class.
    ///  * [F] HOW the CPLD steers the AY control lines is not documented
    ///    (Ian Kim speaks of an "additional PIO"; no schematic or equations
    ///    are published). POM2 routes the 6522's PB0-PB2 to the AY named by
    ///    A7 of the latest ORB/DDRB store and holds the other AY INACTIVE
    ///    (and out of reset) — the smallest model that reproduces every
    ///    grade-A observation above with this file's level-sensitive AY, and
    ///    one that needs no state beyond each AY's own `prevCommand`.
    ///    [D] AppleWin @ d3c98bae (`CT_SDMusic`, Ian Kim's other single-6522
    ///    card) keeps BOTH AYs' functions open independently and executes a
    ///    function only on its entry from INACTIVE — that also yields the
    ///    "mono" FT describe. The two differ only for a sequence that leaves
    ///    one AY open while it drives the other; settled by the read-back
    ///    test written up in DEV.md § Mockingboard 4c. Whether the 4c+ (//c
    ///    Plus) behaves the same is also [F] — POM2 seats the same model.
    void setMockingboard4c(bool on);
    bool isMockingboard4c() const { std::lock_guard<std::mutex> lk(mtx); return mb4c_; }
    /// How socket `chip` (0 left, 1 right) SOUNDS: an AY-3-8910's counters
    /// or an AY-3-8913's (AUDIO-014, `AyPsgSynth.h`). Unset, a socket
    /// follows the process-wide `pom2::ay::voicing()` (the setting). A
    /// listening choice the audio thread reads once a buffer — no rebuild.
    void setAyVoicing(int chip, pom2::ay::Voicing voicing);
    pom2::ay::Voicing ayVoicing(int chip) const;
    void    advanceCycles(int cycles) override;
    void    onReset() override;
    void    onTimeJump() override;   ///< a restore with no record of this card moved the clock forward
    void    onPowerCycle() override;
    void    onUnplug() override;
    // Rewind/snapshot: VIA + AY register/timer state (the audible music
    // state), including the Sound II SSI263 registers/timer/PCM cursor.
    void    appendSnapshotState(std::vector<uint8_t>& out) const override;
    void    loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// The 6522s, the AYs' registers and the SSI263's timer, as a replay
    /// must arrive on them (SlotPeripheral.h; Mockingboard.cpp says what
    /// is left out and why).
    void    appendReplayWitness(std::vector<uint8_t>& out) const override;
    /// The Sound II SSI263's rate anchors, beside a rewind frame's blob
    /// (Ssi263::getAnchors; never in a file). Nothing while they are uniform.
    void    appendReplayPacing(std::vector<uint8_t>& out) const override;
    void    loadReplayPacing(const uint8_t* data, std::size_t len) override;
    void    appendSdkAudio(std::vector<uint8_t>& out) const;
    bool    loadSdkAudio(const uint8_t* data, std::size_t size, bool apply);

    /// A Step Back / Run Back ended: the capture, which kept its replays
    /// out, records the registers as the machine now stands.
    void    onReplayEnded() override;
    // ─── Music capture (AUDIO-013) ───────────────────────────────────────
    /// Start recording every AY register store and /RESET with its bus-cycle
    /// stamp — the stamp the audio thread replays, so the capture is exact.
    /// The chips' registers at this moment become the capture's initial
    /// state. `cyclesPerFrame` (the video frame) is kept for a YM export.
    /// Restarting drops a capture in progress. Caller holds `stateMutex`.
    void startAyCapture(int cyclesPerFrame);
    /// Stop and hand the capture back, its end stamped at the current cycle.
    /// A card that was not recording returns an empty capture.
    pom2::aymusic::Capture stopAyCapture();
    bool ayCaptureActive() const;
    void startInspectorTrace();
    // False while gathering; an empty result means reset or removal.
    bool takeInspectorTrace(bool freeze, pom2::aymusic::Capture& result);

    // ─── Test hooks ──────────────────────────────────────────────────────
    /// Direct read of an AY register (peeks the latched register bank).
    /// Test-only — production code goes through the VIA control sequence.
    uint8_t getAyRegister(int chip, int reg) const;
    /// Direct read of a VIA register without any side effect (no T1 IFR
    /// clear, no shift): `Via6522::peek`, chip 0 or 1 (a 4c shows its one
    /// 6522 as both).
    uint8_t peekViaRegister(int chip, int reg) const;
    /// Whether the slot IRQ line is currently asserted (cumulative across
    /// both VIAs). Test-only — forwards to the base-class state cached by
    /// `SlotPeripheral::assertIrq`.
    bool isIrqAsserted() const { return slotIrqAsserted(); }

    /// Telemetry for the Mockingboard UI panel: how many MMIO writes the
    /// card has accepted on each chip's VIA, and how many of those
    /// progressed to an AY-3-8910 register write (the second number
    /// stays 0 if the music driver is running but never completes a
    /// LATCH→WRITE strobe, which would point at a bus-protocol bug).
    /// Cleared on `onReset()`.
    uint32_t getViaWriteCount(int chip) const {
        return (chip == 0 || chip == 1) ? viaWriteCount_[chip] : 0;
    }
    uint32_t getAyWriteCount(int chip) const {
        return (chip == 0 || chip == 1) ? ayWriteCount_[chip] : 0;
    }
    uint32_t getAyResetCount(int chip) const {
        return (chip == 0 || chip == 1) ? ayResetCount_[chip] : 0;
    }

    /// Snapshot the SSI263 state for the UI panel. Returns false if this
    /// card variant has no SSI263 (vanilla AC). When true, `*out` is
    /// populated with the chip's current register banks + playback flags.
    struct Ssi263Snap {
        uint8_t  regs[5];
        uint8_t  currentPhoneme;
        uint8_t  mode;
        bool     aRequest;
        bool     powerDown;
        bool     irqEnabled;
        int      phonemeRemainingCycles;
        uint32_t phonemeWriteCount;
    };
    bool snapshotSsi263(Ssi263Snap* out) const;
    /// Per-AY-command transition counters. `cmd` is the 2-bit
    /// {BDIR,BC1} encoding: 0=INACTIVE, 1=READ, 2=WRITE, 3=LATCH.
    /// Returning 0 for an out-of-range `chip` or `cmd` keeps the
    /// diagnostic panel safe.
    uint32_t getAyCommandCount(int chip, int cmd) const;

    /// Capture everything the diagnostic panel shows, under ONE acquisition
    /// of the card mutex (bug hunt #19).
    ///
    /// The panel used to assemble its view one accessor at a time:
    /// `peekViaRegister` (9 per VIA) + `getAyRegister` (16 per chip) +
    /// `snapshotSsi263` = **51 separate locks of `mtx` per rendered frame**
    /// on the Mockingboard, 82 on the Phasor — the same mutex the realtime
    /// audio thread takes on every callback and the CPU thread takes on
    /// every MMIO access. Two costs, and the second is the real defect:
    ///   * the panel interleaved with the running machine 51 times a frame,
    ///     at 60 Hz, on the lock that gates audio rendering;
    ///   * the values it displayed came from 51 DIFFERENT machine states, so
    ///     VIA1 and VIA2 — or an AY register bank and the IFR that explains
    ///     it — never described the same instant. A timing investigation was
    ///     reading a composite that never existed.
    struct Diagnostics {
        struct Chip {
            uint8_t  via[16];      ///< indexed by VIA register number
            uint8_t  ay[16];
            bool viaIrq = false;
            int selectedAyRegister = -1;
            uint8_t ayCommand = 0;
            uint32_t viaWrites = 0, ayWrites = 0, ayResets = 0;
            uint32_t cmd[4]{};     ///< {BDIR,BC1}: INACTIVE/READ/WRITE/LATCH
        };
        Chip       chip[2]{};
        bool       sharedVia = false;
        bool       irqAsserted = false;
        bool       hasSsi      = false;
        Ssi263Snap ssi{};
    };
    Diagnostics captureDiagnostics() const;

private:
    void resetCard(bool powerCycle);
    /// Caller holds `mtx` — the body of `peekViaRegister`, split out so the
    /// whole card can be captured under one acquisition.
    uint8_t peekViaRegisterLocked(int chip, int reg) const;

    // Forward declarations. `Via6522` and `Ay3_8910` are shared with
    // PhasorCard (see `Via6522.h` / `Ay3_8910.h`); only AudioSrc remains
    // private to this card.
    struct AudioSrc;

    int     slot_;
    // The Sound/Speech I's speech chip, on the first 6522 (slotRomWrite).
    // VIA1 PB0-5 = phone, PB6-7 = pitch (I1, I2), CB2 = strobe, A/R -> CB1.
    // [A] Photos of both sides of the original board (ReactiveMicro
    // downloads, Mockingboard_Sound-Speech_I/Pics; traces followed by eye):
    // A/R reaches CB1 through a 4050, not inverted; CB2 goes through a 74LS05
    // inverter to a pulled-up net, STB by elimination (the last stretch is
    // under the chips). A falling CB2 is thus a rising STB, and [B] SC-01
    // data sheet (1980) p. 4 (page image): "Latching occurs on rising edge of
    // strobe signal". [D] MAME a2mockingboard.cpp:609-617 @ mame0289 agrees.
    // In handshake mode (4) CB2 stays low until CB1's active edge, here the
    // phone's end: a store meanwhile makes no edge ([B] W65C22 § 2.4).
    std::unique_ptr<pom2::Sc01a> sc_;
    Variant variant_ = Variant::AC;
    /// The first 6522 with an AY behind it. A Sound/Speech I's `ay_[0]` is an
    /// unfitted socket, never strobed and never heard: the blob keeps its
    /// place, with whatever registers a 1.3.3 snapshot put there.
    int firstAy() const { return variant_ == Variant::SoundI ? 1 : 0; }
    bool panelCapable() const override { return variant_ == Variant::MegaAudio; }
    M6502*  cpu_ = nullptr;
    /// Seated as a Mockingboard 4c (`setMockingboard4c`): `via_[0]` answers
    /// both halves of the page and `via_[1]` is inert. Guarded by `mtx`.
    bool    mb4c_ = false;

    // VIAs and AYs — each VIA drives the AY at the same index. Held by
    // unique_ptr so the inner types can stay opaque in this header.
    std::unique_ptr<pom2::Via6522>  via_[2];
    std::unique_ptr<pom2::Ay3_8910> ay_[2];
    // Optional SSI263 speech synth — non-null only on Variant::SoundII.
    // Written on every A6-set address ($40-$7F, $C0-$FF): register = low
    // 3 address bits (5 real; 5-7 alias FILFREQ in the chip). Reads go to
    // the VIA alone. See MockingboardCard::slotRomWrite (decode) and
    // slotRomRead (why reads skip the chip).
    std::unique_ptr<pom2::Ssi263>   ssi_;
    std::unique_ptr<AudioSrc>       audio_;

    // Combined slot IRQ state — `via_[0].irqOut() || via_[1].irqOut()`.
    // Edge debouncing lives in SlotPeripheral::assertIrq, so no local
    // cache here.

    // Cycle the VIA timers were last advanced to. Both `slotRomRead/Write`
    // and the externally driven `advanceCycles()` catch up to "now"
    // (`cpu_->getCycleCountNow()`) before touching state, so a detection
    // routine that writes T1 and reads IFR a few cycles later sees the
    // up-to-date IFR instead of the stale batch-slice value. See the
    // DEV.md § Mockingboard, "Lazy timer sync", for the Nox Archaist / Skyfox /
    // Broadside detection-failure class this fixes.
    uint64_t lastSyncCycle_ = 0;
    /// Slot-bus (phase 0) time the VIAs have reached: `lastSyncCycle_`
    /// converted by `busClock_`, so it runs at the STOCK rate whatever the
    /// accelerator does. AY writes are stamped with it and the audio thread
    /// replays them at the bus clock times the speed menu's pacing. Stamped
    /// in CPU cycles and replayed at the clock in force at PLAYBACK time,
    /// a backlog made at one speed was
    /// played at another — under the //c+ Zip a bell's tail came out 4x
    /// sharp (bug hunt 2026-10-23). Ratio 1 (no accelerator): equal to
    /// `lastSyncCycle_`, cycle for cycle.
    uint64_t busNow_ = 0;
    /// A small step back of the CPU-side sync point (see syncToCpuCycleAt):
    /// take the same span off bus time, so the two stay equal at ratio 1.
    void rewindBusNow(uint64_t cpuCycles)
    {
        const double r = busClock_.ratio();
        const uint64_t back = (r == 1.0) ? cpuCycles
            : static_cast<uint64_t>(static_cast<double>(cpuCycles) * r);
        busNow_ = busNow_ > back ? busNow_ - back : 0;
    }
    /// CPU cycles -> phase-0 ticks for the VIAs (guarded by mtx).
    pom2::SlotBusClock busClock_;
    void syncToCpuCycle();
    void syncToCpuCycleAt(uint64_t now);
    /// Advance both VIAs by `cpuCycles` CPU cycles' worth of bus ticks.
    void advanceVias(uint64_t cpuCycles);

    // Telemetry counters, bumped by slotRomWrite / onViaPortBChange.
    // Read by the Mockingboard ImGui panel; never affect emulation
    // semantics. A card reset zeroes the write counts but BUMPS
    // `ayResetCount_` (resetCard).
    uint32_t viaWriteCount_[2] = {0, 0};
    uint32_t ayWriteCount_[2]  = {0, 0};
    uint32_t ayResetCount_[2]  = {0, 0};
    // Bumped on every write to R13 (envelope shape). Telemetry: the stamped
    // R13 event sets `envRetrigger` (applyEvent).
    uint32_t ayEnvWriteCount_[2] = {0, 0};
    /// Per-socket voicing; -1 = follow `pom2::ay::voicing()`.
    std::atomic<int8_t> ayVoicing_[2] = {{-1}, {-1}};

    // ── emuCycles-stamped AY register-write queue ──────────────────────
    //
    // The audio thread used to snapshot both register banks ONCE per
    // audio buffer, so every write inside one buffer window collapsed to
    // the last value: an arpeggio or fast envelope written at ~1 ms
    // intervals came out quantised to the ~10 ms buffer (notes merged or
    // dropped). That is the emuCycles violation — CPU→audio events must
    // carry a CPU-cycle stamp, not land at buffer granularity.
    //
    // The CPU thread stamps each accepted AY register store with the
    // VIA's synced cycle; the audio thread replays them at their exact
    // sample offset inside the buffer (same cursor idiom as
    // SpeakerDevice::audioCpuCursor, including the catch-up snap).
    struct AyRegEvent {
        uint64_t cycle;
        uint8_t  chip;
        uint8_t  reg;
        uint8_t  val;
    };
    /// Pseudo-register marking an AY /RESET strobe (VIA PB2 low) in the
    /// event stream. A wholesale bank wipe carries no per-register write
    /// to stamp, so before 2026-08-02 the audio thread learned about it
    /// out-of-band through `ayResetCount_` — i.e. at CPU-NOW, ~40 ms
    /// ahead of the replay cursor, after which the still-queued pre-reset
    /// writes replayed on top and resurrected the note. Stamping it like
    /// any other write puts the silence exactly where the driver put it.
    static constexpr uint8_t kRegAyReset = 0xFF;
    /// Fixed capacity, allocated once: this queue is spliced on the
    /// REALTIME audio thread, where the deque this replaces called the
    /// allocator on every block boundary (bug hunt #19, `AyEventRing.h`).
    pom2::AyEventRing<AyRegEvent> ayEvents_{kMaxAyEvents};   // guarded by mtx
    std::atomic<uint64_t>  latestAyEventCycle_{0};
    /// Hard cap so a paused audio device can't grow the queue without
    /// bound (the audio thread drains it; nothing else does).
    static constexpr size_t kMaxAyEvents = 16384;

    /// Timeline generation, guarded by `mtx`. Bumped whenever the
    /// cycle-stamped stream becomes DISCONTINUOUS — the stamps already
    /// queued no longer describe the machine's future. The audio thread
    /// compares it against its own copy and, on a change, drops its
    /// backlog and re-primes from the live register bank.
    ///
    /// The cursor cannot do this job. A rewind drags `lastSyncCycle_` and
    /// `latestAyEventCycle_` backwards, so the cursor's own re-anchor
    /// follows them down — but `pending` still holds events stamped in
    /// the pre-rewind FUTURE, and the render loop consumes strictly
    /// front-ordered, so those block every write behind them and the AY
    /// bank freezes. Measured silence before this counter existed: 0.49 s
    /// / 2.00 s / >3 s for rewind depths of 0.5 / 2 / 5 s, bounded only
    /// by `kMaxAyEvents`.
    uint32_t ayQueueGen_ = 0;
    /// Did the CHIPS go with the last timeline break? See
    /// invalidateAyTimeline(). Audio thread reads it under `mtx`.
    bool     ayBreakResetsGens_ = true;
    /// Pending cursor reset, consumed under mtx by the audio callback.
    /// A Sound II warm reset leaves the speech timeline continuous.
    bool     ayBreakResetsCursor_ = true;
    /// Edge state for the /RESET strobe, per chip. `applyControl` reports
    /// `ResetOnly` on EVERY VIA write while PB2 is held low, and a driver
    /// can leave it low for many writes; only the falling edge is an
    /// event.
    bool     ayResetHeld_[2] = { false, false };

    /// The capture in progress, or null. Guarded by `mtx`; filled by
    /// `queueAyEvent`, the one place every AY event passes.
    std::unique_ptr<pom2::aymusic::Capture> ayCapture_;
    std::unique_ptr<pom2::aymusic::Capture> inspectorTrace_;
    /// A capture's stamps must only go forward, but a rewind or a snapshot
    /// load moves `busNow_` back (bug hunt 2026-11-19): the offset absorbs
    /// each jump, so the file plays on from where it was. Guarded by `mtx`.
    uint64_t ayCaptureOffset_ = 0;
    uint64_t ayCaptureLast_   = 0;
    /// The stamp a capture writes "now" at, never behind its last one.
    uint64_t ayCaptureStamp();
    /// After a snapshot load or a reset the chips hold registers no write
    /// produced: record them as writes, at the current stamp, so the file
    /// sounds what the machine sounds. Caller holds `mtx`.
    /// `timeJump`: a snapshot / session load — a DISCONTINUITY, which may
    /// land ahead as well as behind; the capture resumes at its last stamp
    /// (no gap either way). A reset is not one: time ran up to it.
    void ayCaptureResync(bool timeJump);
    /// The bus "now" at an instruction boundary, synced. Caller holds `mtx`.
    uint64_t syncedBusNow();

    /// Queue one cycle-stamped AY event (register store or `kRegAyReset`)
    /// for the audio thread. Caller must hold `mtx`.
    pom2::AyInspector inspector_[2];
    void queueAyEvent(int chip, uint8_t reg, uint8_t val);
    /// Drop both sides of the event stream and bump `ayQueueGen_`.
    /// Caller must hold `mtx`.
    /// Declare the cycle-stamped event stream discontinuous. Caller holds
    /// `mtx`. `resetChips` says whether the CHIPS went with it: true for a
    /// card reset or a queue overflow, false for a rewind / snapshot
    /// restore, where the registers are restored and the generators must
    /// keep running — re-seeding them there re-attacked every envelope the
    /// guest had not re-triggered, once per seek of a scrub.
    void invalidateAyTimeline(bool resetChips = true, bool resetCursor = true);

    // Cross-thread guard. CPU thread takes it for VIA reads/writes and
    // for `advanceCycles`; audio thread takes it briefly to snapshot
    // the AY register banks. `mutable` so the test peek accessors can
    // be const.
    mutable std::mutex mtx;

    // Updates AY[i] in response to a VIA[i] Port B / Port A change.
    void onViaPortBChange(int chip);
    /// Hand AY `chip` the data bus `pa` and the control lines `pb` (BC1,
    /// BDIR, /RESET), and do everything a store/read/reset implies (event
    /// queue, telemetry, the port-A input the AY drives). Caller holds `mtx`.
    void applyAyLines(int chip, uint8_t pa, uint8_t pb);
    /// The Mockingboard 4c's AY steering after a store through the half
    /// `half` (A7 of the address) to register `reg` of the single 6522,
    /// which reported pin `events`. Caller holds `mtx`.
    void mb4cAfterWrite(int half, uint8_t reg, uint8_t events);

    // Re-evaluates slot IRQ (OR of both VIAs) and forwards to the CPU.
    void updateIrq();
};

#endif // POM2_MOCKINGBOARD_H
