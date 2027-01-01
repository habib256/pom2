# ALS "The CP/M Card"

How the ALS Z80 card maps memory, calls the 6502 and ticks, and which facts come from the schematic, the Guide or the software.

Files: `src/AlsCpmCard.h` (the schematic, gate by gate), `src/AlsCpmCard.cpp`, `tests/als_boot_probe.cpp` · Z80 core: [cpu-z80.md](cpu-z80.md) · backlog: [CARDS-011](../backlog/cards.md#cards-011)

Catalog key `alscpm`. Asked for by a letter about a Z80 card run in "ALS CP/M
Card" mode with an SSC-compatible serial card. No emulator had it (MAME's
`a2bus/cards.cpp`: `softcard`, `applicard`; AppleWin: `CT_Z80` = SoftCard), and its
register map is in no manual: it was read off ALS's software, then checked against
ALS's schematic. `als_boot_probe` (probes target) boots a disk against a logging
stub card.

## Sources (opened, not in the tree except Disk 1)

- **[B]** *The CP/M CARD User's Guide*, ALS 1982,
  <https://www.callapple.org/wp-content/uploads/2024/07/ALS-CPM-Card.pdf> (§ 5: 6 MHz
  Z80B, 2 MHz while it touches the Apple; "an additional 64K"; banks by an OUT of
  0/1; a write to the slot toggles the Z80; an on-card clock interrupting with
  RST 30).
- **[C]** CP/M 3.01C, VintageWare via Asimov `images/cpm/os/`: the 5.25" disks and
  the ProDOS `/BOOT` (`CPM3.SYSTEM`, `ZBOOT`, `CPMLDR`, `RWTS`, `APPLE`). Facts
  below without another grade are [C]: the contract the card must meet, not a
  measurement of it.
- **[B]** The schematic: ALS "CP/M CARD" rev A, 05-04-83, two sheets,
  github.com/mildstorm/TheCPMCard @ aa57c4ef, `CPM/CPM Card Schematic.pdf` (no
  licence stated). Read 2026-12-04 on the page images (`pdfimages` extracts them at
  600 dpi). It settles the clock (a CD4020 on phase 1, Q14 = phase 1 / 16384, never
  reset; pinout from TI's CD4020B data sheet SCHS030D), the acknowledge (`$F7` from
  U13 driving D3 low, the request cleared by /INTAK in every mode), the Apple's /IRQ
  ANDed onto the Z80's /INT and readable on D0 of any IN, the undecoded bank port,
  and the Z80's /NMI tied high.
- The bank-0 map is in U26, a 512 x 8 bipolar PROM. A third party read it from the
  chip (same repository @ 3baedff7, `mame/roms/a2cpmcard.zip`, CRC32 7b010a70, not
  copied here): it confirms the map, but not where the window ends.

## Memory

- **Bank 0 = the Apple, SoftCard map with Z80 A15 inverted**, below $E000; Apple
  $7000-$8FFF unreachable. Every address fits it: ZBOOT/CPMLDR at $0000/$0100, the
  call page at $7300 (Apple $0300), Apple $C000 at $6000, CPM3.SYS's banked BDOS/BIOS
  at $2B00-$5FFF = Apple $BB00-$BFFF and the language card.
- **Bank 1 = card RAM $0000-$DFFF; $E000-$FFFF common** (resident BDOS/BIOS at
  $F200). 56 + 8 KB = the card's 64 KB.
- **Bank select** = BIOS SELMEM $F944: `OUT ($00)` of $F0 (bank 0) or $FF (bank 1),
  data bit 0. [B] The Guide (§ 5.2 p. 28, page image) instead writes 0 or 1 to "I/O
  location 0F0H". The schematic decodes no address line, so both work, and the model
  does not decode the port.

## Detection and calls

