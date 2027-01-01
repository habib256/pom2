# Clock, worker thread and clock sources

Which thread runs the CPU, in which modes, and which of the three clock numbers does a device get?

Files: `src/EmulationController.h/.cpp`, `src/EmulationController_Clock.cpp`, `src/EmulationController_Reset.cpp`, `src/CpuClock.h`, `src/SlotBus.h`, `src/SessionMachine.cpp` (`SessionClock`)

Speed menu, sound and what a guest can see: [clock-host-pacing.md](clock-host-pacing.md). Lock rules:
[conventions](../conventions.md).

## Modes

`POM2_CPU_CLOCK_HZ = 1 022 727` (14.31818 MHz / 14). The 65-cycle "long cycle" TV alignment is NOT modelled.

| Mode | Worker |
|---|---|
| **Stopped** | 50 ms idle |
| **Running** | `cyclesPerFrame` per frame tick, paced by `frameIntervalNs` = frame / clock: 60.05 Hz NTSC, 50.08 Hz PAL |
| **Step** | one instruction |

- `M6502::step()` hands each instruction's cycles to `Memory::advanceCycles()` itself, so paddle RC stays synced.
  `M6502::run(maxCycles)` returns the *actual* total, which the worker only counts against its budget.
- A single `stateMutex` guards CPU + Memory.
- CPU → audio/UI events carry an `emuCycles` stamp; consumers measure cadence in CPU cycles, never in wall-clock frames:
  disk turbo collapses wall-clock gaps to zero across an audio-buffer tick.
  Canonical example: `FloppySoundDevice::drainCommands` uses the stamp passed by `DiskIICard::seekPhaseW`.

