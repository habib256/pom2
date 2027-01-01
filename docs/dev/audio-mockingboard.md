# Mockingboard: 6522s, bus, interrupts, clocks

How the Sweet Micro Systems card is wired and timed: the 6522 model against its sources, the VIA to AY bus, the lazy sync, the clocks, the debugger's view.

Files: `src/Mockingboard.{h,cpp}`, `src/Via6522.h`, `src/SlotBusClock.h`, `src/Sc01a.h`, `src/Ssi263.{h,cpp}`, `src/MainWindow_Mockingboard.cpp`

Other pages: [AY synthesis and the 8913](audio-ay-psg.md), [Mockingboard 4c](audio-mockingboard-4c.md), [MEGA Audio](audio-megaaudio.md), [stereo bus](audio-device.md#stereo-bus). Speech wiring: docs/dev/card-mockingboard-soundii.md § Mockingboard Sound II (speech variant, `mockingboard_c`). Phasor: docs/dev/card-phasor.md § Phasor (Applied Engineering). Rewind: docs/dev/state-rewind.md § Rewind / time-travel: ring, transport, policy.

## The card

Two 6522 VIAs each driving an AY-3-8913 (an 8910 on the earliest boards; the read-back part and the voicing are separate choices, [see](audio-ay-psg.md#the-ay-3-8913-audio-014)). No ROM. Several Mockingboards / Phasors / Echo+ cards may be plugged (`SlotConfigurationCoordinator::isMultiInstance`; TRIBU needs two).

| Access | Meaning |
|---|---|
| `$Cn00-$Cn7F` / `$Cn80-$CnFF` | VIA#1 / VIA#2 (A7), through `slotRomRead`/`slotRomWrite`; A0-A3 the register, A4-A6 partial-decode mirrors |
| `$C0(8+n)X` | the floating bus, on the Mockingboard and the Phasor. [D] MAME `a2mockingboard.cpp:48` and `:576` @ a2b6ba2d end `read_c0nx` on `return get_open_bus();` (`$FF` at mame0289); AppleWin agrees |

VIA → AY ([B] Sweet Micro Systems, *Mockingboard* manual, Appendix F pp. A-9..A-11, text transcription at downloads.reactivemicro.com: INIT writes DDRB = $07, LATCH = ORB $07 then $04, WRITE = $06 then $04, RESET = $00 then $04, the 6522s at $C400 / $C480; its Appendix E gives fCLOCK = 1.023 MHz; [D] AppleWin `Mockingboard.cpp:350-353`, `:253` @ 6c579da5):

| VIA | AY |
|---|---|
| Port A | data bus (D0..D7) |
| PB0 | BC1 |
| PB1 | BDIR |
| PB2 | /RESET (active low; 1 = running) |

{BDIR,BC1}: 00 = INACTIVE, 01 = READ, 10 = WRITE, 11 = LATCH-ADDR. Drivers emit PB = `$07 → $04 → $06 → $04`. PB2 stays high; `/RESET` only on PB = `$00`.

## VIA to AY bus rules

- **Ports are read from the pins.** Port changes are detected on, and handed over as, `readPortB()` / `readPortA()` (MAME `output_pb()` = `(out & ddr) | ~ddr`): an undriven PB2 floats high, and a DDR write that moves a pin is an edge.
- **An ORB store is reported only when a pin moves.** A same-value store is invisible to the AY (R6522 pin logic; AppleWin GH#320, measured on a real Mockingboard), so a held WRITE does NOT re-strobe R13. MAME dispatches every store (`6522via.cpp:843-849 @ mame0289`): that is an AMONT FAUX, upstream wrong (audit [parite-queue-audio](../archive/parite-queue-audio-2026-11-01.md)). Do not align on it. Pinned by `mockingboard_bus_edges`.
- When PA changes under a *held* WRITE, the register follows it: [B] from both dies (`Ay3_8910.h`; not captured on a chip).
- The Phasor's active-low chip selects PB3/PB4 follow the same pin-edge rule.
- Every non-READ function releases the AY bus and port A reads $FF (mb-audit TestAYReadHiZ, 21:14). A WDC 65C22 may hold the value, which mb-audit only warns about.
- **Sound II CA1** latches on the SSI263's A/!R only while the SSI's IRQ enable is latched (`Mockingboard.cpp`, AppleWin's SetSpeechIRQ): in mode 00 D7 still reports, but IFR.CA1 stays clear.

Pinned by `mockingboard_bus_edges`, `testUndrivenResetPinFloatsHigh`, `testSsiModeGatesCa1` (`mockingboard_smoke`), `testAyBusUndrivenSelectsFloatHigh` (`phasor_card_smoke`). Differential tests and fidelity limits: [MAME audit of 2026-10-03](../archive/mockingboard_mame_audit.md) (its tone change is since undone: [the die](audio-ay-psg.md#the-8910-die)).

## The 6522: POM2 against its sources

Upstream `6522via.cpp` as of 2026-11-01, from [parite-6522via](../archive/parite-6522via-2026-11-01.md) (39 citations dated over 69 revisions, no pin, no bug). POM2 follows the hardware evidence, not a MAME revision.

| Behaviour | `mame0287` (timers = `mame0289`) | `master` | POM2 | Source above grade D |
|---|---|---|---|---|
| T1/T2 read-back, `e` cycles after the CxH write | T1 `N - e`, T2 `N + 3 - e` | `N + 1 - e` (`33d8aca83c`) | `N + 1 - e` | [B] WDC § 2.6; [A] TRIBU, mb-audit |
| IFR.T1 / IFR.T2 raised at | N+3 | N+2 (`33d8aca83c`) | N+2, pin at N+3 (`ifrFresh_`) | [A] mb-audit T6522_F/10/11; [B] Rockwell fig. 15 "N + 1.5 cycles" |
| Free-running T1 period | latch+3 | latch+2 (`33d8aca83c`) | latch+2 | [A] MAD EFFECT (`20280 - 2`) |
| Reload after a one-shot | no (`0xffff - elapsed`) | yes (`33d8aca83c`) | yes | [A] mb-audit T6522_9 |
| ACR → continuous re-arms a stopped T1 | yes (`:1036-1040`) | no (`33d8aca83c`) | no | [A] mb-audit T6522_1 |
| PB7 on a one-shot | forced 1 | toggled if ACR.7 | toggled if ACR.7 | [B] WDC § 2.6 |
| PB7, continuous T1, latch `$0000` | frozen (`if (TIMER1_VALUE > 0)`, `:532` @ mame0287, `:540` @ mame0289) | toggles every 2 cycles (`b850d81a`, 2026-11-11) | toggles every 2 cycles | [B] MOS / Rockwell / WDC / Synertek sheets (no exception for a zero latch), MOS rev 0 die trace (forum.6502.org t=7241 § 16b); [A] mb-audit T6522_B (the counter's period is 2). [F] the pin itself never scoped |
| PB7 when ACR.7 = 0 | unchanged | unchanged | **held at 1** | [B] MOS rev 0 die trace (forum.6502.org t=7241 § 16b: the flip-flop is "set when ACR7=0"); VICE ([D]). Rockwell / WDC layouts untraced |
| PA latch after IFR.CA1 is cleared | transparent | **always latched** (`9d7234409c`) | transparent | [B] WDC § 2.1, MOS 1977 § C → **AMONT FAUX 4** (MAME master) |
| RES | touches neither counters, latches nor SR | same | same | [B] Rockwell "RESET (RES)", WDC § 3.9 (MAME master loses T2: **AMONT FAUX 5**) |
| SR, 8-bit T2 in SR mode | partial | redone (`33d8`, `d59e`) | T2 modelled (`advanceShiftTimer`); SR data path not | [B] MOS rev 0 die trace, W65C22 Table 2-10 |

Upstream fixes after `mame0287` **taken**: the whole timer side of `33d8aca83c`. **Not taken**: the SR data path of `33d8aca83c` and `d59ea3614b` (no model), and `9d7234409c` (permanent latch), rightly. `mame0287`'s timers are three `AMONT FAUX` in themselves (read-back one cycle low, IFR one cycle late, free period latch+3).

### Subset modelled

A/B + DDR; T1 (latch + counter, one-shot + continuous); T2 (one-shot, timed phase-2, and as the shift clock); IFR/IER (T1/T2 bits 6/5; bit 7 dynamic from `ifr & ier & 0x7F`); PB7 square wave (ACR.7); port-A latching on a CA1 edge (ACR.0); CA1 edge select and CA2-mode IFR masking in PCR.

**Not modelled** (the complete list, with reasons, heads `Via6522.h`): the SR data path; CA2/CB1/CB2 (no input pins, no handshake or pulse outputs, no IFR.CB1/CB2/SR sources; CA1 exists only as an edge injector); port-B latching (ACR.1), which latches on a CB1 edge; PB6 pulse counting for T2 (ACR.5 is honoured as "stop counting phase 2"); CA1's rising edge (PCR.0 = 1) at the SSI263's acknowledge; port-B external inputs (`readPortB()` pulls DDR=0 pins high; the AY read strobe is on port A, which has `setPortAInput`).

Register side effects:

- T1CL read clears `IFR.T1`; T2CL read clears `IFR.T2`.
- **T1L-H ($07) write ALSO clears `IFR.T1`**, with no counter transfer and no restart: [B] Rockwell R6522 p. 9, page image: "cleared by writing T1C-H or T1L-H"; [B] WDC W65C22 § 2.6 p. 17; [B] the MOS 1977 preliminary, p. 6 table and p. 13 (its p. 7 prose omits this write); [D] MAME `6522via.cpp:921-925 @ mame0289`, `m_t1lh = data; clear_int(INT_T1)`.
- IER bit 7 is set-vs-clear (`$C0` enables, `$40` disables).
- **An ACR write leaves T1 alone**: it neither disturbs a running one nor arms a stopped one. Only a T1CH write arms it ([A] mb-audit T6522_1 on real Mockingboards; die analysis, VICE, MAME master). Trap: a re-arm that round-trips the counter through a uint16 wraps 0/1 to $FFFE/$FFFF in the two cycles before an underflow, and the pending interrupt moves 65536 cycles out.

### PB7 and the port-A latch

- `t1Pb7` (`Via6522.h`, MAME `m_t1_pb7`) replaces bit 7 of `readPortB()` *ignoring DDRB* (MAME `6522via.cpp:595-631 @ mame0289`; the MOS 1977 preliminary p. 7 reads it so, Rockwell's p. 9 wants DDRB7 = 1 as well: both readings and what settles them at `t1Pb7`). Forced low by a T1C-H write while ACR bit 7 is set (`:934 @ mame0289`); **toggled** on the armed one-shot underflow (MAME `mame0289` `:544-549` forces it high; die analysis and VICE toggle it).
- **Invariant `advance(n) == n × advance(1)`**, on which the lazy sync and the batched disk-turbo path rest. A lazy sync can cross several periods at once; that collapse counts underflows with a **ceiling**, not floor+1, or a slice ending exactly on an underflow swallows a period and inverts PB7.
- `latchPortAOnCa1()` (MAME `6522via.cpp:1107-1110 @ mame0289`) runs *before* IFR.CA1 is raised; `latchedPortA()` is what a read returns.

Pinned by `via_t1_continuous_period`.

### Timer flag vs /IRQ pin

- A T1/T2 underflow raises IFR on the cycle the counter shows $FFFF, N+2 after the CxH write. `irqOut()` holds a flag raised on the last advanced cycle off the pin for one more: `irqOut() = (ifr & ~ifrFresh_ & ier & 0x7F) != 0`, OR'd onto the slot IRQ.
- Why: the real 6502 samples IRQ on an instruction's penultimate cycle, POM2 at its boundary. The hold makes them agree: interrupts land at N+3, where MAME's `TIMERn_VALUE + IFR_DELAY` puts them, while polled IFR reads are exact (mb-audit T6522_F/10/11). All four `mb_audit` configurations pass, reset tests included.
- **T2**: the T2CH write pre-biases the counter by 2 so `advance()` raises the flag at N+2 ([A] mb-audit T6522_11), and the pin follows at N+3 (MAME `TIMER2_VALUE + IFR_DELAY`, `6522via.cpp:958` @ `mame0289`). This is the per-frame sync of French Touch / DIX: `T2 = 7512 − latency`, IRQ → mid-scanline beam-race. Pinned by `via_t2_timing`.
- **T2 as the shift clock** ([B] [MOS 6522 die trace and W65C22 Table 2-10](../audits/sources-research-2026-12-28/decisions.md#6522-shift-clock-and-pb7)). With ACR.5 clear, modes 001, 100 and 101 reload the low byte each time it underflows; the high byte counts the borrows. With no intervening writes, IFR5 rises once after `(high + 1) × (low + 2)` bus cycles. The snapshot keeps the reload phase. The serial pins and IFR2 are absent. `via_t2_timing` also compares PB7 and IFR against six VICE reference runs.
- Panels read counters through `Via6522::counterReadback(t2, high)` (`written + 1 - elapsed`), the value the guest reads; the two `*_t1_irq_phase` probes measure against it.

## Lazy timer sync (`syncToCpuCycle()`)

- Every `slotRomRead/Write` first catches the VIAs up to `cpu_->getCycleCountNow() + 1`. The **+1** lands on the access's DATA cycle, the instruction's last, where a real 6522 has already decremented T1/T2 on that φ2. `getCycleCountNow() = cycleCounter + cpu.cycles`, and `cpu.cycles` does not yet count that in-flight cycle (`SBC $C404`, 4 cycles, syncs with `cpu.cycles == 3`).
- Without it every MMIO counter read is one too high. It only shows on a read against a FREE-RUNNING underflow, such as OLDSKOOL's stable-raster T1-IRQ handler, which phase-dispatches on T1CL. Closed-loop re-arms (Nox/Skyfox, TRIBU's raster, `via_t1_rearm_chain`, `dix_menu_raster_probe`) cancel a constant offset and do not detect it. Pinned by `mockingboard_t1_irq_phase`.
- **Gotcha**: `advanceCycles` (the end-of-step batch) syncs to `getCycleCountNow() - cycles`, not `now`: `cycleCounter` is bumped before slot dispatch but `cpu->cycles` is not zeroed yet, so the naive `now` over-counts by one instruction and breaks Nox/Skyfox/Broadside T1 IRQ detection. MMIO (`+1`) and batch (instruction end) converge for a load. Pinned by `mockingboard_sync_smoke::testNoEndOfStepOvershoot`.

## Clocks

The chips run on the **unaccelerated slot bus**: the 8913's CLOCK (pin 20; pin 22 on an 8910, [B] GI 1982 Data Catalog p. 5-19) is the phase-0 line, so PAL runs at 1 015 625 Hz (12 cents below NTSC). Three clocks reach the card:

| Call | Carries | Drives |
|---|---|---|
| `setCpuClock` (from `applyAcceleratorClock`, `setVideoStandard`) | standard × pacing × accelerator | conversion of emulated time to host samples only |
| `setStandardClock` (from `setVideoStandard`, Slot Config Apply; never the accelerator path) | the un-multiplied standard clock | `SlotBusClock`: the AY `ticksPerSample` |
| `setMachineCpuClock` | standard × accelerator, no menu pacing | the CPU rate of `SlotBusClock`'s divider, hence the VIAs |

- The lazy sync advances the VIAs by `busTicks(cpuCycles)`, a CPU→phase-0 divider with a fractional carry, kept while the ratio is 1 (an accelerator's 1 MHz windows must not drop it).
- So x2/x4 fast-forwards both VIAs along with the machine, while a hardware accelerator leaves phase 0 alone. Otherwise a TransWarp makes every note 3.5× sharp and every T1-paced tune 3.5× fast.
- AY event replay, its jitter-buffer lag and the tone generators run on `replayClockHz()`, the bus clock times the pacing k (`setCpuClock / setMachineCpuClock`, `HostPacing.h`): x2 is twice the tempo AND an octave up, the SSI263 of a Sound II likewise (owner's ruling, 2026-11-30: docs/dev/clock-threading.md § Clock, worker thread and clock sources, the host-pacing law). At x1 k is exactly 1.0.
- Until `setStandardClock` is first called the card follows the CPU clock (hand-built cards in tests).
- **Trap: do not hand the cards a speed-scaled `setStandardClock`.** It carries two meanings a speed must treat differently. As a RATIO against the CPU clock (`SlotBusClock`: the VIAs, the Disk II sequencer's steps, the SoftCard Z80) it must follow the speed. As an ABSOLUTE rate that turns physical time into cycles (the Sony platter's RPM, a WOZ FLUX track's 125 ns ticks, the SSI263's XCK) it must stay nominal, or at 2× a FLUX track and a 3.5" platter turn half as fast as the sequencer and the IWM expect, and the disk stops reading. The card clock API separates machine time from wall time, card by card.

**Other cards on the machine clock** (same contract, docs/dev/clock-threading.md § Clock, worker thread and clock sources): MouseCard's MCU, E-Z Color's VDP, Echo+ TMS5220's VIA; the speech chips (the TMS5220's 8 kHz steps, the phoneme timers of the SSI263s in Sound II, Echo and Phasor, the Porte Parole's MEA8000 quartz); the guest-cycle budgets of SoftCard Z80, SoftCard II, Premium SoftCard, Applicard, ALS CP/M, Liron and Workstation Card. Echo+ keeps its host PCM conversion (output) on the paced CPU clock; its AYs advance k times as many ticks per host sample. ClockCard and MouseCardAppleWin preserve pending timer phases across menu changes and rescale them on hardware-clock changes. ClockCard's calendar uses host civil time, an exception by design: the real date lies outside the machine. The Super Serial Card's guest timer: docs/dev/card-super-serial.md § Super Serial Card: ACIA, firmware, switches, line interrupts. `TODO.md` keeps the reproduction gate for SSI263 guest timing, hybrid speech/PCM timelines and that timer.

Pinned by `accelerator_clock_chunk` (PAL/NTSC, x1/x2/x4, half speed, MAX, a TransWarp), `mockingboard_smoke` and `phasor_card_smoke` (3.5× cases), `mockingboard_audio_quality` (dense replay at x4 on desktop and browser buffer sizes, also with a hardware accelerator), `echoplus_tms5220` (speed transitions), `phasor_timeline` (Phasor PWM replay).

## Speech on the emuCycles timeline

- `Ssi263::write` is the CPU-NOW half: it drives the phoneme countdown and A/!R, both guest-visible. The RENDERING half travels separately: `queuePlaybackEvent(reg, val, cycle)` stamps the write and `fillAudioTimed` renders the segments between events, so a phoneme starts on the sample its cycle falls in. Writes taken at CPU-NOW on the audio side would run a whole ~40 ms jitter buffer ahead of the card's PSG music and quantise phonemes to the worker's chunk.
- The audio side keeps its own shadow of the five registers and the latched mode (the formant and native voices use INFLECT/RATEINF too). They are derived state, out of the snapshot blob (`kSnapshotBytes`), re-primed from the latched registers on a restore.
- `EchoPlusCard` keeps the untimed path on purpose: it carries no cycle cursor to align to.

Pinned by `ssi263_speech_timeline`, with the untimed path as the control. The chip itself: docs/dev/audio-ssi263.md § SSI 263 speech chip: registers, requests, timing, evidence.

## The Sound/Speech I's SC-01A on its own clock

- The chip runs at 720 kHz, not on the slot bus: [B] the Votrax SC-01 data sheet (1980, p. 4) names 720 kHz for standard phoneme timing and draws the RC oscillator with a trimmer (p. 6 Fig. 6), and [A] photos of the card show it wired so (MCX and MCRC joined to C10 and R14). [F] The trimmer's position on a given card.
- `Sc01a::advanceBus` turns phase-0 ticks into chip clocks and carries the remainder (in the snapshot blob, after the six bytes 1.3.3 wrote, only when it is not zero), so a phoneme lasts the same machine time on NTSC, PAL and under an accelerator.
- One sample per 18 chip clocks goes into a ring (on the CPU thread, under `mtx`). The audio thread drains it in `Sc01a::mix` at `cyclesPerSample` bus ticks, k included (`HostPacing.h`), converted to chip clocks: the voice follows the speed menu in pitch and tempo. Unlike the SSI263 it is not placed on `audioCursor`: production and consumption match on average, and the ring (16 384 samples) absorbs the per-frame bursts.
- Ctrl-Reset leaves the phoneme going ([B] no reset pin; [A] a real card, `resetCard`). PB6/PB7 (I1/I2) set the pitch at once, strobe or not ([B] data sheet p. 4, US 4,433,210); only P0-P5 are latched.
- The card's one AY is an AY-3-8910 on the second 6522 ([A], `Variant::SoundI`); the first 6522's port A reads its pull-ups.

Pinned by `mockingboard_smoke` and `host_pacing_law` (needs `roms/sc01a.bin`).

## The debugger's view of the page

- The Watch, the Memory Viewer and a read breakpoint's value read `Memory::peekCpuView`, which asks the slot card's `peekSlotRom`. The Mockingboard answers with `Via6522::peek` through `slotRomRead`'s decode (Sound II and Sound/Speech I read the same way; the MEGA Audio's read quirks are in its 6522; a 4c's one 6522 is behind both halves; a //c's dormant 4c leaves the page to the firmware: `peekCpuView` checks `iicExpansionAwake_` first).
- `Via6522::read` is `peek` plus three side effects (ORA acknowledges CA1/CA2, T1CL T1, T2CL T2), so the debugger's byte and the CPU's are one line of code. `peekViaRegister`, the card's diagnostics, shows a LATCHED port A as the guest reads it.
- Nothing is synced or clocked by a peek: the card syncs at every instruction end and the inspectors read between instructions. A guest read lands on its instruction's data cycle, so `LDA $C404` executed next reads four lower than the view (`mockingboard_t1_irq_phase`).
- The Phasor answers the OR of the 6522s its mode selects, and nothing where none is (the floating bus, plus the SSI263's D7 when native, is the beam's byte of the moment); the Echo+ its one 6522 in every window.
- **A page that answers a peek is not firmware**: the three cards say `slotPageIsRegisters()`, and the debugger's ROM patch (`Memory::patchDebugRom`, Assemble with "Allow ROM writes") refuses it. `patchedRomByte` would otherwise hand the CPU's own register read the patched byte.

Pinned by `mockingboard_debug_peek` (every variant, every address; no acknowledge; peeking the whole page after every instruction of a T1-IRQ program leaves RAM, registers, cycle count and the card's snapshot byte-identical; the ROM-patch refusal), `phasor_card_smoke`, `echoplus_tms5220`.

## The diagnostic capture is one acquisition

`MockingboardCard::captureDiagnostics()` / `PhasorCard::captureDiagnostics()` take the card mutex **once** and return every register, counter and chip state the panel shows. Do not read a panel's values one call at a time (`peekViaRegister`, `getAyRegister`, `snapshotSsi263`): the panel would show a machine state that never existed, VIA1 and VIA2 at different instants, and take dozens of locks a frame on the mutex the realtime audio thread takes on every callback. Pinned by `card_diagnostics_atomic` (200 000 captures under a concurrent writer never see the two chips more than one write apart).

## Sc01a: derivation of the analog filters
Source: src/Sc01a.h (build_standard_filter); text by Olivier Galibert, BSD-3-Clause, from MAME src/devices/sound/votrax.cpp @ b6b3f419a7

```
  Playing with analog filters, or where all the magic filter formulas are coming from.

  First you start with an analog circuit, for instance this one:

  |                     +--[R2]--+
  |                     |        |
  |                     +--|C2|--+<V1     +--|C3|--+
  |                     |        |        |        |
  |  Vi   +--[R1]--+    |  |\    |        |  |\    |
  |  -----+        +----+--+-\   |        +--+-\   |
  |       +--|C1|--+       |  >--+--[Rx]--+  |  >--+----- Vo
  |                |     0-++/             0-++/   |
  |                |       |/    +--[R0]--+  |/    |
  |                |             |        |        |
  |                |             |    /|  |        |
  |                |             |   /-+--+--[R0]--+
  |                +--[R4]-------+--<  |
  |                            V2^   \++-0
  |                                   \|

  It happens to be what most of the filters in the sc01a look like.

  You need to determine the transfer function H(s) of the circuit, which is
  defined as the ratio Vo/Vi.  To do that, you use some properties:

  - The intensity through an element is equal to the voltage
    difference through the element divided by the impedance

  - The impedance of a resistance is equal to its resistance

  - The impedance of a capacitor is 1/(s*C) where C is its capacitance

  - The impedance of elements in series is the sum of their impedances

  - The impedance of elements in parallel is the inverse of the sum of
    their inverses

  - The sum of all intensities flowing into a node is 0 (there's no
    charge accumulation in a wire)

  - An operational amplifier in looped mode is an interesting beast:
    the intensity at its two inputs is always 0, and the voltage is
    forced identical between the inputs.  In our case, since the '+'
    inputs are all tied to ground, that means that the '-' inputs are at
    voltage 0, intensity 0.

  From here we can build some equations.  Noting:
  X1 = 1/(1/R1 + s*C1)
  X2 = 1/(1/R2 + s*C2)
  X3 = 1/(s*C3)

  Then computing the intensity flow at each '-' input we have:
  Vi/X1 + V2/R4 + V1/X2 = 0
  V2/R0 + Vo/R0 = 0
  V1/Rx + Vo/X3 = 0

  Wrangling the equations, one eventually gets:
  |                            1 + s * C1*R1
  | Vo/Vi = H(s) = (R4/R1) * -------------------------------------------
  |                            1 + s * C3*Rx*R4/R2 + s^2 * C2*C3*Rx*R4

  To check the mathematics between the 's' stuff, check "Laplace
  transform".  In short, it's a nice way of manipulating derivatives
  and integrals without having to manipulate derivatives and
  integrals.

  With that transfer function, we first can compute what happens to
  every frequency in the input signal.  You just compute H(2i*pi*f)
  where f is the frequency, which will give you a complex number
  representing the amplitude and phase effect.  To get the usual dB
  curves, compute 20*log10(abs(v))).

  Now, once you have an analog transfer function, you can build a
  digital filter from it using what is called the bilinear transform.

  In our case, we have an analog filter with the transfer function:
  |                 1 + k[0]*s
  |        H(s) = -------------------------
  |                 1 + k[1]*s + k[2]*s^2

  We can always reintroduce the global multiplier later, and it's 1 in
  most of our cases anyway.

  The we pose:
  |                    z-1
  |        s(z) = zc * ---
  |                    z+1

  where zc = 2*pi*fr/tan(pi*fr/fs)
  with fs = sampling frequency
  and fr = most interesting frequency

  Then we rewrite H in function of negative integer powers of z.

  Noting m0 = zc*k[0], m1 = zc*k[1], m2=zc*zc*k[2],

  a little equation wrangling then gives:

  |                 (1+m0)    + (3+m0)   *z^-1 + (3-m0)   *z^-2 +    (1-m0)*z^-3
  |        H(z) = ----------------------------------------------------------------
  |                 (1+m1+m2) + (3+m1-m2)*z^-1 + (3-m1-m2)*z^-2 + (1-m1+m2)*z^-3

  That beast in the digital transfer function, of which you can
  extract response curves by posing z = exp(2*i*pi*f/fs).

  Note that the bilinear transform is an approximation, and H(z(f)) =
  H(s(f)) only at frequency fr.  And the shape of the filter will be
  better respected around fr.  If you look at the curves of the
  filters we're interested in, the frequency:
  fr = sqrt(abs(k[0]*k[1]-k[2]))/(2*pi*k[2])

  which is a (good) approximation of the filter peak position is a
  good choice.

  Note that terminology wise, the "standard" bilinear transform is
  with fr = fs/2, and using a different fr is called "pre-warping".

  So now we have a digital transfer function of the generic form:

  |                 a[0] + a[1]*z^-1 + a[2]*z^-2 + a[3]*z^-3
  |        H(z) = --------------------------------------------
  |                 b[0] + b[1]*z^-1 + b[2]*z^-2 + b[3]*z^-3

  The magic then is that the powers of z represent time in samples.
  Noting x the input stream and y the output stream, you have:
  H(z) = y(z)/x(z)

  or in other words:
  y*b[0]*z^0 + y*b[1]*z^-1 + y*b[2]*z^-2 + y*b[3]*z^-3 = x*a[0]*z^0 + x*a[1]*z^-1 + x*a[2]*z^-2 + x*a[3]*z^-3

  i.e.

  y*z^0 = (x*a[0]*z^0 + x*a[1]*z^-1 + x*a[2]*z^-2 + x*a[3]*z^-3 - y*b[1]*z^-1 - y*b[2]*z^-2 - y*b[3]*z^-3) / b[0]

  and powers of z being time in samples,

  y[0] = (x[0]*a[0] + x[-1]*a[1] + x[-2]*a[2] + x[-3]*a[3] - y[-1]*b[1] - y[-2]*b[2] - y[-3]*b[3]) / b[0]

  So you have a filter you can apply.  Note that this is why you want
  negative powers of z.  Positive powers would mean looking into the
  future (which is possible in some cases, in particular with x, and
  has some very interesting properties, but is not very useful in
  analog circuit simulation).

  Note that if you have multiple inputs, all this stuff is linear.
  Or, in other words, you just have to split it in multiple circuits
  with only one input connected each time and sum the results.  It
  will be correct.

  Also, since we're in practice in a dynamic system, for an amplifying
  filter (i.e. where things like r4/r1 is not 1), it's better to
  proceed in two steps:

  - amplify the input by the current value of the coefficient, and
    historize it
  - apply the now non-amplifying filter to the historized amplified
    input

  That way reduces the probability of the output bouncing all over the
  place.

  Except, we're not done yet.  Doing resistors precisely in an IC is
  very hard and/or expensive (you may have heard of "laser cut
  resistors" in DACs of the time).  Doing capacitors is easier, and
  their value is proportional to their surface.  So there are no
  resistors on the sc01 die (which is a lie, there are three, but not
  in the filter path.  They are used to scale the voltage in the pitch
  wave and to generate +5V from the +9V), but a magic thing called a
  switched capacitor.  Lookup patent 4,433,210 for details.  Using
  high frequency switching a capacitor can be turned into a resistor
  of value 1/(C*f) where f is the switching frequency (20Khz,
  main/36).  And the circuit is such that the absolute value of the
  capacitors is irrelevant, only their ratio is useful, which factors
  out the intrinsic capacity-per-surface-area of the IC which may be
  hard to keep stable from one die to another.  As a result all the
  capacitor values we use are actually surfaces in square micrometers.

  For the curious, it looks like the actual capacitance was around 25
  femtofarad per square micrometer.
```
