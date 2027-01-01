# Phasor (Applied Engineering)

How does the Phasor decode its modes, its four AYs and its two speech chips, and how is its sound timed and mixed?

Files: `src/PhasorCard.h/.cpp`, `src/MainWindow_Phasor.cpp`; shared with the Mockingboard: `src/Via6522.h`, `src/Ay3_8910.h`, `src/AyPsgSynth.h`. Speech chip: [audio-ssi263.md](audio-ssi263.md).

Dual-mode successor to the Mockingboard: 2× 6522 VIA + 4× AY-3-8913 (12 voices) + 2× SSI
263AP. VIA timing and AY register-bank decoding are the Mockingboard's own code.

## Address map (s = slot)

```
MB mode:      A7 selects VIA1 / VIA2 over the whole $Cs00-$CsFF page
Native mode:  A4 selects VIA1, A7 selects VIA2; both set broadcasts to both
Echo+ mode:   every 16-byte window maps VIA2 (AY3 / AY4)
Other modes:  no VIA selected
$C0(8+s)0..F   Mode soft-switch (responds to BOTH reads and writes)
```

**Mode soft-switch** (AppleWin rules). Read OR write to `$C0(8+s)X` triggers the update;
the address, not the data, drives the mode bits: `if offset & 0x8` clear mode bits 2:0, then
`mode |= offset & 0x7`. Power-up = `PH_Mockingboard` (0).

| Canonical access | Mode |
|---|---|
| `$C0(8+s)8` | 0 = Mockingboard compatible |
| `$C0(8+s)D` | 5 = Phasor native |
| `$C0(8+s)F` | 7 = Echo+ |

## Chip-select decode (native and Echo+)

```
chip_sel = (~(port_b >> 3)) & 3
  0  no AY selected      (PB3=1, PB4=1)
  1  secondary AY        (PB3=0, PB4=1)  → VIA1: AY2; VIA2: AY4
  2  primary AY          (PB3=1, PB4=0)  → VIA1: AY1; VIA2: AY3
  3  BOTH AYs broadcast  (PB3=0, PB4=0)
```

**Native GAL.** AppleWin's hardware notes at `6c579da5bd94`, `Mockingboard.cpp:237-262`,
define the behaviour beyond those pins: a secondary LATCH addresses/selects both AYs, a
primary LATCH deselects secondary, and a primary READ/WRITE also reaches a still-selected
secondary. Simultaneous reads OR the driven bytes; an undriven read floats high. Both
selected WRITE paths are deduplicated so an envelope store retriggers once per AY. Echo+
keeps independent address latches. GAL deselection uses reserved bit 6 of each AY latch byte,
retaining PHS v1/v2 snapshot offsets; older blobs have no deselection bit, and their next
LATCH establishes the hardware state. `phasor_card_smoke` pins the GAL, snapshot and 128
page/mode cases.

**`PH_Mockingboard`: the chip-select bits are ignored.** Each VIA drives its primary AY only
(AY1 / AY3); the secondary AYs (AY2 / AY4) cannot be written and keep playing whatever they
were left with, matching the real card's compat default. This lets a vanilla Mockingboard
driver run unchanged.

**AY reset.** PB2 drives both AY reset pins of its VIA pair in every mode, including
Mockingboard compatibility, regardless of PB3/PB4. AppleWin `6c579da5bd94`,
`Mockingboard.cpp:253,331-335`, records this hardware correction to MAME's native-only
secondary reset; see [AppleWin #1197](https://github.com/AppleWin/AppleWin/issues/1197). Both
register banks and audio generators reset through the stamped queue. `phasor_card_smoke`
checks both VIAs, both modes and all four select masks; `phasor_timeline` compares a
compatibility reset against a native reset after returning to native mode, with an audible
secondary chip.

## The cycle-stamped queue

The Mockingboard's queue (`AyRegEvent`, `queueAyEvent` on every accepted store and /RESET
strobe; `invalidateAyTimeline` on reset, snapshot load, a backwards jump over 1024 cycles and
queue overflow) and the same replay cursor: `liveRegs[4]` seeded from the snapshot of the
banks (under the parent mutex) on the first fill and after a break, advanced by the stamped
events as the cursor walks the emulated clock one output sample at a time, trailing the
producer by two 20 ms bursts.

- **The AY clock scale is a timeline quantity**: `applyModeSwitch` syncs and stamps a
  `kRegClockScale` pseudo-register; the audio thread carries `liveClockScale`, advanced by
  `applyEvent`, and re-derives its per-sample tick rate mid-buffer
  (`phasor_mode_scale_timeline`).
