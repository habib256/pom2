# Sound domain — research applied (2026-12-10)

What the pass after [sound_report.md](sound_report.md) changed and left. The
raised citations (24) are in the code comments; this page keeps the one
behaviour change and the open points. Most sources were re-read in text/OCR
copies, not page images (the Arnold schematic: its text layer only). State of
2026-12-10 except where a later date is given; the code comments are current.

## Behaviour changed

**AY /RESET clears all sixteen registers, R14/R15 included** (`src/Ay3_8910.h`
`reset()`; the audio-thread mirrors in `Mockingboard.cpp` and `PhasorCard.cpp`
`applyEvent` match).

- [B] GI 1982 Microelectronics Data Catalog p. 5-19 (OCR): "applying logic "0"
  (ground) to the Reset pin will reset all registers to "0""; [B] lvd2 die
  netlist @ cf8d14db `rtl/ay_model.v:354, 383-384, 409-410, 420`. [D] MAME
  keeps R14/R15 — not followed.
- On an 8913 (every slot card) R14/R15 read back $0E/$0F whatever they hold
  ([A] mb-audit #22): nothing changes there. On the 4c's 8912 the reset also
  clears R7, so both ports read $FF until a program sets an output bit: only a
  program that resets, sets R7 bit 6/7 and reads R14/R15 without writing them
  can tell.
- The DIX source (github.com/Fr3nchT0uch/DIX @ b7a6f23) has no AY READ command:
  its accesses are latch $07 / write $06 / inactive $04. No Mockingboard wires
  the ports.
- Pinned: `tests/ay_mame_parity_test.cpp` `portReadBack` (8910 and 8912).

## The envelope: settled after this pass

This pass left both readings to the owner. Since his ruling of 2026-12-14 POM2
follows the die, not MAME, on both (docs/dev/audio-mockingboard.md § Mockingboard: 6522s, bus, interrupts, clocks; `ay_mame_parity`):

- **C1, EP = 0** counts as EP = 1; MAME steps every tick.
- **C2, an R13 write** resets the envelope period counter (`applyEnvShape`); MAME
  leaves it running. French Touch buzz basses depend on it.

## Not changed: the owner's decision, plus a document

- **Early Mockingboards without AY /RESET diodes** ("Reset Bug", [E] ReactiveMicro
  wiki citing Mahon, CALL-A.P.P.L.E. 12/1983): POM2 resets the AYs on every
  variant. Settle: Mahon's article + Sweet Micro schematics per revision.

## Not changed: needs a real-hardware measurement

- 8913 equality comparators (`AyPsgSynth.h`), Via6522 PB7 at latch 0, MEGA Audio
  T1/T2, Mockingboard 4c CPLD steering, Echo/Cricket SSI263 pin 18, SN76489
  divider 0, Sn76489Synth noise reset on a same-value write, ALF shared latch /
  absolute level, MC6840 RS0 read, Passport O1-O3, SAM/MEGA Audio DAC mirror,
  SSI263 filter charge under CTL, Echo+ TMS5220 trim frequency: report § 3.
- The Passport MH-02 manual identifies the two drum-sync addresses: see the
  [fifth follow-up](README.md#fifth-follow-up--ten-low-confidence-claims).

Confidence too low, or not settleable by a document: SSI263 formant constants and
transition shape (the data sheet contradicts itself on articulation vs rate);
Pt3Player per-tune chip clock; LhaArchive, SpeakerDevice.
