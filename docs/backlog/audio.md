# Backlog — Audio

[Planning index](../../TODO.md) · [Scope decisions](../decisions/project-scope.md)

Reorganised 2026-10-05. Priorities are inherited from the original TODO;
older reports are **To verify**, not confirmed defects on current main.
Before implementation, reproduce the described behavior on current main and
record the result. If already resolved, remove the active entry and link its
resolution in the changelog. Frozen work requires a named software need or
an explicit request before scheduling.

<a id="historical-findings"></a>

## Task index

| Task | Priority | State | Subject |
|---|---|---|---|
| [AUDIO-011](#audio-011) | 🟠 | Needs hardware oracle | Bug hunt #16's speech residue |
| [AUDIO-012](#audio-012) | 🟡 | Needs an electrical capture | Speaker cone response (no physical model) |
| [AUDIO-003](#audio-003) | 🟡 | Measured 2026-12-15; default level is the owner's choice | Compare Mockingboard output level with MAME |
| [AUDIO-005](#audio-005) | 🧊 | Frozen — triage 2026-10-28 | Analog output stage. |
| [AUDIO-006](#audio-006) | 🟢 | Confirmed (design); not measured | Mutex contention. |
| [AUDIO-004](#audio-004) | 🧊 | Frozen | ayumi-grade resampling |
| [AUDIO-008](#audio-008) | 🧊 | Frozen | 8-bit DAC (Marczewski) |
| [AUDIO-009](#audio-009) | 🟢 | Implemented 2026-11-18; Ultima V run pending | Passport MIDI Music Card |
| [AUDIO-014](#audio-014) | 🟢 | Updated 2026-12-13 from die measurements | AY-3-8913 voicing option |
| [AUDIO-015](#audio-015) | 🟠 | Ready | Votrax SC-01A on the Mockingboard Sound/Speech I |
| [AUDIO-016](#audio-016) | 🧊 | Frozen | Vista Music Machine 9 |

<a id="audio-011"></a>

## AUDIO-011 — Bug hunt #16's speech residue

**Priority:** 🟠 · **State:** Needs a hardware oracle ([triage 2026-10-28](../audits/backlog-triage-2026-10-28.md)): recordings of a real SSI263 are required for inflection, articulation and output levels.

**Acceptance criterion:** Verify the remaining SSI waveform/reset and
Phasor speech behavior against a stated oracle. Echo+ TMS5220C synthesis is
implemented; its independent board/pin-timing validation remains separate
from the SSI263 work.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-1952),
[DEV SSI263](../../DEV.md#ssi263--echo-street-electronics), CHANGELOG 2026-10-17.

Resolved against AppleWin `6c579da5bd94`: power-on DURPHON=$C0/FILFREQ=$FF,
CTL-latched mode/IRQ selection, repeated requests, Sound II's SSI enable
gate on VIA2.CA1, silent playback continuity and PCM-derived durations.
Both timer and renderer now use the primary `Update()` read/average/skip
loop. The old debug-log formula and the differing debugger fallback are
not timing oracles. All 64 codes, four DUR values, two function classes and
three CPU clocks have independent waveform/duration checks; future CTL
mode events and mid-phoneme acceleration changes are pinned too.
Sound II now preserves its disconnected SSI263 across bus RESET while
clearing VIA/AY state, including pending audio events and CA1 request
behavior. Cold boots use a separate power-cycle hook and clear speech.
The separate Phasor PSG pass corrected native GAL selection/latch/read
routing, full-page VIA decode, Echo+ single-VIA/stereo operation and host
mute continuity, with AppleWin hardware notes and timeline regressions.

**2026-10-27:** the A/!R period follows the SSI 263A data sheet —
4096 × (16 − R) × (4 − D) XCK periods, XCK = the slot bus's phase 0
(1.0227 MHz NTSC, 1.0156 MHz PAL) — instead of the PCM sample length, so
the rate nibble now changes the guest's IRQ cadence (`ssi263_smoke`,
`ssi263_phoneme_map`). MAME has no SSI263 to port: its `ssi263hle.cpp` is
a placeholder driving a Votrax SC-01 ("completely wrong", its own header),
used only by Thayer's Quest, and it ignores inflection, rate, articulation,
amplitude and filter frequency.

**2026-11-29:** re-audited against AppleWin `3f2fe6612d` (PR #1536, which
deleted the recorded phonemes for a parameter-ROM synthesiser), Appletini ONE
`d225b751` and the SSI 263A data sheet. Fixed: RATE is live for each of a
phoneme's sixteen slots; a warm reset (PD/RST) keeps the registers, as the
data sheet says, instead of AppleWin's wipe. A third voice,
`ssi263_voice = native` (`Ssi263Native.h/.cpp`, pinned `ssi263_native`),
ports AppleWin's synthesiser and is the default whenever the SSI-263A
parameter ROM (`roms/ssi263a.bin`) is present — the one voice measured
against real SSI 263 AP chips (Appletini's capture, as reported). Pin table
in [DEV](../../DEV.md#pin-table-re-audited-2026-11-29).

Remaining:

- **The parameter ROM is not in `pom2_firm` yet** (owner): add
  `roms/ssi263a.bin` to the archive, then give it a `RomFetchEntry`
  (archive-only; `rom_fetch_test`'s `archiveOnly` set) and drop its line from
  `check_ctest_skips.sh`'s ALLOW list.
- Validate the voices against a recording POM2 can hold: Appletini's capture
  is reported, not public. Its residuals (voiced TH too bright, frication too
  strong, AMP not darkening the tone) belong to the native model; the
  recorded samples stay at a fixed pitch. The [guest recordings comparison](../audits/casso-peripheral-scenarios.md#ssi-263-phrase-recordings) now measures vowel pitch and phrase spectral balance. The formant voice is unmeasured.
- The [D7 regression](../audits/casso-peripheral-scenarios.md#d7-during-a-pending-phoneme) now covers a different phone written during a pending response with stable RATE and DUR. The latch behavior for writes that also change timing remains open.
- Whether the Mockingboard C wires RESET to pin 18 ([F], a scope); the
  older SSI263P reset quirk and Cricket reset behaviour still need a
  hardware/firmware comparison.
- Phasor now implements both SSI263APs, address aliases, native direct
  IRQ/compatibility CA1 routing, cycle-stamped audio and PHS v3 rewind.
  Its mono speech sum with headroom is a mixing approximation; physical
  output levels/routing still need independent hardware measurements.
- `echoplus_tms` now implements the real VIA/PSG decode and TMS5220C
  FIFO/LPC synthesis (2026-10-18). Independent board audio and analog output
  calibration remain open; see [DEV](../../DEV.md#echoplustms5220card).

<a id="audio-001"></a>
<a id="audio-002"></a>

AUDIO-001 and AUDIO-002 were reproduced and resolved on 2026-10-17:
mute preserves speech playback time on Cricket/Echo and Sound II, and the
Cricket/Echo callback applies a 5 ms gain ramp without scratch allocation.
See [CHANGELOG](../../CHANGELOG.md#2026-10-17--speech-keeps-its-place-while-muted)
and `ssi263_speech_timeline` for the audible-reference regression.

<a id="audio-012"></a>

## AUDIO-012 — Speaker cone response

**Priority:** 🟡 · **State:** Needs an electrical capture (opened 2026-11-08).
POM2's speaker is MAME's ideal path: a two-level step, band-limited, DC
blocked (`SpeakerDevice.h`). A real cone does not follow a step; it rings.

**Evidence so far.**

- [A, acoustic] S. Champailler (Accurapple, gitlab.com/wiz21/accurapple @
  69f45f3, `speaker/real_2e/one_tick.wav`, AGPL, not copied): one `$C030`
  click of a real //e, through a microphone. Read off by POM2 on
  2026-11-08: a first swing of about 2 kHz, then a ring at 430-460 Hz whose
  amplitude falls to about a quarter in 15 ms.
- [D] Accurapple models the cone as two damped oscillators, 3875 Hz then
  480 Hz, fitted to its recordings (its `speaker/maths.lyx`, CC BY-NC-ND).
  The 480 Hz ring agrees with the click above; the 3875 Hz does not.
- [F] Every recording in that repo is acoustic (phone, webcam, desk mic): the
  room, the mic and the phone's own processing are in the numbers, which is
  why the two disagree on the first swing.

**Why not implemented.** A model tuned on one phone recording would be a
grade-F voicing presented as the machine's. It would move POM2 away from the
silicon, not towards it.

**Acceptance criterion.** A scope capture ACROSS the speaker terminals (or of
the driver transistor's collector) for a single `$C030` toggle and for a
known square, on a real //e; then a model fitted to that, behind a setting,
with the capture's numbers pinned in a test.

<a id="audio-003"></a>

## AUDIO-003 — Compare Mockingboard output level with MAME

**Priority:** 🟡 · **State:** Confirmed open ([triage 2026-10-28](../audits/backlog-triage-2026-10-28.md)): re-record MAME with each source isolated through one output mapping.

**Acceptance criterion (after revalidation):** Measure the same AY register stream through both output chains and record gain and bass response relative to the speaker.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-1376). Original dates and estimates are retained below.

Raised by "il reste des choses à améliorer au niveau des basses". The
2026-08-02 sweep measured the whole card render chain against MAME and found
it already correct down to 27.5 Hz — volume table within 0.0007 of Westcott's
data, linear channel sum matching `a2mockingboard.cpp`, box integrator with a
sinc gain of 1.0000 below 100 Hz, no stereo cancellation. The one real gap
was the DC blocker (1-pole where MAME uses a 2-pole Butterworth), now ported,
worth ≤0.8 dB below 80 Hz.

That is almost certainly **too small to be what is actually heard**, so the
remaining suspect is level rather than frequency response: POM2 normalises
the per-side chip sum by `/3` (Mockingboard) and `/6` (Phasor), while MAME
routes each AY channel through `add_route(ALL_OUTPUTS, "speaker", 0.5, ch)`.
Those are different scalings, and a card that sits low against the speaker
and disk channels reads as thin. Wants a numbers-first comparison of POM2's
end-to-end output level against MAME's for the same register stream, not more
tuning inside `AyPsgSynth.h`. → `CHANGELOG.md` 2026-08-02.

**2026-10-18 calibration:** The original "card sits low" diagnosis was not
confirmed for a single full-scale tone. At shipped defaults, POM2's AY and
speaker were almost equal in RMS. MAME's Apple II configuration routes AY
channels at 0.5 and the speaker at 0.4; its AY resistor model (1 kOhm load,
Westcott table) gives levels 0.0590383 and 0.2987533 at amplitudes 0 and
15. A 50%-duty tone therefore gives an AY/speaker RMS ratio of 0.2996. The
new `audio_stereo` check renders both POM2 chains at their defaults and
measures 0.2940. The speaker nominal amplitude is 0.4; new Mockingboard
instances default to 0.35, while saved volume values remain authoritative.
`speaker_audio_quality` and `mockingboard_audio_quality` remain green.

The comparison is against MAME's published signal model and routes, not a
captured MAME WAV: the local MAME installation lacks the Apple IIe ROM set.
Keep the broader item open for a same-program recording and a listening or
hardware check before changing bass response or speech balance.

**2026-10-27 MAME recording.** MAME 0.288 ran `apple2ee -sl4 mockingboard`
from the repo's own dumps (system halves of `apple2e.rom`, the 4 KB
`342-0265-a.chr`) plus zero-filled placeholders for the keyboard ROM and
`sc01a.bin`, which it accepts with a checksum warning and which this
measurement does not use. A Lua autoboot script ran a 50 % speaker square
from a 6502 loop, then a full-scale AY tone written straight to the VIA,
and `-wavwrite` captured both. MAME 0.288 writes a five-channel output
mix: the mono speaker landed on channel 0 (RMS 0.0955), the AY tone on
channels 0/1 (0.0331 / 0.0991). Those per-channel gains come from MAME's
output mapping, not from the cards, so the raw ratio (≈1.0-1.1) is not
comparable with the model's 0.30 yet. Next step: fix the output layout
(or tap the two devices' streams) so both sources go through the same gain.

**2026-12-15 isolated recordings.** MAME 0.288 `-wavwrite` writes each
speaker device to its own channel (0 = the //e speaker, 1-2 = the card's
left/right), so one source per run is already isolated. Same program on both
emulators (a 250 Hz 50 % `$C030` square, then AY1 tone A at volume 15,
period $100), AC RMS over two seconds:

| | Speaker | AY tone | AY/speaker |
|---|---|---|---|
| MAME 0.288 `apple2ee -sl4 mockingboard` | 0.1089 | 0.1244 | **1.14** |
| POM2 (`pom2_headless --mockingboard 4 --wav`) | 0.1978 | 0.0581 | **0.29** |
| AppleWin `d3c98bae` (read from the code) | ~1.0 | ~0.22 | **~0.22** |

The 2026-10-18 figure of 0.30 misread MAME. Its Mockingboard keeps the
AY's default `AY8910_LEGACY_OUTPUT`, the normalised table `(n-0.25)*0.5`
(`ay8910.cpp:1580`, `:848` @ mame0288), not the 1 kOhm resistor levels.
Its speaker loses about 5 dB because `spkrdev.cpp:392` divides the sinc
kernel by the sum of |coefficients|. Both are MAME conventions [D].

The iron fixes no ratio. Sources found:
- [A] Photos of real cards (ReActiveMicro v1a docs p. 7): the A/C drives two
  external 8-ohm speakers through LM386N-3 amps with one trimmer per
  channel. Rev D adds an "APPLE SPEAKER" header that routes the beep through
  the card.
- [B] //e schematic Fig. 7-14b: the speaker is driven by an MPSA13 through
  75 ohms, AC-coupled. [F] That is about 5 mW into the 7.6-ohm coil
  (Sams CC10, OCR). The Mockingboard's amplifiers are rated 0.5 W.
- [F] The only fixed ratio is the Rev D mix network. Read off a clone
  schematic, it puts the AY at about 1.6x the speaker (the schematic and
  the BOM disagree on R18).

No recording compares the two. POM2's default stays at 0.30, labelled
[F] in `audio_stereo`, until the owner chooses. Settled by: a scope
capture of a Rev D's AUDIO OUT into 8 ohms with the beep routed through
the card (a 50 % `$C030` square, then one AY channel at volume 15; the
trimmers act on both, so the ratio does not depend on them).

<a id="audio-005"></a>

## AUDIO-005 — Analog output stage.

**Priority:** 🧊 · **State:** Frozen — [triage 2026-10-28](../audits/backlog-triage-2026-10-28.md). No model in MAME or POM2 and no calibrated reference. Reopen with a scope capture of a Sweet Micro board's output for a known AY square, frequency and level.

**Acceptance criterion (after revalidation):** Require a hardware waveform reference before choosing an analog-stage model; compare the approved model with that reference.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-1442). Original dates and estimates are retained below.

- 🟢 **Analog output stage.** The real Sweet Micro board's LM386 pair
  makes the output *triangular*, not square (deater's scope capture:
  `deater.net/weave/vmwprod/chiptune/mock_problem/`). No emulator models
  it and there is no MAME oracle, so it would have to be an off-by-default
  toggle labelled non-authoritative — and only after band-limiting, since
  a low-pass over an aliased signal muffles rather than removes.

<a id="audio-006"></a>

## AUDIO-006 — Mutex contention.

**Priority:** 🟢 · **State:** Confirmed by reading ([triage 2026-10-28](../audits/backlog-triage-2026-10-28.md)); contention not measured — measure after ARCH-003, change only on a measured wait.

**Acceptance criterion (after revalidation):** Profile contention under independent CPU/audio clocks and show any approved handoff avoids underruns while preserving event order.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-1448). Original dates and estimates are retained below.

- 🟢 **Mutex contention.** SPSC handoff *if* a profile still shows it after
  the GUI TSan half ([ARCH-003](architecture-tooling.md#arch-003)). `advanceCycles` takes the card mutex on every
  emulated instruction (~1 M/s) and the realtime audio callback needs the
  same one, holding it across the whole SSI263 render on Sound II.
  Classic priority inversion; wants an SPSC handoff.

<a id="audio-007"></a>

## AUDIO-007 — Mute playback continuity (resolved)

**State:** Implemented; removed from the active index on 2026-10-20.

**Acceptance criterion (after revalidation):** Verify muted register updates survive unmute and volume changes remain ramped; archive the report if already covered.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-1453). Original dates and estimates are retained below.

Mockingboard and Phasor rendering keep their generators, stamped events and
speech cursors advancing while output gain fades to zero. Mute changes gain,
not playback state. The smoke suites verify the 5 ms fade; `phasor_timeline`
also compares muted/unmuted playback against an independently running audible
card. The historical early-out/lost-queue description is superseded.

<a id="audio-004"></a>

## AUDIO-004 — ayumi-grade resampling

**Priority:** 🧊 · **State:** Frozen.

**Scheduling condition:** a named software requirement or an explicit request; define acceptance tests before implementation.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-1433). Original dates and estimates are retained below.

- 🧊 **ayumi-grade resampling** (native clock/8 → 8× quadratic interp →
  192-tap FIR decimation + moving-average DC filter,
  `true-grue/ayumi`, MIT). Strictly better than the box filter and what
  chiptune players use; ~8× the inner iterations plus ~96 MACs per sample
  per channel, ~192 doubles/channel of rewind state and ~2 ms group
  delay — a real cost on the **WASM** target. Only worth it if listening
  shows the box filter is insufficient. Note this would be a deliberate
  departure from "MAME = source of truth" for the audio path.
  Frozen by the scope ruling.

<a id="audio-008"></a>

## AUDIO-008 — 8-bit DAC (Marczewski)

**Priority:** 🧊 · **State:** Frozen.

**Scheduling condition:** a named software requirement or an explicit request; define acceptance tests before implementation.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-1457). Original dates and estimates are retained below.

- 🧊 **8-bit DAC (Marczewski)** — 8-bit slot latch → R-2R DAC. Niche
  demos (Music Studio, trackers). AppleWin refs `Card::CT_DX1`. *1 d.*
  This is a different board from the implemented S.A.M. DAC (`sam`); it does
  not mean POM2 lacks all 8-bit DAC support.

<a id="audio-009"></a>

## AUDIO-009 — Passport MIDI Music Card

**Priority:** 🟢 · **State:** Implemented 2026-11-18 on explicit request
(card key `passportmidi`, CHANGELOG 2026-11-18, DEV § Passport MIDI).

**Remaining acceptance:** run Ultima V with the card in slot 2 (its "Change
Music Configuration" → Passport, slot 2) and hear / record its songs; the
disks are not in the test-media archive yet. Then remove this entry. Also
open: run the WinMM backend on Windows and the ALSA backend on a Linux host
(both compile in CI since 2026-11-19; neither has been heard).

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-1459). Original dates and estimates are retained below.

- 🧊 **Passport MIDI Music Card** — 6840 + 6850, Master Tracks Pro /
  Performer. MAME refs `mc6840.cpp` + `acia6850.cpp`. *3 d.*

<a id="audio-013"></a>

## AUDIO-013 — WAV capture and Mockingboard VGM/YM export

**Priority:** ✅ · **State:** Done 2026-11-19; removed from the active index.

No Apple II emulator exports Mockingboard music as VGM (research of 2026-11-18); the format
supports two AY-3-8910s. POM2's AY writes are already cycle-stamped
(`emuCycles`), so a register log is exact by construction. Also a plain WAV
of the mixed output.

**Acceptance criterion:** a VGM of a corpus title's music replays in an
independent player with the same register writes at the same 44.1 kHz sample
positions (round trip pinned by a test); the WAV is sample-identical between
two runs.

**Done 2026-11-19:** `MockingboardCard::startAyCapture` records every AY
store and /RESET at the bus-cycle stamp the audio thread already replays;
`AyMusicExport` writes VGM 1.71 (both chips, dual-chip clock bit) or YM5
(first chip, one frame a step). The mixed bus goes to a WAV through a
lock-free ring (`WavRecorder.h`, `AudioDevice::setCaptureRing`). GUI: Audio
Mixer ▸ Recording. Headless: `--mockingboard`, `--vgm`, `--ym`, `--wav`
(mixed offline from emulated cycles). Pinned by `ay_music_export` (a real
card driven through its 6522s, read back by a VGM reader written from the
spec: same writes, same 44.1 kHz samples) and
`headless_audio_capture_repeatable` (two runs, identical VGM/YM/WAV).
**Limits:** not yet played in an independent player (no VGM player on the
dev machine); a corpus title's music not yet captured; the Phasor's four
AYs are not recorded (VGM holds two).

<a id="audio-014"></a>

## AUDIO-014 — AY-3-8913 voicing option

**Priority:** 🟢 · **State:** Implemented 2026-11-29 (explicit request);
what is left is a hardware question.

French Touch's "Something is very wrong with the AY-3-8913" (2024) and
AppleWin #1330 describe the 8913 holding notes and freezing envelope basses.
POM2 modelled the 8913's register read-back (2026-11-01), not its sound.

**Done 2026-11-29:** setting `mockingboard_ay_voicing` = `8910` (default,
the tick model unchanged — hashed against the tree before) | `8913`, for
every AY (Mockingboard, 4c, Phasor, Echo+); Audio Mixer and Mockingboard
panel ▸ *AY sound chip*, headless `--ay-voicing`. The 8913 voicing runs
equality comparators: a tone or envelope period lowered below the running
count holds the output until the counter wraps (≤ 32 ms / ~1 s at 1 MHz),
and the tone counters run in lock-step after /RESET. Not tomcw's mute
theory: the real recordings show a held level. Checked against tomcw's
real-hardware Cybernoid recording (80 % of frames agree in the noisy
stretch, against 55 % for the mute model) and FT's Digidream comparison
video (7 of 7 windows lean the right way). Evidence table and grades:
[DEV § The AY-3-8913](../../DEV.md#the-ay-3-8913-audio-014). Pinned
`ay8913_voicing`, `ay_music_export`.

**Recovered A/B capture (2026-12-01):** `reports/Digidream-SID-AY-AB.zip`
contains the initial state, register writes, envelope edges and two WAVs.
It uses Digidream SID Voice Edition from `DIX-fix.po`, menu 15, PAL //e,
Mockingboard in slot 4, with a three-second window starting 35 emulated
seconds after Return. Reproduce the run from the recorded initial state
and compare both edge lists. At relative bus cycle 1,960,388, socket 0
writes R11 = `$24`. The containing plateau lasts 199 cycles in the 8910
model and 832,159 cycles in the 8913 model. Use this event to line up a
hardware capture and compare the hold duration and next edge. The ZIP
contains emulator output and provides a reproducibility reference.

**Update 2026-12-13.** [The 8913 die study](https://github.com/frozen-signal/AY-3-8913-REVERSE-ENGINEERED/blob/189282fd9980b2a4125757a6beede6ec7d6ad031/die-analysis/AY-3-8913-functional-reference.md)
documents equality counters, two matches per noise shift or envelope step,
and a full restart on each shape write. The
[output latch](https://github.com/frozen-signal/AY-3-8913-REVERSE-ENGINEERED/blob/189282fd9980b2a4125757a6beede6ec7d6ad031/VHDL/ENVELOPE_SHAPE_GENERATOR.vhdl)
samples the new ramp in the next clock/8 window. Replaying the ZIP above with
these changes reproduced every 8910 edge. On the 8913 the write to $0D
at 1,960,431 restarts the envelope. The plateau containing 1,960,388 now
runs from 1,959,488 to 1,961,008 (1,520 bus cycles). The longest completed
plateau starts at 1,128,208 and lasts 524,912 cycles. These are software
predictions for hardware comparison. The ZIP retains the old baseline.

**Open** — Capture writes close to a match, measure held-address decay
and check the R7 = $FF report against a real board.

<a id="audio-015"></a>

## AUDIO-015 — Votrax SC-01A on the Mockingboard Sound/Speech I

**Priority:** 🟠 · **State:** Ready (2026-11-23).

POM2 has no SC-01, the speech chip of Sweet Micro's *Mockingboard
Sound/Speech I*. MAME has one (its default //e Mockingboard, `a2mockingboard.cpp`
@ mame0288 `VOTRAX_SC01A`, VIA 1 port B, A/R on CB1), and so does AppleWin.
A program that speaks through it gets silence. If it waits for A/R on CB1, it
hangs. The chip's internal phoneme ROM `sc01a.bin` (512 B) is in RetroBIOS
at the pinned commit (`bios/Arcade/Arcade/votrax.zip`). MAME's `votrax.cpp`
(BSD-3) simulates the chip from it. Port it the way the SSI263 and the
MEA8000 were ported, as a Mockingboard variant (`mockingboard_variant`),
with its own catalogue entry and grade-D pin table.

**Acceptance criterion:** a speech title that writes the SC-01 (to name
before starting, e.g. one of Sweet Micro's demo disks) speaks, and its A/R
handshake advances it. The phoneme timing is pinned against MAME's at the
same clock, and `sc01a.bin` is catalogued and in `pom2_firm.zip`.

<a id="audio-016"></a>

## AUDIO-016 — Vista Music Machine 9

**Priority:** 🧊 · **State:** Frozen (2026-12-07).

The archived [9 Voices Slot autofind disk](https://mirrors.apple2.org.za/Apple%20II%20Documentation%20Project/Interface%20Cards/Audio/Vista%20Music%20Machine/Disk%20Images/) contains both `COMPOSE` and `PLAY`.
On an emulated Apple II Plus, menu option 3 opened `COMPOSE`. `LOAD:1`
loaded Scott Joplin's *L’Arnaque*. `PLAY` followed by a paddle button press
showed the animated playback lines. Menu option 1 exercised standalone
`PLAY` with the same song. The lines and coloured blocks are drawn by the
Apple II software. The [Vista manual](https://mirrors.apple2.org.za/Apple%20II%20Documentation%20Project/Interface%20Cards/Audio/Vista%20Music%20Machine/Manuals/Vista%20Music%20Machine%209%20Manual.pdf#page=29) describes the corresponding `MELODIZE` workflow.

A temporary slot 5 bus probe recorded writes to `$C0D0` through `$C0D3`.
In the observed sequences, `$C0D1` carries the AY data and `$C0D0` selects
the chip with `$00`, `$10` or `$20`, plus `$03` to latch the register or
`$02` to write it. Song 1 drove two chips and song 7 drove all three.
Replaying the traces through `AyPsgSynth` produced experimental mono audio
using the Apple II clock. The hardware PSG clock and stereo routing still
need confirmation.

**Acceptance criterion:** With a Vista card selected in POM2, `COMPOSE` and
standalone `PLAY` reproduce the disk's music and animated playback display.
Song 7 exercises all three AYs. Check pitch and stereo routing against a
hardware reference.
