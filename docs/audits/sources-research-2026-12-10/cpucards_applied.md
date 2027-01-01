# cpucards — applying the 2026-12-10 source research

Report: docs/audits/sources-research-2026-12-10/cpucards_report.md. Every passage
below was re-read in the text/OCR copies under
research/downloads/cpucards/ (no PDF re-fetched).

## Behaviour changes (2)

1. **Zip Chip `$C05B` bit 5: overruled, do not apply.** This pass made it the paddle
   delay flag (`$C05F` bit 6) after [B] the 1987 paper manual p. 22 and Table 2 p. 19.
   The code now has it as "language card caching disabled" (`$C05F` bit 7), as MAME
   does ([D] master b2a182f0b7 :2266-2275): [B] Zip's electronic manual and [A by report] ZIPTEST test 7 say the paper
   manual is wrong. Evidence: `src/ZipChip.h` § divergences; pinned by `zip_chip`.
   No //c+ ROM code reads `$C05B` (scanned: only `$C05F`, at bank 0 $FA75, locked).

2. **Z8530 SCC: no start bit in the synchronous modes** — `src/Scc8530Device.cpp`
   `frameHalfBits` (~:1478-1485): sync modes (WR4 D3-D2 = 00) now 2*(bits+parity);
   async modes unchanged (start + data + parity + stop). [B] Zilog SCC Technical
   Manual 00-2057-03 § 2.3.2 p. 2-5: "Start and stop bits are not required in
   synchronous modes. All bits are used to transmit data." SDLC path unchanged.
   Only Workstation Card uses the SCC (SDLC), so no corpus title moves.
   Test: `tests/scc8530_smoke_test.cpp::testSyncModesHaveNoStartBit` (monosync byte
   = 8 bit times; with parity = 9). ctest `scc8530_smoke`: Passed.

## Citation / comment changes (about 30 locations)

- src/ZipChip.h:17-27 header — D -> **B** (manual Table 2 pp. 18-20, register list).
- src/ZipChip.h "writes reach the motherboard", `$C05B` bit 5, `$C05D`: since
  settled otherwise, see item 1 and the Zip entries below. Bit 6 (cache updated)
  reads 0, unmodelled.
- src/ZipChip.h:~128 kSlotDelayMs/kShortDelayMs — D -> **B** (manual p. 21).
- src/ZipChip.cpp:90 PTRIG citation — page numbers corrected (book pp. 22/24).
- src/Z80.h:~143 NMI after DD/FD — **F -> A** (visual6502 Z80 netlist sim, floooh
  2021-12-06; marked "a die's netlist, not a scope").
- src/Z80.h:42 + src/Z80.cpp:382 IM0 — B added (Zilog UM008004-1204 pp. 24-25); [F] scope kept.
- src/Z80.h:50 HALT bus — F -> **B** (UM008004 p. 18) + A by report (redcode wiki);
  still "not modelled", now with the rule.
- src/Z80.h:~217 block I/O flags — D + **A (by report)** Block Flags Test; inference flagged.
- src/M6502.cpp:1364 WAI with I=1 — D -> **B** (WDC W65C816S sheet § 7.13 p. 52; sibling part, W65C02S silent); block compacted.
- src/M6502.h:426 — pointer to the same [B].
- src/M6502.cpp:942 PLP/RTI B bit — D + **A** (visual6502 wiki "6502 BRK and B bit").
- src/Scc8530Device.cpp ~1450 "5 or less" — **F -> B** (Table 5-1 p. 5-2), the seventh follow-up implements the asynchronous encodings.
- src/Scc8530Device.cpp ~1461 sync start bit — **F -> B** (with the behaviour change).
- src/Scc8530Device.cpp ~1272/1284 receiveAllowed/transmitAllowed — D + **B** (§ 7.1.4 WR3 D5 p. 7-6).
- src/Scc8530Device.cpp ~1215 local loopback — D + **B** (§ 7.1.15 p. 7-17, § 6 p. 6-8).
- src/Scc8530Device.cpp ~845 Rx Int on First Char arms — D + **B** (§ 4).
- src/Scc8530Device.cpp ~792 WR0 $20 comment condensed (budget; content kept).
- src/ClockCard.cpp:70 32.768 kHz — D -> **B** (NEC uPD1990AC, 1983 data book p. 792).
- src/Memory.cpp:787 RamWorks bank at reset — D + **B** (RamWorks III manual v1.41 ch. 7 p. 45).
- src/Memory.cpp:814 NSC transfer dropped at power-on — **E -> B** (DS1216E, Dallas 1992 p. 5-23).
- src/Memory.cpp:1509 IOUDIS SET/CLR — D + **B** (IIc TRM 2nd ed. Table 5-8 p. 102).
- src/Memory.cpp:1535 RDIOUDIS polarity — **new conflict written down** (see owner items).
- src/Memory.cpp:2296 $CFFF / INTC8ROM — "Sather p. 7-21 not read" + **B** Sather pp. 5-28..5-29 read (OCR).
- src/Memory.cpp:2072, 2256 — two French comment blocks translated/condensed (budget).
- src/MemoryProfile_IIcClass.cpp:53 $C028 toggle — D + **B** (IIc TRM App. F pp. 363-364).
- src/Keyboard.h:~183 repeat-edge phase — F -> **B partial** (Sather p. 3-18); counter power-up value stays [F].
- src/Keyboard.h:~197 //c repeat rate — D + **B (secondary)** (G. Little, Inside the Apple //c p. 168).
- src/MemoryHeatmapView.cpp:562 page map — **E -> B** (IIe TRM ch. 4 Figs 4-1/4-2, pp. 75-76).
- src/CpuClock.h:296 PAL raster inputs — F -> **B** (ITU-R BT.470-6 Tables 1-1/1-2); aspect stays [F].
- src/SoftCardZ80.h:74 factory switch positions — **F -> B** (SoftCard manual vol. 1, installation step 1, OCR).
- src/SlotPeripheral.h:414 + src/TranswarpCard.h:62, :235 $C074 — D + **B** (TransWarp manual v1.1, OCR).
- src/Ccs7710Card.h:38, src/Ccs7710Card.cpp:186, src/SessionCardsCpu.cpp:383 —
  /DCD,/CTS: both readings written ([B] manual § 5.2 + schematic A.3 + SN75154 vs code), [F] kept.

