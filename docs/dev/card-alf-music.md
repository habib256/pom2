# A.L.F. Apple Music II

What the nine-voice ALF card decodes, how its clock, stereo and SN76489s are modelled, and on whose word.

Files: `src/AlfMusicCard.h`, `src/AlfMusicCard.cpp`, `src/Sn76489.h`, `src/Sn76489Synth.h`, `src/StockTimeline.h`, `src/AyEventRing.h`

ALF Products' "Apple Music II", sold from 1983 as the "Music Card MC1". Catalog `alf`, `--slot N=alf`, mixer
row "A.L.F.". Three TI SN76489N at `$C0n0-$C0n2`, no ROM. Not the MC16 / "Apple Music Synthesizer" (three
voices on an 8253 timer, ALF's 1980 manual), a different card. The MEGA Audio's A.L.F. personality is this
card (its guide: "3x SN76489N chips … started … at C2 … a 6-octave range").

## The card

The primary documents overrule MAME on three points (clock, stereo ports, read-back). They are in the Apple II
Documentation Project's `ALF Apple Music II/` and `ALF MC1 MC16/` folders: the 1983 manual "Music Cards MC1 &
MC16" (124 pp., schematic in § 10) and "ALF AM-II - Circuit diagram.jpg".

| Grade | Source | Fact | Modelled |
|---|---|---|---|
| B | schematic: slot pin 37 **Q3** → 74LS02 → CLK of every 76489 | chip clock = Q3 = 2 × phase 0 | `kChipClockPerBusCycle` = 2; f = 2·bus/(32·D) |
| B | manual § 7: "Any frequency 63920/D Hz, where D is an integer from 1 to 1023"; § 2: lowest note C2 | 63920 × 32 = 2 045 440 Hz | pinned: D = 100 plays 639.2 Hz, C2 at D = 977 |
| D | MAME `a2alfam2.cpp` @ mame0289 (f34f0250) :93-101, `SN76489(config, m_sn1, 1020484)` | phase 0: **one octave low**, and reaches a C1 the manual excludes | not followed |
| B | Sather, *Understanding the Apple II* ch. 3 (pp. 3-4/3-5, 3-12/3-13, OCR): Q3 is a "2 MHz signal", "only one of every 130 cycles is elongated" | two Q3 cycles per 6502 cycle, the long one included: Q3 = 2 × phase 0 exactly, counted in cycles. Real NTSC average 2 040 968 Hz; 2 × POM2's unstretched bus clock gives 2 045 454 Hz. The 0.22 % is POM2's global timebase, not the card | 2 × POM2's stock bus clock |
| B | schematic: 74LS138 on A0-A2 under write·DEVSEL; Y0 → B2 LEFT, Y1 → C2 RIGHT, Y2 → D2 MIDDLE, Y3 a 4th position "Not available in 10-5-1 model", Y4-Y7 the access socket; A3 not decoded | ports and mirror | `chipFor`: `low4 & 7`, 0 left, 1 right, 2 middle, 3-7 nothing |
| B | manual § 7: "P is the stereo position number (0=left, 1=right, and 2=middle)"; ad (Creative Computing, April 1982): "3 voices in left, 3 voices in the middle, 3 voices in the right" | same | same |
| D | MAME @ mame0289 :167-194, :91-101 | port 1 = **centre**, port 2 = right: swapped | not followed |
| B | schematic: no data-bus driver; manual § 7 "Reading from these memory addresses does not affect the music card" | a read is the floating bus | `deviceSelectRead` not overridden |
| D | MAME @ mame0289 :152-165 returns the last byte written to `$C0n0-$C0n3` | read-back | not followed |
| B | schematic: /IOSEL, /IOSTROBE unconnected | no ROM, no `$C800` | — |
| B | schematic: each /CE = AND(Yn, READY), READY open-collector (10k) also on /WE, data in two 74LS75 latches shared by all chips, transparent on any `$C0nX` write; READY not on the Apple's RDY. TI data sheet: "approximately 32 clock cycles to load the data" | a load lasts 32 Q3 = 16 CPU cycles and never stalls the 6502 | never stalls, never drops a byte |
| B | manual § 7: "18 cycles must be allowed to pass between each write" | software spaces its writes | — |
| C | ALF 13-3-7a disk: `STA $C080,X` (10 sites), `9D 80 C0 / 84 03 / EA EA EA EA / A5 05 / 9D 80 C0` = 19 cycles store to store | the driver keeps the rule | — |
| F | — | what a chip loads when another `$C0nX` write changes the shared latch inside its load | counted only, `latchCollisions()`; settled by a real MC1: two stores 8 cycles apart to two ports, which tone sounds |
| B | schematic: each OUT → 6.8 µF → 1k to its side, the middle chip through two 1k to both, 750 Ω to ground per side | side chip and middle chip at equal gain per side | L = ½(left + middle), R = ½(right + middle) |
| F | — | absolute level | one channel at 0 dB = ¼ (MAME's MAX_OUTPUT/4), × ½ per route |
| B | manual § 7: "Upon power on, the music card will generally produce random tones at high volumes" (and the `159/191/223/255`, `231` loop that silences it) | power-on drone | registers 0 = full volume, MAME's deterministic stand-in |
| B | TI SN76489 data sheet: no reset pin; TI Japan application note p. 12 § 7-1: undefined at power-on | Apple RESET leaves the chips playing | `onReset` does nothing; a power cycle re-powers them |

## The SN76489

`Sn76489.h` holds registers and write protocol (CPU thread), `Sn76489Synth.h` the generators (audio thread):
the AY's split.

| Grade | Source | Modelled |
|---|---|---|
| B | TI "SN 76489 AN" data sheet (ftp.whtech.com, sha256 4e0e11a4…): f = N/(32 n), 10-bit n; 2/4/8/16 dB attenuator bits, 1111 = off; noise rates N/512, N/1024, N/2048, tone 3; "Whenever the noise control register is changed, the shift register is cleared"; byte formats `1 R2 R1 R0 F3-F0` / `0 x F9-F4` | the counters, the attenuator, the latch/data protocol |
| A | SMS Power "SN76489" (Maxim), BBC Micro and ColecoVision samples (the SN76489AN by that page): "bits 0 and 1 ($0003), fed back into bit 14". The N differs only by when the bit comes out ([D] MAME) | the 15-bit noise register; the data sheet gives no taps |
| D | MAME `sn76496.cpp` @ mame0289 (f34f0250): :191 `sn76489_device` (0x4000, 0x01, 0x02, negate, /8), :333-389 `write`, :356-358 divider 0 = 0x400, :386 any R6 write re-seeds, :403-440 the counters, :263-278 the 2 dB table, :238-253 power-on | the edge cases: a data byte with no latch → R0's high bits, a data byte to an attenuator or R6 → its low nibble, a latch byte updates a divider at once; polarity (inaudible behind the coupling) |
| F | — | divider 0 = 1024 on a real SN76489N (MAME's changelog, 15/02/2010, says "tested on hardware for noise, wave needs tests", chip not named; ALF's software never writes 0) |

- [B] The [TI transfer and timing checks](../audits/sources-research-2026-12-28/decisions.md#sn76489-transfers-and-timing)
  resolve the duplicated noise code in Table 3 and the bit numbering of the attenuator. Section 4 explicitly
  allows successive high-byte writes to a tone divider. Data-only writes to noise and attenuation remain [D].
- The SN76489N is not the SN76494: the TI sheet's footnote puts the "divide-by-eight" difference on the
  SN76494 (500 kHz, 4 clocks per load), not on the A suffix, and ALF's 63920/D confirms /32 parts on the card
  ([B] the board photo shows SN76489N, Malaysia 8014).

## Audio path

- Each byte is stamped with its CPU cycle on the stock timeline (`StockTimeline.h`, shared with the S.A.M.),
  queued in an `AyEventRing` and replayed into three `sn::ChipSynth` at its exact sub-sample position.
- Each chip is box-integrated across the ~2.9 chip ticks an output sample spans (the `AyPsgSynth.h`
  argument); each side goes through the AY's 2-pole DC blocker.
- Q3 is the bus's: PAL lowers the pitch by the PAL ratio, an accelerator does not raise it.
- The stock axis is emulated time (slope against the MACHINE clock), and the output replays it at the standard
  times the speed menu's pacing k: x2 is twice the tempo and an octave up. The latch-collision count does not
  depend on the host's pacing.

## State, software, test

- Snapshot blob `ALF1` + version + the three register files and their latched register (56 bytes). Session
  kind 45, no identity. A restore re-primes the audio side from the registers and lets the generators run on,
  as the AY's do.
- Software for a manual check: `alf_amii_13-3-7a_dos33.dsk` (sha256 827fe315…), the Applesoft disk 13-3-8a and
  "Songs for the MC1" 1-6, in the Documentation Project's `ALF Apple Music II/Disk Images/`. Third-party: not
  in the repo or the test-media archive.
- Pinned by `alf_music_card`: decode and mirror, the floating-bus read, the protocol edge cases, pitch on
  NTSC/PAL/TransWarp, the attenuator, the noise register bit for bit, stereo, power-on and RESET, the load
  window, snapshot, session.