- **/RESET is stamped on the falling edge only** (`ayResetHeld_[4]`, the Mockingboard's gate):
  holding PB2 low across a run of writes is legal and must not flood `kMaxAyEvents`.
- The render loop bounds `pending` as the Mockingboard's does, dropping by *applying*, so the
  register bank stays coherent.

`phasor_timeline`: channel A's volume toggled every 1000 cycles must render at the written
frequency, in both modes.

## Audio

**Clock scaling.** `clockScale() == 2` in `PH_Phasor`, 1 in MB / Echo+. It multiplies the AY
input clock (tone, noise and envelope steps), so the same register values sound one octave
higher in native mode ([A] heard on a real Phasor, AppleWin issue #1197; not scoped,
`PhasorCard.h`).

**Synth.** The shared AY core per chip: integer tone counter + fractional accumulator (no
float-aliasing drift), 17-bit LFSR noise with prescale (clock/16/NP effective LFSR rate),
4-flag envelope state machine (set_shape on every R13 store, same-value re-stores included).
It seeds `noiseOut` from `m_rng & 1` with `m_rng = 1`, as MAME does ([D]; the 8910 netlist and
a measured 8913 differ, `AyPsgSynth.h`), so a drum hit right after a /RESET strobe keeps its
attack (`ay_noise_reset_state`). Outside the points where POM2
follows the die ([audio-ay-psg.md](audio-ay-psg.md#the-8910-die)), it agrees with a MAME-verbatim
reference: all 16 envelope shapes, the LFSR's first 1 024 outputs and its 131 071
period, tone at period 0, all 64 R7 mixer values, the read masks byte for byte, the volume
table within 1 dB, the band-limiting budget, the stereo fold-down.

**Sides and level.** L = AY1+AY2, R = AY3+AY4; each side divides by 6 (2 chips × 3 channels ×
peak 1.0), mono fold-down `0.5 × (L + R)`, so a maxed-out native signal sits at 1.0 before the
volume knob. In `PH_Mockingboard` only AY1 + AY3 receive strobes, so the mix sits ~6 dB lower
than a real Mockingboard and the user compensates with the volume slider: a dynamic divisor
would clip when native software drives all 4 chips at full amplitude.

**Echo+ mode** sends the second VIA's two AYs to both speakers; the first VIA's, no longer
addressable, keep sounding on the left ([A] mb-audit issue #11). A routing flag shares the
stamped clock event, so MB-to-Echo transitions arrive at the audio cursor even though both
modes use a 1x clock. Host mute preserves generator, filter and event progress;
`phasor_timeline` checks muted/audible twins in all three modes, stereo duplication and a
future Echo transition.

## Speech (two SSI 263AP)

| Mode | Decode and IRQ |
|---|---|
| native and compatibility | A6 / A5 select primary / secondary writes, independently of the VIA aliases |
| native | reads require A7=A4=0, expose D7 over floating low bits and follow AppleWin's secondary precedence when both are selected; requests OR directly into the slot IRQ |
| compatibility | primary → VIA2.CA1, secondary → VIA1.CA1 |
| Echo+ | access and speech IRQ hidden; oscillators and audio continue |

Each chip speaks on ONE side, at 0.5: the primary ($Cs40, the only chip the card shipped with)
on VIA1's, the left, the secondary ($Cs20) on the right. [B] AE's manual pp. 6 and 24: the
fitted chip speaks from channel B alone, the empty socket is channel A's; [F] which side is B,
and the level (`PhasorCard.cpp`). POM2 populates both sockets; the second is silent until a
program writes it. A mono host folds speech like the AYs, 0.5 × (L + R). Both voices share the
PSG replay cursor. Warm reset keeps the registers: [audio-ssi263.md](audio-ssi263.md#warm-reset).

`phasor_speech_cases.cpp` pins the decode, clock, IRQ, reset, snapshot and future-audio
contracts (routing against AppleWin 6c579da5bd94, re-read unchanged at 3f2fe6612d; reset
against the data sheet).

**Snapshot.** PHS v3 appends both speech snapshots, accepts v1/v2 with silent speech defaults
and preflights all section lengths before replacing live state.

## Panel and smoke test

Devices ▸ Sound ▸ Phasor: a header line with the slot and mode, the AY clock multiplier, which
AYs the mode makes accessible and the slot /IRQ (in MB-compat "AY1 and AY3 are inaccessible",
**0-based**: AY2/AY4 in this page's naming); an AY Inspector header; tabs Voices, IRQ & timers,
VIA, Registers (one AY, optionally compared with another, differences highlighted) and Bus
(volume, per-VIA writes, per-AY writes/resets, the $C0(8+s)8 / $C0(8+s)D mode-switch
addresses).

`phasor_card_smoke`: dual-VIA register layout + mirrors, mode soft-switch decode, MB-compat
routing (primary AY only), native chip-select decode (4 cases: pri/sec/both/none), telemetry
counters, 4-AY non-silent mix + mute path, clockScale ×2 pitch doubling measured by
zero-crossing (target 2.0, observed ~2.01).