- **Detection.** CPM3.SYSTEM ($237D) / Disk 1 boot ($0900) clear $08FE, copy an
  8-byte SoftCard stub to Apple $1000 and `STA $Cn00` for n = 7…1. A SoftCard runs the
  stub at Z80 $0000, which toggles straight back. The ALS starts at Z80 $0000 = Apple
  **$9000**, where ZBOOT is loaded (CPM3.SYSTEM's load table: rwts $8800, apple $0300,
  zboot $9000, cpmldr $9100); ZBOOT finds no RAM at Z80 $5000, stores $FF to Z80 $78FE
  (Apple $08FE) and its toggle address $6n00 at $73C9.
- **6502 ↔ Z80 calls** go through Apple page 3 (the `apple` file): the 6502 loops at
  $035C saving A/X/Y/P/S in $45-$49, `STA $Cn00`, then `JSR ($03C7)`; the Z80 side
  ($7312/$7335) stores the target and toggles through $6n00. $7388/$7392 read and write
  any Apple byte via the 6502.
- **Console.** The BIOS keeps an IOBYTE: each character entry copies $0003 from the TPA
  bank and dispatches on the field (banked BIOS $5B6F): slot per value at Apple
  $08F5-$08F8, driver per card type. CONST follows CON:, AUXIST follows RDR:.

## Clocks and interrupts

- **Tick.** [B] Phase 1 / 16384 (schematic): 62.29 Hz on an NTSC machine (1.020484 MHz,
  Sather IIe Table 3.1 p. 3-5; 62.42 of POM2's seconds, whose NTSC clock leaves out the
  long cycle), 61.99 Hz on a PAL one. [C] The BIOS handler at $FB94 counts $3C ticks to a
  second, so CP/M Plus's clock gains about 4 % on the real card, and in POM2.
- Vectors at $0030 and $0038 of bank 1; interrupts only enabled in bank 1; no port read
  to acknowledge: the acknowledge cycle clears the request in **every** interrupt mode.
- **Speed.** 6 MHz on card RAM, each opcode fetch in bank 1 half a T-state longer ([B] at
  least that, sheet's U6; [F] whether 4.5 or 5 T). An Apple access waits for the next
  bus-cycle edge then takes the whole cycle (NOPs fetched from Apple memory run at one per
  2 bus cycles).
- While the 6502 owns the bus the Z80 stops: [B] its /WAIT has no address term (the MAME
  port below lets it run on from its own RAM).

## Open

- **[F] Where the bank-0 window ends**: $E000 in the Guide (Fig. 5-1 p. 28) and as the
  common memory base of 3.01C started from ProDOS [C], used here; $F000 in the unmerged MAME
  port of the same repository [D]; $7FFF as sheet 2 draws the LOCAL gate, with which that
  ProDOS start fails while the 3.01C and 3.01B2 floppies boot. No boot touches bank-0
  $E000-$EFFF.
- **The Z80's clock in bank 0**: [B] sheet 2 takes it from the Apple's 7M gated by phase 1,
  about 2 T-states per bus cycle, card RAM included, where POM2 runs card RAM at 6 MHz.

## Tests

`als_cpm_card` pins the speed and 3.01C's ProDOS path: booted from ProDOS on a slot-5 hard
disk (`disks_3.5/als_cpm3_prodos_800k.po`, A: = /CPM/SYSTEM through MLI calls), INITRAM builds
the RAM disk in ProDOS's /RAM and it answers as D:. INITRAM comes from the 3.01C ProDOS disk
(`disks_5.4/dsk/als_cpm3_prodos_disk_301c.cpm`, CP/M sector order, read by `pom2_cpm`), PIP
from Disk 1.

- Trap: the BIOS picks 8- or 16-bit block numbers from the volume's size, read at `$CnFC` of the
  card's page. A hard-disk card that claims 60 138 blocks for an 800K volume (true size 1600)
  makes its DIR, PIP, INITRAM… load as garbage.
- Media: Disks 2 and 3 end their directory in a sector the formatter never wrote (zeros, read as
  free entries).
