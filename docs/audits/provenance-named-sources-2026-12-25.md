# Provenance: the ungraded claims that name a source — 2026-12-25

The rules are those of [conventions.md](../conventions.md) § Evidence and of
[BRIEF-provenance.md](BRIEF-provenance.md). Base: commit `3fed90c1`. Eight
readers, on separate files, comments only; every changed file was compared with
its base with the comments taken out. The contradictions were then judged one by
one, and those the evidence settles were corrected in the code, test first.

## The count

`tools/ungraded_claims.py` makes it repeatable (round 5's script was not kept,
so its 1280 cannot be compared with these figures). It is a word search: it
finds candidates, not defects.

| The paragraph... | Before | After |
|---|---:|---:|
| cites an upstream file and a revision | 459 | 40 |
| cites an upstream file, no revision | 213 | 53 |
| names a document | 189 | 59 |
| names a ROM or firmware | 270 | 188 |
| names an emulator only | 624 | 611 |
| names no source | 1439 | 1433 |
| **no grade, in all** | **3194** | **2384** |

The first four classes were read, 1127 entries by the search used that day (it
cut paragraphs a little differently). What remains in them was read and left:
it describes POM2's own code, or a bracket beside it already covers it.

| Outcome | Entries |
|---|---:|
| Source opened, letter added | 711 |
| Comment wrong, corrected and graded | 95 |
| Not a hardware claim | 239 |
| Already covered by a bracket in the same block | 73 |
| Not verified, left without a letter | 7 |
| Verified, not written (the comment is inside a GLSL string) | 2 |

## Code against its source

| Where | The source | Decision |
|---|---|---|
| 68705P3, TCR bit 3 with TOPT = 1 | [B] Motorola 1984 MCU data book, MC68705P3 (OCR text): "no effect on the prescaler" | **Fixed.** MAME clears it. Invisible on the mouse card, whose divisor is 1. `m68705_decode_smoke` |
| SCC, read of the empty receive FIFO | [B] Zilog SCC User's Manual 1992 p. 8-3: "You read the last character in the buffer" | **Fixed.** POM2 and MAME returned 0. `scc8530_smoke` |
| SCC, parity in SDLC | [B] same manual p. 4-20: WR4 D0 appends a bit to every character | **Fixed**, nine bit times. No Apple II program known to use it. `scc8530_smoke` |
| Super Serial Card, which byte an overrun loses | [B] SSC manual 1981 p. 116 (page image): "subsequent characters are lost" | **Fixed.** The 4 KB queue now keeps the old bytes. `ssc_acia_smoke` |
| SCC, overrun on the fourth or the fifth character | [B] Zilog 1992 p. 8-3 says the fifth; [B] Zilog Z80-SIO Technical Manual (OCR): "the fourth character assembled replaces the third"; [B] Zilog 00-2057-03 p. 2-2 and AMD 1992 p. 4-6 (page images): "a 3-byte delay time" | **Kept**, the fourth, now [B]. The readings are in docs/dev/chip-scc8530.md § Zilog Z8530 SCC (`Scc8530Device`) |
| NCR 5380 (SCSI card), the last byte of a send | [B] Design Manual § 10.5.2 p. 25 and § 11.4 p. 28 (page images): ACK stays up, and DRQ too, until DACK cycles again or DMA mode ends; the phase cannot change before | **Fixed.** ACK fell at once. Apple's Rev C ROM reads and writes as before. `apple_scsi_firmware` |
| NCR 5380, a byte received | [B] § 11.6 p. 30 (page image), T9: ACK follows REQ, before DACK | **Fixed.** ACK waited for DACK: a transfer stopped half-way gave its last byte twice. `apple_scsi_firmware` |
| NCR 5380, a DMA send without ASSERT DATA BUS | [B] p. 14 (page image): the bit "must be true (1) for all DMA send operations" | **Fixed.** The bus was driven anyway; that the target then reads zeros is inferred. `apple_scsi_firmware` |
| NCR 5380, loss of BSY with MONITOR BUSY set | [B] pp. 13 and 16 (page images): ICR bits 0-5 and DMA MODE are reset, the signals leave the bus | **Fixed.** Only the error and the interrupt were raised. Apple's ROM never sets MONITOR BUSY. `apple_scsi_firmware` |
| NCR 5380, DMA MODE on a free bus | [B] p. 14 (page image): "BSY must be active in order to set the DMA Mode bit" | **Fixed.** The bit was taken as written. `apple_scsi_firmware` |
| NCR 5380, DRQ at a phase mismatch | [B] p. 15: not reset; p. 22, table: 0; § 10.5.2 reconciles them | **Kept**, 0 |
| Workstation Card, `$7200` | [C] 341-0358-A only tests whether the input changed, and ignores the result | **Kept**, [F]: nobody knows what drives it |