**Disk turbo** is a transient override of the worker's budget (`setTurboOverride`, ~60× while a drive streams). It is neither
host pacing nor an accelerator, and the device clocks never see it: `applyAcceleratorClock` reads the speed menu's base budget.
It is invisible to the guest, whose every time base is emulated cycles. What one hears keeps the speed menu's k, each source
dropping what the host cannot play in time ([backlog rule](clock-host-pacing.md#sound)).

## Run control (`controller_mode_races`)

- `workerAlive_` tells a live worker from a dead-but-joinable one. After the exception barrier caught a throw, the next resume
  reaps the corpse and spawns a replacement (`ensureWorkerThread`). **Every resume must go through it**, not only
  `start()`: toolbar Play, Machine ▸ Run, the palette, the kiosk menu, the debugger, a Step and a boot use `setModeGated` /
  `runAfterBoot`. Otherwise `workerParked_` is cleared for a thread that never sets it again and the next `stop()` spins for
  ever.
- The park waits (`waitUntilParked`, `waitUntilParkedHard`) count a dead worker as parked, so Quit never spins on one.
- `workerThreadMtx_` guards the `std::thread` object: a resume may come from the UI, AI or CLI thread.
- The worker retires its Step with a `compare_exchange`, so a Run pressed right after a step is not overwritten.
- `setMode(Stopped)` cancels `stepsPending`; every resume in `bootFromSlot` un-suspends the audio bus like `setMode`.

## Clock sources

| Number | Set by | Nature |
|---|---|---|
| **Video standard** (`setStandardClock`) | the profile | the machine's |
| **Accelerator multiplier** | Zip Chip, FASTChip //e, //c Plus's 4× (registers in the core snapshot), TransWarp (its card record); read at each CPU slice's start (`chunkMultiplierLocked`), fanned out by `applyAcceleratorClock` | machine state |
| **Base budget** (`baseCyclesPerFrame_`) | speed menu ×2/×4/×8, `--speed`, `--cpu-max` and the MAX slider's 1 000 000, slow motion's 50 %-0.1 % | host pacing, **never saved** |

`applyClockLocked` fans out:

| Call | Value | Used by |
|---|---|---|
| `setCpuClock` | standard × pacing × multiplier | the cards' audio replay cursors, the speaker |
| the same without the multiplier | standard × pacing | the cassette (the deck runs on the crystal), the 5.25" drive noise |
| `setMachineCpuClock` (`machineCpuHz`) | standard × multiplier | the cards' own time: timers, chips, crystals |
| beam ratio | 1 / multiplier | the video clock |
| `SlotBus::cardClockMultiplier` | multiplier (1 after `setVideoStandard`) | the slot bus's record |

**A change of speed ENDS the slice where it happens**, so it takes effect on the next instruction boundary at any pacing:

- the access that switches the chip or opens a slow-down window (`Memory::accelRead` / `accelWrite`; the TransWarp's `hitSlot`,
  `$C074`, window end) → `Memory::requestSliceEnd` → `M6502::stop`, which the run loop tests per instruction;
- a socket chip's window running out is a slice boundary (`speedChangeAt`, `Memory::cyclesToAcceleratorChange`).

**Sessions.** The multiplier is saved in the `BUSCLOCK` section. `restoreSession` puts it back through `SessionClock`:
`machineClockHzAt` for the records checked before anything is replaced, `applyAcceleratorClock` once the core is in and before
the first card record, on a rebuilt machine and on the running one alike. A recording or a playback of host input ends
there first (a playback pins the clock to its recording's). A rebuilt machine keeps the host's pacing as a factor of the
frame: ×2 of NTSC becomes ×2 of PAL, MAX stays MAX.

## Chips with their own time base

None of these clocks is the 6502's:

| Chip | Clock | Evidence |
|---|---|---|
| Porte Parole's MEA8000 | 4 MHz quartz | [B] its manual, Annexe 5 |
| SSI263 (every Apple card) | XCK = the slot bus's phase 0 | [B] SSI 263A data sheet p. 2-3 for the frame formula; [D] AppleWin's log formula for the wiring |
| Echo+'s TMS5220C | nominal 640 kHz | [B] TI TMS5220C §3.1, ROMCLK at 160 kHz for 8 kHz speech. The C supports an external clock and an optional mask-selected ceramic resonator. [A] The traced 1984 board uses RC with R19 and trimmer RV3. [F] Measuring ROMCLK would establish its actual trim |

- Under an accelerator they keep real time. Under host pacing they count the MACHINE clock, not the paced one: otherwise at ×2
  a phoneme or an LPC frame lasts half as long in the guest's time as its program expects, and a record saved at one pacing is
  another timeline at the next.
- The AYs and 6522s count the bus clock. The speaker, the cassette and the DACs (S.A.M., MEGA Audio) are driven by the 6502 and
  follow it. The A.L.F.'s SN76489s have no machine-visible timing state.
- Old records: the Porte Parole's states its clock and is converted once at load; the SSI263's remainder (a fraction) does not
  depend on the clock, nor in practice does the TMS5220's phase. An old record saved at another pacing than ×1 times its
  current phoneme in the machine's clock.

Pinned by `porte_parole_card` (§ 9), `echoplus_card_smoke`, `echoplus_tms5220` and `session_catalog` (a machine with every speech
chip loads in place at ×2, 50 %, 0.1 % and MAX byte for byte).

## CpuClock: provenance of the PAL and NTSC clock constants
Source: src/CpuClock.h (VideoStandard, POM2_TIMING_NTSC, POM2_TIMING_PAL)

An Apple II scanline is 65 CPU cycles but 912 MASTER-clock periods, not
910: 64 cycles of 14 periods plus one stretched "long cycle" of 16. That
long cycle is why the NTSC machine's line rate is the famously off-spec
15 699.8 Hz (→ 59.92 Hz frame), and why its true long-cycle-AVERAGED CPU
clock is 14 318 180 / 912 × 65 = 1 020 484 Hz.

[B] Jim Sather, `Understanding the Apple II` (1983), p. 3-3, Table 3.1 p. 3-4, p. 3-12, p. 8-28 (page images):
"The normal 6502 machine cycle lasts 14 PERIODS or about .978
microseconds. The long cycle lasts 16 PERIODS or about 1.12 microseconds.
There are three frequencies involved here: the primary frequency at which
the 6502 is operated for 64 out of 65 cycles, 1.0227 MHz; the secondary
frequency at which the 6502 operates for 1 out of 65 cycles, .8949 MHz;
and the composite frequency which actually is the number of machine cycles
per second, 1.0205 MHz." Ch. 8 says 912 again from the other side: "560 out
of 912 14M periods are displayed in a horizontal cycle (remember the long
cycle)". And ch. 3 gives the long cycle its REASON, which is also why POM2
does not need to model the stretch: there are 3.5 COLOR REFERENCE cycles in
a scanner cycle, so the burst phase alternates 180° every cycle and would
alternate every LINE too, 65 being odd — "by delaying video shift timing
half a color reference period once every horizontal line, the same
beginning phase relationship occurs every horizontal line." POM2's renderer
restarts each line at the same phase, which is that effect; and a 6502
counting cycles sees 65 either way, because the long cycle is one cycle,
merely a longer one.

**A definitional inconsistency POM2 keeps.** `POM2_TIMING_NTSC` is the 64-of-65 frequency (1 022 727 = 14.31818/14,
Sather's "primary"), while PAL is the long-cycle AVERAGE (1 015 625). The
two lines are therefore not the same KIND of number. Sather's composite —
the one that "actually is the number of machine cycles per second" — is
1 020 484 Hz for NTSC, so POM2's NTSC cycles→seconds conversions (audio
queues, SSI263 phoneme lengths, the cassette) run 0.22 % fast against real
hardware where the PAL ones do not. NOT changed: 0.22 % is inaudible, the
constant is documented in CLAUDE.md and pinned by a dozen tests, and the
emulated BEAM is unaffected — `advanceCyclesVideo` and `floatingBus` derive
the scanline from 65 × 262 = 17 030 cycles, not from this. What would be
gained by changing it is a correct wall-clock frame rate (59.92 Hz rather
than 60.05) and conversions that match the silicon on both standards.

The PAL crystal 14.250450 MHz was chosen so that the SAME 912-period line
lands exactly on the PAL broadcast line rate: 912 × 15 625 = 14 250 000.
So for PAL the long-cycle average is simply 15 625 × 65 = 1 015 625 Hz —
`POM2_TIMING_PAL`, accurate to 0.003 % of 14 250 450 / 912 × 65.

Cross-check of the alternatives:
  * 14.25045/14 = 1 017 889 Hz is the NAIVE divider — it ignores the long
    cycle and is 0.22 % fast.
  * [D] MAME's `m_pal ? 1016966 : 1021800` (apple2e.cpp:1485 @ mame0289) is
    NOT long-cycle-averaged either:
    1016966/1021800 == 14250450/14318180, i.e. MAME scales its NTSC figure
    by the crystal ratio, and that NTSC figure is itself 0.13 % above the
    true 1 020 484. MAME's PAL number inherits the same 0.13 % error.

MAME oracle for European //e PAL work is `apple2eefr` (enhanced France),
NOT the US `apple2ee`. Its `-listxml` screen reports the true PAL geometry:
  vtotal=312, refresh=50.146252 Hz, pixclock=14 237 524 Hz (≈14.2375 MHz),
  CPU W65C02 @ 1 016 966 Hz (= pixclock/14). Use that machine for
  like-for-like DIX / French Touch captures; `apple2ee` is NTSC-only.

**Which PAL clock is right? Five candidates, no settled answer.**
This matters because DIX / French Touch is PAL-timed and beam-raced, so a
0.1 % clock error walks a raster effect across the frame. Checked against
primary sources 2026-11-01 (do not "correct" POM2 toward MAME here):

```
  1 015 625 Hz  POM2. The PAL LINE RATE derived exactly: 15 625 Hz
                (625 lines x 25 Hz) x 65 cycles per line. No rounding.
  1 016 966 Hz  [D] MAME `A2PAL_1M_CLOCK`, apple2e.cpp:222-224 @
                6676d572 (2026-09-02, after mame0289), under
                `// FIXME: some of these values are probably wrong`; at
                mame0289 the same value is a bare literal (apple2e.cpp:1485)
                with no FIXME. Its NTSC sibling there is 1 021 800, not the
                1 022 727 POM2 and everyone else use, which is a second
                reason not to treat that block as an oracle.
  1 017 889 Hz  The crystal divided by 14 (14.250 450 MHz / 14), i.e. the
                NTSC board's divider applied to the PAL part. [B] Apple's
                French //e manual p. 145 (page image) prints this kind of
                figure for phi0, 1.017989 MHz (a digit off: its own Q3,
                2.03578 MHz, halves to 1.01789): the rate of 64 cycles of
                65, Sather's "primary", not the cycles per second.
  ~1 015 300 Hz MEASURED on a real PAL //e — "1.0153 MHz on a good 12
                digit counter using a 100 ms gating time"
                [A] afrb2, applefritter "PAL IIe cassette interface"
                (node/33654, post #7 "Scope tests", 2024-02-06).
  1 015 650 Hz  MEASURED on a real PAL //e rev B, logic analyser, 4 ns
                samples — [A] S. Champailler's captures in AccurApple
                (gitlab.com/wiz21/accurapple @ 69f45f3, AGPL: only the
                numbers are used). composite/tests/logic_ana/lagr/
                palhal2.csv, PAL/HAL-PHASE0: 1 015 649.5 Hz averaged over
                57 whole lines, with ONE long cycle (16 periods of 14M
                instead of 14) exactly every 65 cycles — 912 periods a
                line. logic_ana/palhal2.csv (another capture, same name):
                1 015 649.8 Hz over 23 lines; logic_ana/palhal.csv,
                PAL/HAL-14M: 14 250 350 Hz, x 65/912 = 1 015 650.
                Counted again on 2026-12-30 on the public copy at Software
                Heritage (origin gitlab.com/wiz21/accurapple.git, revision
                6add7ec1, 2025-01-26, older than 69f45f3); GitLab's
                repository pages answer 404 since that day. The analyser's
                timebase tolerance is not stated there.
```

So the PAL board's divider is 912 crystal periods a line of 65 cycles
(64 x 14 + 16: the long cycle), and the nominal crystal gives
14 250 450 x 65 / 912 = 1 015 657 Hz. POM2's 1 015 625 (the line rate
taken as exactly 15 625 Hz) is 25 ppm below the trace and 32 ppm below
that nominal figure — the board's line rate is 15 625.4 Hz, not 15 625.

Distance from afrb2's counter reading: POM2 +0.032 %, MAME +0.164 %,
crystal/14 +0.255 %. So that reading
favours POM2's figure, by 5x over the MAME value cited above ([D], not an
oracle) — and it also says the PAL board does NOT simply divide its
crystal by 14, since 14.250 450/14 misses the measurement by the most.

**What is not known.** Two //e boards agree with POM2 — the trace to
25 ppm (inside an unstated analyser tolerance), afrb2's counter to 0.03 %.
Whether the constant should be the nominal 1 015 657 is the open 32 ppm:
[F] for a given board, settled by a counter with a stated timebase on phi0.
Both figures exist: [B] Sather, Understanding the Apple IIe p. 3-17 (page
image) — discrete-oscillator PAL boards use a 14.25045 MHz crystal
(-> 1 015 657 Hz), and "Apple has developed a hybrid oscillator which is
used in the Apple IIc ... the export version ... is 14.25 MHz" (-> exactly
1 015 625, POM2's figure). The AccurApple trace (14 250 350 Hz) is a
discrete board. The //c PAL is not measured; Sather puts it on the hybrid.
A ][ / ][+ on PAL timing takes the same figure. [B] Apple II Reference Manual
(1979) p. 10 (page image): the 50 Hz "Eurapple" modification "requires the
installation of a different main crystal". Sather's 50.32 Hz (UtA II p. 3-12,
page image) keeps the 14.31818 MHz one: jumpers alone. [A] (by report)
It is marked 14.250450: two taken from European Apple IIs (CVT, applefritter node/33137
#21, 2023-03-04), which ran at 14.2383-14.2472 MHz in that 7404 oscillator, rebuilt on
a test board with six different chips: 0.02 to 0.08 % under POM2's figure at 912
periods a line. [F] A given Europlus. Settled by: a counter on its 14M. Until then,
expect ~0.13 % drift when diffing a DIX capture against `apple2eefr`, and
do not move POM2's constant on the strength of that diff.
