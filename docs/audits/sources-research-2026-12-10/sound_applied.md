# Sound domain — research applied (2026-12-10)

Report: docs/audits/sources-research-2026-12-10/sound_report.md. Sources re-read
in the remaining text/OCR copies (GI 1982 catalog OCR, lvd2 `ay_model.v`, SSI 263A
OCR, TMS5220 OCR, Sather djvu OCR, Spectrum 128 manual transcription, Bulba
`pt3chk.dpr`, ReactiveMicro wiki text, Arnold schematic text layer). DIX sources
(github.com/Fr3nchT0uch/DIX @ b7a6f23) fetched to check AY reads, then deleted.

## Behaviour changes

1. **AY /RESET clears all sixteen registers (R14/R15 included)** — C3.
   - `src/Ay3_8910.h` `reset()`: `memset(regs, 0, kAyNumRegs)` (was 14).
   - Audio-thread mirrors aligned (silent registers, no audible change):
     `src/Mockingboard.cpp` `applyEvent` and `src/PhasorCard.cpp` `applyEvent`
     memset `kAyNumRegs`.
   - Sources: [B] GI 1982 Microelectronics Data Catalog p. 5-19 (OCR, re-read):
     "applying logic "0" (ground) to the Reset pin will reset all registers to
     "0""; [B] lvd2 die netlist @ cf8d14db `rtl/ay_model.v:354, 383-384,
     409-410, 420` (re-read). [D] MAME keeps R14/R15 — not followed.
   - Corpus safety: on an 8913 (every slot card) R14/R15 read back $0E/$0F
     whatever they hold ([A] mb-audit #22), so nothing changes there. On the
     4c's 8912 the reset also clears R7, so both ports read $FF until a program
     sets an output bit — the change is only visible to a program that resets,
     sets R7 bit 6/7 and reads R14/R15 without writing them. DIX source has no
     AY READ command at all (every `#$05` is a register number or unrelated;
     its AY accesses are latch $07 / write $06 / inactive $04). No Mockingboard
     wires the ports.
   - Pinned: `tests/ay_mame_parity_test.cpp` `portReadBack` (8910 and 8912:
     regs[7/14/15] == 0 after /RESET; with both ports set as outputs, R14/R15
     read $00). Header comments at Ay3_8910.h `applyControl` docstring updated.
   - Header with many includers changed: **`src/Ay3_8910.h`** (Mockingboard,
     Phasor, Echo+, sessions...).

No AY envelope behaviour changed (as instructed).

## Citation / comment changes (24)

| file | what | grade |
|---|---|---|
| src/AyPsgSynth.h (rate model) | AY-3-8913 CLOCK is **pin 20** (was "pin-22") | E -> B (GI p. 5-19, OCR) |
| src/AyPsgSynth.h (rate model) | clock/8 counters + output T-flop, /16 = 8 x 2 | D -> B (8910 die, :205-279, 970-1010) |
| src/AyPsgSynth.h (8913 evidence block) | the only die read is an 8910 with >= comparators; 8913 presumably another revision; no decap found | F kept, B context added |
| src/AyPsgSynth.h (tone) | period 0 = period 1 on the 8910 | D -> B (:1220-1225) |
| src/AyPsgSynth.h (noise) | 5-bit >= counter, LFSR x^17+x^14+1, every second carry | D -> B (:600-652) |
| src/AyPsgSynth.h (envelope EP=0) | BOTH readings: [D] MAME unclamped (kept) vs [B] die EP 0 = EP 1, [D] ayumi clamps; settle | D kept, contradiction documented |
| src/AyPsgSynth.h (applyEnvShape R13) | BOTH readings: [D] MAME counter not reset (kept) vs [B] die `env_rst` resets counter/f_env/steps; "vs hardware" removed (no hardware evidence); die CONFIRMS same-value re-arm | D kept, contradiction documented; stale "hardware" fixed |
| src/Ay3_8910.h reset() | all 16 cleared | D -> B (behaviour change above) |
| src/Ay3_8910.h reset() | /RESET deselects | D -> D + B (die :332) |
| src/Ay3_8910.h applyControl | PA change under held LATCH/WRITE: level-sensitive latches | F -> B for the 8910; 8913 still F |
| src/Ay3_8910.h LATCH | DA7-4 != 0 deselects, address latch only loads when selected | B (GI) + B (die :297, 315-339) |
| src/Mockingboard.cpp resetCard | SSI263 PD/RST tied to TP1 on the Arnold clone | F -> B for that clone (drawing read by the research; this pass saw its text layer only) |
| src/Mockingboard.cpp resetCard | early-Mockingboard "Reset Bug" lead (AYs not reset) | new [E] note, not modelled |
| src/Ssi263.h setXckHz | XCK = O1-BUF, DIV2 grounded (clone); data sheet Time Base 800-1000 kHz | D -> B (clone) + B (data sheet, OCR) |
| src/Ssi263.cpp computePhonemeDurationCycles | points to the graded wiring | D -> B/D |
| src/Ssi263Native.cpp (CTL) | CTL mutes excitation, keeps registers; filter charge not supported by the sheet | F -> B (first half), F kept for charge |
| src/Ssi263Native.cpp (Source ctor) | CTL set at power-up, other latches undefined | F -> B (partial) |
| src/Ssi263Native.h header | same two points | F -> B (partial) |
| src/AlfMusicCard.h | Q3 = 2 x phase 0 exact in cycles; real NTSC average 2 040 968 Hz, POM2's 2 045 454 from its global timebase | E -> B (Sather ch. 3, OCR) |
| src/EchoPlusTMS5220Card.cpp | TMS5220 RC oscillator 640 kHz nominal, 576-704 allowed, trimmed via ROMCLK; no crystal option; board still F | F -> B for the chip |
| src/aykeys/Pt3Tables.cpp | all nine tables identical to Bulba's pt3chk (re-checked by script); kAsm33/kReal33 are PT 3.4r's; 3.3 tables no longer "only zxtune" | F -> C (+D VT II) |
| src/aykeys/Pt3Player.h | 50.021 Hz from 3.54689 MHz / 70908 T-states | F kept (not modelled), B clock + E frame length added |
| src/Sn76489.h | SMS Power: discrete chips power up random | F kept + E |
| src/Via6522.h (PB7 latch 0) | settle line adds the Mirage schematic route | F kept |
| tests/ay_mame_parity_test.cpp | envelope test comment: the same-value R13 / EP 0 asserts pin MAME's reading, die disagrees | — |