## Comments that were wrong

The most misleading of the 95:

- Sather's "table 5.10" for 80STORE and PAGE2 is a figure about the MMU's data
  bus; the rule is in Table 5.1, pp. 5-7/5-8.
- The UltraTerm's firmware has eight display tables, five interlaced (not
  "four of seven").
- `roms/apple2e.rom` holds no character set in its lower half: slot ROM pages
  and a copy of `$D000-$FFFF`. The extra 4 KB of `apple2p.rom` is a second
  `$C000` block with the Disk II PROM.
- The TMS5220's lattice patent is US 4,209,844; MAME's 4,209,804 is an optical disk.
- The Liron does `LDA $CFFF` / `JMP $CBE1`, not `BIT $CFFF` / `JMP $CE00`.
- The Workstation Card's "eight-ROL scramble" is a row of asterisks in a text string.
- Extasie's hard-coded mouse call is at `$7636-$763F`.
- MAME does not make noise flux for an empty drive; POM2 does, and says why.

## What POM2 does not know

New or restated [F]:

- SCC: what an empty FIFO returns after a reset.
  *A read of a real 8530's data register right after a channel reset.*
- W5100: whether SEND_OK waits for the peer's ACK; the wrap `$DFFF -> $C000` of
  the Uthernet II's indirect window. *A real Uthernet II.*
- An empty 3.5" Sony drive: what its read line carries. *RDDATA, no disk in.*
- uPD1990AC: the TP rate at power-on. *A scope, just after the battery is connected.*
- Workstation Card `$7200`: what drives it. *The board traced.*

Carried over from two closed 2026-11 audits, now in the archive:

- VidHD, SHR colour scale: POM2 multiplies a 4-bit component by 17 (`$F` = 255,
  `VidHDShrRow.h`); [D] AppleWin `VidHD.cpp:120-128` @ 3e8054b4 by 16 (`$F` = 240, a
  grey white). Do not align on it: full scale is the natural reading of a linear
  DAC, but no document or measurement was found. *A VidHD capture of white `$FFF`.*
- CFFA 2.0: POM2 models Run 6 (CPLD v2.1). [B] CFFA Manual 2.11 p. 13 and Table 1
  (JP2): the v2.0 CPLD of runs 4-5 has no software EEPROM unlock.

Without a letter, for lack of the document: `Pom2Core.cpp:140`, `:662` (a trace
of the //c Plus ROM); `ImageWriter_Diablo.cpp:35`, `:223` (a LaserWriter
reference); `ImageWriter_EscP.cpp:283`, `:408` (FX-80, MX-80 Type II manuals);
`ImageWriter.h:562` (a capture of what drivers send).

## Limits

- Most documents were read from OCR or a text layer. The comments mostly say so,
  not always.
- A [B] sometimes repeats a statement already graded elsewhere in the
  repository, without opening the document again.
- The Zilog UM010902-0609 pages cited in `Scc8530Device.cpp` were not reopened.
- **Not read: 2044 paragraphs** that name an emulator only (611) or nothing
  (1433). In a sample of the second class, most describe POM2's own code.