DEV.md: § Zip Chip (bit 5, unlocked-write reading, $C05D sentence), § Z8530 SDLC
paragraph (sync modes have no start bit), § CCS 7710 (open-DB-25 question), §
Soft switches RDIOUDIS (TRM self-conflict).

## Items NOT changed

### Owner's decision
- **Zip Chip unlocked WRITES reaching AN0-AN3** (report C2): applied 2027-01-01 for
  `$C05A-$C05F` on a socket Zip (`ZipChip::staysInChip`), for code judged to run from
  the cache ([B] manual p. 24). The //c Plus's soldered chip is left out: its ROM
  (bank 1 $FE54-$FE76) writes `$C05F`, `$C05E`, `$C05F`, `STZ $C05D`, `STZ $C05E`
  while unlocked from its uncached reset path; dropping them would change its DHGR
  latch after reset. [F] The cache is approximated.
  Settled by: AN3 of a real Zip on a scope (`TODO.md`, "Zip Chip on a real chip").
- **IIc TRM self-conflict on RDIOUDIS / RDDHIRES polarity** (found in this pass):
  Table 5-8 p. 102 (OCR) prints "RdIOUDis ... (1 = off)" and "RdDHiRes ... (1 = on)",
  both the inverse of POM2 and MAME; Table B-6 p. 318 says "Reserved if IOUDis on
  ($C07E bit 7=1)", agreeing with POM2. **Settled 2026-12-22**: the tables are errata — the //c ROM's self-test and
  its $F3CB routine expect POM2's senses, and the 1989 edition corrects RdDHiRes
  (page images read; `tests/iic_ioudis_dhgr_test.cpp`).
- **TransWarp $C074=3 "until ... cold-booting"**: POM2 (as MAME) re-engages on any
  reset incl. Ctrl-Reset. The card only sees RESET, so likely the same; comment added.

### Needs a page image / real hardware
- **Zip `$C05D` speed table** (C3): implemented. The paper Table 3 prints 19 patterns
  for 18 rates; `$80-$83` = 1.0000 MHz comes from Zip's electronic manual
  (`src/ZipChip.h` § Speed register). See the
  [second follow-up](README.md#second-follow-up-across-ten-subjects).
- **CCS 7710 open-line /DCD /CTS** (C5): needs the 75154 threshold pins (1/15) on a
  real card or clean scan, or a status read with the cable pulled. If HIGH: status
  bits 2/3 = 1 and TDRE inhibited while /CTS high.
- Zip `$C05B` bit 6 (cache updated by data read) — reads 0; needs a cache model.
- SCC five-or-less transmit length in synchronous modes remains open. The asynchronous path now decodes Table 5-1.
- Z80 HALT M1 bus fetches: implemented and tested, see the
  [cross-domain follow-up](README.md#follow-up-across-ten-subjects).
- Z80 block I/O flags: run the Z80 Block Flags Test under POM2's core to tie the [A] to this code.
- All of the report's § 2 rows (RamWorks absent bank, IOUDIS IOU preset, PAL clock,
  etc.) — unchanged, nothing new to cite.