DEV.md (my sections): Mockingboard rate paragraph "pin 22" -> pin 20 (8913);
new paragraph "The AY-3-8910 die" in § Mockingboard (what the die confirms, the
reset change, the two envelope readings not applied); § The AY-3-8913 "Still F"
notes the 8910 die's >= comparators; § A.L.F. table row E -> B (Sather); § AY
Keyboard PT3 provenance adds pt3chk [C] and the 3.4r naming ambiguity.

## Items NOT changed

### Needs the owner's decision (+ a measurement or a simulation)
- **C1 EP = 0** (`src/AyPsgSynth.h`, envelope block): die says EP 0 = EP 1, MAME
  steps every tick. Kept MAME. Settle: record a real 8913 (and 8910) with
  R11=R12=0 vs EP=1, or simulate `rtl/ay_model.v` (runs third-party GPL code).
- **C2 R13 write resets the envelope period counter** (`src/AyPsgSynth.h`
  `applyEnvShape`): die resets it; MAME and POM2 do not. French Touch buzz basses
  depend on it. Kept. Settle: a real 8913 recording of a mid-period R13 retrigger
  at a known cycle, or the netlist simulation (also says EP vs 2·EP delay).
- Early Mockingboard without AY /RESET diodes ("Reset Bug", [E] ReactiveMicro
  wiki citing Mahon, CALL-A.P.P.L.E. 12/1983): POM2 resets the AYs on every
  variant. Settle: Mahon's article + Sweet Micro schematics per revision.

### Needs a real-hardware measurement
- 8913 equality comparators (`AyPsgSynth.h`), Via6522 PB7 at latch 0, MEGA Audio
  T1/T2, Mockingboard 4c CPLD steering, Echo/Cricket SSI263 pin 18, SN76489
  divider 0, Sn76489Synth noise reset on same-value write, ALF shared latch /
  absolute level, MC6840 RS0 read, Passport O1-O3, SAM/MEGA Audio DAC
  mirror, SSI263 filter charge under CTL, Echo+ TMS5220 trim frequency — as listed
  in the report § 3; comments unchanged except where noted above.
- The Passport MH-02 manual identifies the two drum-sync addresses. See
  the [fifth follow-up](README.md#fifth-follow-up--ten-low-confidence-claims).

### Confidence too low / not settleable by document
- SSI263 formant constants and transition shape (the data sheet contradicts itself
  on articulation vs rate); Pt3Player per-tune chip clock; LhaArchive, SpeakerDevice.

### Outside my files (exact change proposed)
- **DEV.md line ~18590** (§ Clock / "A chip with its own time base", not a sound
  section): "the Echo+'s TSP5220C 640 kHz ([D] MAME `a2mockingboard.cpp` @
  a2b6ba2d; [F] crystal or RC, settled by the Echo+ schematic)" -> "... ([D] MAME
  ...; [B] TI TMS5220 VSP Data Manual (Jun 1981, OCR) App. A: an RC oscillator,
  640 kHz nominal, 576-704 kHz, trimmed — no crystal option; [F] the board's own
  trim, settled by the Echo+ schematic or a counter on ROMCLK)". Same paragraph:
  "the SSI263s XCK = the slot bus's phase 0 ... [D] AppleWin's log formula for the
  wiring" could add "[B] T. Arnold MockingBoard clone schematic v1.0 (2010):
  XCK = O1-BUF, DIV2 grounded — a clone".
- CLAUDE.md / CHANGELOG (coordinator): the AY reset now clears R14/R15 too.

## Tests run (all passed)
ay_mame_parity, mockingboard_smoke, mockingboard_timeline, phasor_card_smoke,
phasor_timeline, ay8913_voicing, ay_noise_reset_state, ay_music_export,
echoplus_card_smoke, echoplus_tms5220, ssi263_smoke, ssi263_native, ay_keys,
mockingboard_audio_quality, mockingboard_sync_smoke, mockingboard_t1_irq_phase,
session_catalog (40 s) — 17/17 passed.

## Guards
- check_file_sizes.sh: FAILs only in files not mine (DiskImage.cpp,
  ImageWriter.cpp, ProDOSVolume.cpp; a transient Scc8530Device.cpp mid-edit by
  another agent). None of my files is over budget.
- check_includes.sh: clean. check_doc_refs.sh: passed (0 errors).
