# RGB and graphics cards (Le Chat Mauve family, Video-7, VidHD): evidence report

Research pass of 2026-12-10, from the 36 F/E and 32 D claims in
`research/rgbcards.txt`. Two new sources changed the picture:

1. **The Video-7 manual itself.** *64K RGB Interface Manual*, Video-7
   Inc., © 1984, 56-page scan, image only. I OCR'd it with tesseract and
   checked Appendix A (p. 41), § 7.6.4 (p. 40) and p. 3 against the page
   images. POM2 had only seen it quoted second-hand, through AppleWin PR #837
   and MAME. Apple's rebadged version of the same card is also available:
   *Apple IIe Extended 80-Column Text/AppleColor Adaptor Card*, 128 pages,
   with an Acrobat OCR text layer.
2. **The VidHD firmware 1.15, disassembled** (grade C). The firmware is
   `usr/bin/vidhd`, taken from the initramfs inside `VidHD-1.15-20190215.img`,
   which callapple.org serves. Its sha256 is `94c25a87…c26dbd`. The binary is
   stripped, but its dynamic symbols survive (`Video_Simulate`, `DrawVideo`,
   `Video_Report`, the colour tables). I disassembled it with Apple's
   llvm-objdump 17. The bus decoder is a 256-entry jump table at va
   `0x4133bc` (`$C0xx` low byte → handler), and every handler can now be read
   directly.

A note on addresses. In .text and .rodata, file offset = va − `0x400000`;
in .data, file offset = va − `0x410000`. **POM2's existing citations of
`Video_Simulate` and `Video_Report` ("file offsets 0x411954 / 0x411d1c /
0x41132c", "0x409844, 0x409b18, 0x409a50") are virtual addresses, not file
offsets.** The .data ones (`0x164a8`, `0x164f8`) really are file offsets.
That is a small citation defect to fix in `VidHDCard.h` and DEV § VidHD.
Below I give both forms.

---

## 0. CONTRADICTIONS first

### C1. VidHD Show Scan-lines: POM2's percentages are wrong, and so is its reading of the table (`src/VidHDPreferences.h:101-115`, DEV § VidHD table) — confidence HIGH

* **What POM2 does.** It sets the gap row to Light 50 %, Medium 25 %,
  Dark 0 %, No 100 %. The comment says the firmware tables "shift right and
  mask — 0, 25, 50, 100 %" and that the panel order is Light, Medium, Dark,
  No.
* **What firmware 1.15 does** [C]:
  * **The panel's name table is ordered `No, Light, Medium, Dark`** (indices
    0-3). It is the pointer table at va `0x4129f8` (file `0x129f8`):
    `"No    "`, `"Light "`, `"Medium"`, `"Dark  "`.
  * `Video_Report` at va `0x409994-0x4099dc` (file `0x9994`) takes the new
    index w19 (0..3) and does four things:
    1. stores it at state+8;
    2. loads the name from `0x4129f8[w19]`;
    3. loads the mask from `au64VisibleScanLineMask[w19]` (va `0x4264b0`,
       through x20 = `0x4260c0` + `0x3f0`);
    4. loads the shift from `au8VisibleScanLineShift[w19]` (va `0x4264a8`,
       through x20 + `0x3e8`).

    The reset routine at va `0x40a444-0x40a450` reloads both tables from
    state+8 the same way.
  * **The tables are applied by subtraction, not as brightness.**
    `DrawVideo` does `gap = p − ((p >> shift) & mask)` on four packed
    ARGB1555 pixels. You can see it at va `0x40ac40-0x40ac58`: `lsr x3, x2,
    x3; and x3, x3, x0; sub x3, x2, x3`. The same three instructions appear
    at `0x40ad34/3c/48`, `0x40ae24/2c/38`, `0x40b5ac/b4/c0`,
    `0x40b814/1c/2c`, and at least eight sites in all.
  * The tables are shift {0, 2, 1, 0} and mask {0, `$1CE7`×4, `$3DEF`×4,
    `$FFFF`×4}. `$1CE7` and `$3DEF` are the per-component masks of an
    ARGB1555 pixel shifted right by 2 and by 1. So the gap is:

    | Index | Name | Gap |
    |---|---|---|
    | 0 | No | p − 0 = **100 %** |
    | 1 | Light | p − p/4 ≈ **75 %** |
    | 2 | Medium | p − p/2 ≈ **50 %** |
    | 3 | Dark | p − p = **0 %** |

    This order is monotonic and matches the names. Each 5-bit component c
    becomes c − ⌊c/4⌋ for Light and c − ⌊c/2⌋ for Medium, so the result
    rounds up.
* **Fix.** Light 75, Medium 50, Dark 0, No 100. The [F] closes.
* **Also seen, not traced:** the subtraction occurs at eight or more painter
  sites in `DrawVideo`, so the gap is probably applied to the Apple modes
  too, not only to SHR. POM2 applies it to SHR only. Whether the eight sites
  include TEXT, HGR and so on is [F]; tracing `DrawVideo`'s per-mode dispatch
  would settle it.

### C2. VidHD `$C021` bit 7 is the "Monochrome Hi-Res" flag, not a grey-picture switch (`src/VidHDPreferences.h:136-148` `drawsGrey`; `VidHDCard.cpp:353`; DEV table row `$C021`) — confidence MEDIUM-HIGH

* **What POM2 does.** `$C021` bit 7 makes the card draw its whole picture,
  SHR included, in BT.601 grey, like HDTV Black & White. POM2 marks this [F]
  and cites [D] SuperDuperDisplay.
* **What firmware 1.15 does** [C]:
  * **The handler.** The `$C021` case is at va `0x412268`. It acts on WRITES
    only: `tbnz w1,#3` skips packets with type bit 3 set, and the `$C01F`
    handler at va `0x41228c` acts only on that same bit, which identifies it
    as the read flag. The handler stores bit 7 at state+0x20164, then
    recomputes the mode.
  * **The Control Panel writes the same two fields.** At `0x409a14`,
    `0x409c30` and `0x409d30`, the "Monochrome" choice sets state+0x20164 and
    state+0x20178. Its name table (va `0x412a18`) is `No`, `Hi-Res and
    DHGR`, `Double Hi-Res (DHGR)`. Index 1 sets both fields, index 2 sets
    only 0x20178, and No clears both.
  * **0x20178 is NEWVIDEO bit 5:** the `$C029` handler stores `ubfx #5` there
    (va `0x412214`).
  * **So `$C021` bit 7 is the register image of the panel's "Monochrome:
    Hi-Res and DHGR".** A program's write and the panel land in the same
    flag.
  * **Mode selection.** It happens at va `0x409240-0x40931c`. HGR becomes
    mode 5 + (0x20164 ≠ 0): 5 is colour HGR, 6 is monochrome HGR. Colour DHGR
    becomes mode 7 + (0x20164 ≠ 0): 7 is colour, 8 is monochrome; NEWVIDEO
    bit 5 forces 8. **SHR (mode 9) never consults it.**
  * In the IIGS Video Mode, the lo-res painter at va `0x40c800` also leaves
    the colour-table path when the flag is set. That branch goes to va
    `0x40d598`, which the HDTV modes share.
  * The grey tables (`ColorIndex_ColorTable_GS_GRAY` /
    `ColorIndex_ColorTable_HDTV_GRAY`) are selected by the **Video Mode**
    (state+4 == 3, "HDTV Black & White"; see C4), not by `$C021`.
* **Consequence.** `drawsGrey()` should be `m == HdtvBw` only. `$C021` bit 7
  should act like `Monochrome::HiResAndDhgr`, and it overrides the panel's
  choice, as NEWVIDEO bit 5 does for `Monochrome::Dhgr`.
* **Still [F]:** whether modes 6 and 8 paint white or the text colour (the
  DHGR-mono row "white rather than the text colour" in DEV), and exactly
  what `0x40d598` paints.

### C3. VidHD on RESET: the colours go back to white on black, the border to black, and much more is cleared than NEWVIDEO (`src/VidHDCard.h:255-260` `onReset`; DEV "A bus RESET clears NEWVIDEO ... and nothing else") — confidence MEDIUM

* **What POM2 does.** `onReset()` clears only NEWVIDEO. It keeps the
  colours, the pause and the panel phosphor, and marks that [F], from [D]
  AppleWin.
* **What firmware 1.15 does** [C]: a bus packet whose type bits
  (`type & $87`) are 0 is dispatched to a reset routine. The dispatch is at
  va `0x411974-0x411980` → `0x411d00` → `bl 0x40a370`.
  * **The routine runs once per run of such packets.** At va `0x40a370-0x40a388`
    it compares the packet counter with the last one seen and returns if the
    difference is 1.
  * **The same routine runs at start-up**, after `Spi_Init` (va
    `0x4114b0`), and from `DriverCommand` (va `0x40f7b4`).
  * **What it clears (va `0x40a38c-0x40a47c`):**
    * NEWVIDEO's images at 0x20170-0x2017C, `stp xzr,xzr`: SHR, linear,
      DHGR-mono and bank. This includes the panel's "Monochrome: DHGR" flag,
      which shares 0x20178.
    * NEWVIDEO bits 1-4 at 0x201e7.
    * `$C02B`'s language images at 0x20180 and 0x20188. The 50/60 Hz bit at
      0x20184 is **kept**.
    * The display soft-switch images at 0x201a0-0x201b0 (PAGE2, HIRES, AN3, …).
    * The `$C036` image at 0x201e3.
  * **What it sets:**
    * the text colour index to 15 (0x20168);
    * the foreground to `ColorIndex_ColorTable_GS[15]` (white, 0x2016a), so a
      Control Panel phosphor (entries 16 and 17) is lost;
    * the background to `ColorIndex_ColorTable_GS[0]` (black, 0x2016c);
    * the border to `$8000`, which is black (0x2018c, 0x20190);
    * the `$C022` register image at state+0x52 to `$F0`;
    * sixteen palette halfwords at state + 2·(0x100e0+i) to `$8000`.
  * It also sets the mode to TEXT (state+0x24 = 1) if it was an extended
    mode (> 9).
  * **What it keeps:** the pause mask (0x201e8), the `$C021`/HGR-mono flag
    (0x20164), the TEXT image (0x20198), the scan-line and Video Mode
    choices, and the 50/60 Hz bit.
  * **A paused card ignores RESET altogether.** The pause test (va
    `0x411960-0x411970`) runs before the type-0 dispatch.
* **Why MEDIUM.** That a type-0 packet *is* the bus RESET is an inference.
  The packet format comes from the card's PSoC 5 program
  (`CreatorProgramBytes_dat`), which I did not disassemble. What supports
  it: the routine restores exactly the power-on state; it runs once per
  that RESET clears NEWVIDEO. A Ctrl-Reset on a real card after
  `POKE 49186,214` would settle it (grade A). Until then the firmware
  reading outranks AppleWin's model, which never claimed anything about the
  colours.

### C4. Video-7 manual vs. the "mixed" switch sequence — an internal error in the manual, which POM2 should NOT follow (no code change; documentation note) — confidence HIGH

* § 7.6.4 (p. 40, checked on the page image) gives the mix-mode sequence
  as: reset 80COL, AN3 edge, AN3 edge, "this sequence will set Flg1 and Flg2
  to a logic one". That is word for word the 560-mono sequence of § 7.6.1
  (p. 37).
* Appendix A (p. 41, page image) gives **Mix = F2 F1 = 1 0** and 560 =
  `1 1`.
* Apple's rebadged manual (ch. 6, "MODE 3 (MIXED MODE)", PDF p. 75) gives
  80COL off, edge, 80COL on, edge.
* US 4,631,692 agrees with Apple and Appendix A.
* POM2 follows Appendix A, Apple and the patent, which is correct. Cite all
  three wherever the Video-7 manual's sequences are quoted, so nobody "fixes"
  the code from § 7.6.4.

### C5. Double lo-res on the Eve (plan § 1 table and § 6, "POM2 renders it [F]") — confidence LOW (grade E source)

* fenarinarsa, *Le Chat Mauve sur Apple II* (fenarinarsa.com/?p=1370), has
  a dated note: «[update 05/06/2022: Correction du support Double LoRes sur
  EVE]». The corrected body says the Eve does not support DGR: «TEXT, GR,
  HGR, TEXT80, DHGR (pas de Double LoRes)» and «N'est pas supporté par la
  carte EVE alors que c'est un mode standard sur IIe».
* The note gives no measurement, so this is [E]. It is plausibly
  second-hand [A], from the same friend's Eve as AppleWin #764/#850. The Eve
  manual also never mentions double lo-res.
* POM2 renders DGR on the Eve. Not a code change on this evidence alone, but
  the plan's "?" should cite this note. Settled by: an Eve owner's capture of
  a DGR screen.

---

## 1. Table: claims improved

Grades: current → proposed. Verdict: C = CONFIRMS, X = CONTRADICTS, R = REFINES.

| # | file:line | cur | new | Source | Quote / precise paraphrase | Verdict | Ready-to-paste citation |
|---|---|---|---|---|---|---|---|
| 1 | `src/VidHDPreferences.h:106` (+ :101-105) | F | C | VidHD fw 1.15 `usr/bin/vidhd` (sha256 94c25a87…): `Video_Report` va 0x4099a0-0x4099dc, name table va 0x4129f8, `DrawVideo` va 0x40ac40-0x40ac58 | Names `No, Light, Medium, Dark` index the shift/mask tables; gap = p − ((p>>s)&m) → 100/75/50/0 % | **X** | `// [C] VidHD fw 1.15 usr/bin/vidhd: Video_Report va 0x4099a0 (names va 0x4129f8: No, Light, Medium, Dark) indexes au8VisibleScanLineShift / au64VisibleScanLineMask; DrawVideo va 0x40ac40-58 gap = p − ((p >> s) & m) — No 100 %, Light 75 %, Medium 50 %, Dark 0 %.` |
| 2 | `src/VidHDCard.h:210` (`shrEnabled`, `$81`) | F | C | fw 1.15 `$C029` case va 0x4121ec-0x412224; mode select va 0x409240-0x409270 | bit 7 → state+0x20170 alone selects mode 9 (SHR); linear flag 0x20174 = bit 7 OR bit 6 (`cmp wzr, w26, lsr #6; csinc`); `$81` = SHR on | **C** | `// [C] VidHD fw 1.15: $C029 handler va 0x4121ec — bit 7 alone selects SHR (mode 9, va 0x409268); the linear flag is bit 6 OR bit 7, as the IIgs ("bit 6 is overridden").` |
| 3 | `src/VidHDCard.h:255-260` (`onReset`) and DEV "nothing else" | F (+D) | C (packet identity F) | fw 1.15 reset routine va 0x40a370-0x40a47c, called on type-0 packets va 0x411980→0x411d04 | Clears NEWVIDEO (incl. bits 1-4), `$C02B` language, display switch images; sets text white/black from GS[15]/GS[0], border black, `$C022` image `$F0`; keeps pause, `$C021` flag, 50/60 Hz | **X** | `// [C] VidHD fw 1.15: reset routine va 0x40a370 (type-0 bus packet, va 0x411980) clears NEWVIDEO and $C02B's language, sets text GS[15] on GS[0] ($C022 image $F0) and a black border; keeps the $C06E pause and $C021. [F] that a type-0 packet is /RESET (the PSoC program not read). Settled by: Ctrl-Reset on a card after POKE 49186,214.` |
| 4 | `src/VidHDCard.h:118` ("path of a guest's $C022 write … not traced") | F | C | fw 1.15 `$C022` case va 0x412230-0x412264 (+ 0x412634 for the grey branch); `$C034` va 0x4120d4-0x412104 | fg = `ColorIndex_ColorTable_GS[D>>4]`, bg = `[D&15]` (via [sp+0x80] = va 0x4264f8); `_GS_GRAY` (va 0x4264d0) when Video Mode = 3 (HDTV B&W); border = `[D&15]` replicated ×4 | **C** | `// [C] VidHD fw 1.15: $C022 case va 0x412230 — fg ColorIndex_ColorTable_GS[D>>4], bg [D&15] (…_GS_GRAY in HDTV Black & White, va 0x412634); $C034 va 0x4120d4 — border [D&15]. Every $C0xx byte is also kept in the register image at state+0x30+low byte (va 0x411eec).` |
| 5 | `src/VidHDCard.h:118` (5→8-bit widening) | F | F (refined) | fw 1.15 framebuffer writes: `strh` of ARGB1555 table entries (e.g. va 0x40c850-0x40c860) | The firmware never widens: the ARGB1555 framebuffer goes to the Allwinner H5's display engine (DE2.0) | **R** | `// [F] The 5-to-8-bit widening is the Allwinner H5 display engine's (the fw 1.15 framebuffer is ARGB1555, va 0x40c850). Settled by: Allwinner DE2.0 spec, UI/overlay-channel format conversion (linux-sunxi, bot-walled 2026-12-10).` |
| 6 | `src/VidHDCard.cpp:109` (IIGS mode paints lo-res from the GS table) | F | C | fw 1.15 `DrawVideo` va 0x40c7d4-0x40c868 | With Video Mode = 1 (IIGS) and the `$C021`/HGR-mono flag clear, the lo-res nibble (low/high by block half) indexes `ColorIndex_ColorTable_GS` (va 0x4264f8), 7 px × 2 per nibble; HDTV modes (2, 3) go elsewhere (va 0x40d598) | **C** | `// [C] VidHD fw 1.15: DrawVideo va 0x40c7f0-0x40c850 — in the IIGS Video Mode lo-res is painted from ColorIndex_ColorTable_GS (unless $C021 bit 7 is set).` |
| 7 | `src/VidHDPreferences.h:145` (`drawsGrey`) + `:143` [D] SuperDuperDisplay; `VidHDCard.cpp:353` | F / D | C | fw 1.15 `$C021` va 0x412268; panel Monochrome va 0x409a14 / 0x409c30 / 0x409d30 (names va 0x412a18); mode select va 0x4092e4-0x40931c | `$C021` bit 7 = the panel's "Hi-Res and DHGR" flag → HGR mode 6, DHGR mode 8; not consulted for SHR; grey comes only from Video Mode 3 | **X** | `// [C] VidHD fw 1.15: $C021 (writes only, va 0x412268) sets the flag the panel's "Monochrome: Hi-Res and DHGR" sets (va 0x409a14): mono HGR (mode 6) and DHGR (mode 8), va 0x4092f0-0x40931c; SHR (mode 9) ignores it. Grey = Video Mode HDTV Black & White only.` |
| 8 | DEV § VidHD table, `$C068` "[F] its bits on a //e" | F | C | fw 1.15 `$C068` case va 0x411f58-0x411f78; `$C002-$C005` va 0x41255c-0x412548; `$C054/$C055` va 0x411fec/0x412008 | bit 6 → PAGE2 image (the field `$C054/$C055` drive), bit 5 → RAMRD (as `$C002/$C003`), bit 4 → RAMWRT (as `$C004/$C005`) — IIgs STATEREG order | **C/R** | `// [C] VidHD fw 1.15: $C068 va 0x411f58 — bit 6 PAGE2, bit 5 RAMRD, bit 4 RAMWRT, the same fields $C054/55, $C002/03, $C004/05 drive (IIgs STATEREG order).` |
| 9 | DEV § VidHD table, `$C02B` "nothing acts on it" | B (latched) | C (behaviour) | fw 1.15 `$C02B` case va 0x4121bc-0x4121e0; line wrap va 0x411bc8-0x411bec | bit 4 → 312 vs 262 lines in the card's beam counter; bit 3 enables, bits 7-5 select `Font_ChangeLanguage` | **R** | `// [C] VidHD fw 1.15: $C02B va 0x4121bc — bit 4 = 312 / 262 lines (va 0x411bcc), bits 7-5 language font when bit 3 is set (Font_ChangeLanguage).` |
| 10 | `src/VidHDCard.cpp:209-211` (vertical geometry) | F | C (partial) | fw 1.15 va 0x409320-0x409334 | HDMI row = 5 · line − 60, kept while ≤ 1079: every mode uses 5 rows per bus line, and the 1080-row frame is a 216-line window | **R** | `// [C] VidHD fw 1.15 va 0x409324: HDMI row = 5 × line − 60 (≤ 1079) — 5 rows a line in every mode, a 216-line window. [F] which counter line is the first visible one (so whether 192 lines sit centred, 60 a side). Wide Borders not traced.` |
| 11 | `src/LeChatMauveCard.cpp:176`, `src/LeChatMauveCard.h:402` (AN3 powers up HIGH) | D | B | Video-7 *64K RGB Interface Manual* (1984) § 6.4 p. 34; Eve manual § VII-2 | «The switch comes up inactive, or set, during power-up or upon a system-reset»; Eve: «AN3 est branché à l'allumage de l'Apple //e» | **C** | `// [B] Video-7 64K RGB Interface Manual (1984) § 6.4 p. 34: AN3 «comes up inactive, or set, during power-up or upon a system-reset»; [B] Eve manual § VII-2: «AN3 est branché à l'allumage».` |
| 12 | `src/LeChatMauveCard.cpp:392` (Video-7 latch → four modes) | D | B | Video-7 manual Appendix A p. 41 (page image) | F2 F1: 00 = 140×192, 01 = 160×192, 10 = Mix, 11 = 560×192 | **C** | `// [B] Video-7 64K RGB Interface Manual (1984) App. A p. 41: F2 F1 = 00 140×192, 01 160×192, 10 mix, 11 560×192 (§ 7.6.4's mix sequence repeats § 7.6.1's by mistake — App. A, Apple's AppleColor manual ch. 6 and the patent agree on 10).` |
| 13 | `src/LeChatMauveCard.cpp:495` (Video-7 F/B HGR) | D | B | Video-7 manual § 7.5 p. 36; App. A row 11 | F/B HIRES = AN3 0, HIRES 1, 80COL 0; «A "one" chooses the foreground color (high nibble in extension RAM), while a "zero" chooses the background color (low nibble)» | **C** | `// [B] Video-7 64K RGB Interface Manual § 7.5 p. 36 + App. A (AN3 0, HIRES 1, 80COL 0): a 1 dot = aux high nibble (foreground), a 0 = low nibble.` |
| 14 | `src/LeChatMauveCard.cpp:544` (Video-7 F/B text) | D | B | Video-7 manual § 7.2 p. 35; App. A row 7 | «The most significant nibble of each byte is used to generate any one of 16 foreground colors while the least significant nibble is used for the background»; F/B text = AN3 0, TEXT 1, 80COL 0 | **C** | `// [B] Video-7 64K RGB Interface Manual § 7.2 p. 35 + App. A: F/B text = AN3 off, TEXT, 80COL off; aux high nibble = foreground, low = background.` |
| 15 | `src/LeChatMauveCard.h:332` (Video-7 hi nibble = fg) | D | B | Video-7 manual §§ 7.2, 7.5 | as rows 13-14 | **C** | `// [B] Video-7 64K RGB Interface Manual §§ 7.2 (p. 35), 7.5 (p. 36): high nibble foreground.` |
| 16 | `src/LeChatMauveCard.cpp:548`, `src/LeChatMauveCard.h:374-379` (DIP text colour) | D | B (names) / D (indices) | Video-7 manual p. 3; Apple *Extended 80-Column Text/AppleColor Adaptor Card* manual, Fig. 2-1 (PDF p. 26) | Two switches select green, blue, amber or white 40/80-col text. Apple: SW1 SW2 = White OFF OFF, Amber OFF ON, Blue ON OFF, Green ON ON (Video-7's drawing shows the opposite polarity — irrelevant to POM2, which names colours) | **R** | `// [B] Video-7 64K RGB Interface Manual p. 3; Apple Extended 80-Column Text/AppleColor Adaptor Card manual Fig. 2-1: two switches give green, blue, amber or white text. [D] AppleWin RGB_SetVideocard @ 7fd7fd7c: those as lo-res 12, 6, 9, 15.` |
| 17 | `src/LeChatMauveCard.h:386-390` (inverse text kept white) | D (+B second-hand) | B | Video-7 manual p. 3 and § 7.1 p. 35; Apple AppleColor manual ch. 1 "Features" (PDF p. 21) | «Highlighting of text (inverse mode) however, is always done in white»; § 7.1: in 80-col mixed text «hard-switch-selectable color on black background in normal video, and black on white in inverse video»; Apple: «highlighting of text (i.e., inverse video) is always white» | **C** (inverse) / flashing stays D | `// [B] Video-7 64K RGB Interface Manual p. 3, § 7.1 p. 35; Apple AppleColor Adaptor Card manual ch. 1: inverse text always white (black on white). [D] AppleWin UpdateText40/80ColorCell @ 7fd7fd7c for flashing.` |
| 18 | `src/LeChatMauveCard.h:60-65` (Video7 header "[D] MAME rgb_monitor semantics") | D | B | Video-7 manual §§ 7.2-7.6, App. A | four DHGR modes incl. 160×192 («uses all eight bits … each nibble … a color pixel … not rotated»), F/B text, F/B HIRES | **C** | `// [B] Video-7 64K RGB Interface Manual (1984) ch. 7 + App. A; MAME apple2video.cpp @ e1479b7a [D] implements the same.` |
| 19 | `src/LeChatMauveCard.cpp:109` (power-on in colour: [D] AppleWin, MAME) | D | B (Video-7 only) | Video-7 manual § 7.6.1 p. 37 | «This mode [560×192 B&W] is the default double HIRES video mode upon power-up» | **X** for AppleWin/MAME on the Video-7; **C** for POM2's Video-7 | `// [B] Video-7 64K RGB Interface Manual § 7.6.1 p. 37: 560×192 B&W «is the default double HIRES video mode upon power-up» — AppleWin / MAME's colour power-up is wrong for this card.` |
| 20 | `src/LeChatMauve_ImGui.cpp:270` (the "spec" polarity of bit 7) | D | B (the baseline) | Video-7 manual § 7.6.4 p. 40 | «When the software sets the most significant video bit to a logic "zero" the hardware displays the remaining seven bits as bit-mapped video; a logic "one" … as color pixels» | **C** | `// [B] Video-7 64K RGB Interface Manual § 7.6.4 p. 40: bit 7 = 0 mono, 1 colour; the toggle itself is [D] AppleWin's -rgb-card-invert-bit7.` |
| 21 | plan § 3.3 ("[B via D]" Video-7 «color aberrations») | B via D | B | Video-7 manual § 7.6.4 p. 40 | «color aberrations will occur at the leading and trailing edges of the transitions … may be eliminated by blanking enough bytes» | **C** | `// [B] Video-7 64K RGB Interface Manual § 7.6.4 p. 40 (read directly).` |
| 22 | `src/LeChatMauveCard.h:392` ("The RVB Graph tints every character [F]") | F | B | FR 2 509 560 A1 (Chaillat & Chaligne), description, text-mode paragraph; RVB Graph manual p. 10 | «Mode texte: lorsque TEX=0, le bit 31 est dirigé vers le "select" d'un multiplexeur 4 canaux» — the dot stream selects CT or black, no attribute decode; manual: «Les lignes de texte apparaîtront dans la couleur CT» | **C** | `// [B] FR 2 509 560 A1, text-mode paragraph + Fig. 4: the dot selects CT or black — no inverse/flash decode, so every lit dot (an inverse cell's background too) is CT; manual p. 10.` |
| 23 | `src/LeChatMauveCard.h:273` (RVB Graph "usual colours … at power-on [F]") | F | B (displayed colours) / F (register contents) | FR 2 509 560 A1, hi-res paragraph | «Un système parallèle permet de remplacer ces registres par des informations couleur prédéfinies à l'allumage de l'ordinateur (fig. 4)» | **R** | `// [B] FR 2 509 560 A1: «informations couleur prédéfinies à l'allumage» — the hard-wired colours (U = 0) at power-on; the 74LS170 files stay «indéterminé» (manual p. 9) [F].` |
| 24 | `src/LeChatMauveCard.cpp:561` (Eve TXT16 + TXTGREEN both on [E]) | E | E (reasoned from B) | Eve manual ch. IX p. 119 (OCR, apple2.org.za `lechatmauve_eve_manuel_ocr.pdf`) | «TXTGREEN lorsqu'il est branché remplace la visualisation **monochrome blanche** des écrans texte 40 et 80 colonnes par une visualisation monochrome verte» — TXT16's colour screen is not "monochrome blanche", which supports POM2's choice | **R** | `// [E] reasoned from [B] Eve manual ch. IX p. 119: TXTGREEN replaces «la visualisation monochrome blanche» — the colour text of TXT16 is not one; no statement of the pair.` |
| 25 | `src/LeChatMauveCard.cpp:279`, `src/LeChatMauveCard.h:99` (Eve switch decoded on a read) | F | F (refined) | Eve manual ch. IX p. 117 (OCR) | «Les commutateurs de la carte ève et ceux de l'Apple //e fonctionnent de la même façon : [une adresse] à les brancher, une autre à les débrancher» … «Il faudra écrire à ces adresses car, à chaque fois la donnée sera mémorisée dans … CPREG» — the "same way" sentence leans toward address-only decode; the "écrire" is motivated by CPREG, not by the switch | **R** | `// [F] Eve manual p. 117: the switches «fonctionnent de la même façon» as the //e's (address decode), and «il faudra écrire … car … CPREG» — writing is for CPREG; a read is not ruled out. Settled by: LDA $C0B9 on a real Eve.` |
| 26 | `src/LeChatMauveCard.cpp:148`, `.h:267` (CPREG kept on Ctrl-Reset [E]) | E | E (refined) | Eve manual ch. IX p. 119 | «Lorsque LOCKRES est débranché tout <Ctrl-Reset> débranche tous les commutateurs de la carte ève (la carte étant ainsi remise dans son état à l'allumage de l'Apple //e)» — names only the switches; CPREG's power-on value is never given | **R** | `// [E] Eve manual p. 119: Ctrl-Reset «débranche tous les commutateurs … (la carte étant ainsi remise dans son état à l'allumage)» — CPREG not named.` |

**Count.** 18 claims raised by at least one grade:
* VidHD, to [C]: rows 1, 2, 3, 4, 6, 7, 8, 9, 10.
* Video-7, D → B: rows 11-21. Several are the same fact at different
  sites.
* RVB Graph, F → B: row 22.

Five claims are refined without a raise: rows 5, 23 (partly raised), 24,
25 and 26. Three of the raises contradict the current code: rows 1, 3 and 7.

---

## 2. Other findings, not on the claim list (VidHD fw 1.15, [C])

* **`$C022` / `$C029` / `$C034` / `$C035` / `$C02B` / `$C068` latch on
  READS too.** The `$C0xx` jump table (va `0x4133bc`) receives reads: the
  `$C01F` handler acts only on reads, to snoop RD80VID's bit 7. These
  handlers carry no read/write check. `$C021` (va `0x412270`) and `$C06E` are
  the exceptions: `$C06E`'s compare at va `0x411954` masks `$8FFFF`, which
  includes the read bit, so only writes match.
  * On a //e, a read of `$C029` would therefore latch whatever the floating
    bus carries, an RMW instruction for instance. POM2's model (write-only,
    `onVideoSoftSwitchWrite`) differs.
  * MEDIUM confidence: it rests on the packet type flag's meaning. Two
    handlers corroborate type bit 3 = read. `$C00C/$C00D` (va
    `0x4124b8`/`0x412498`) act only with bit 3 clear, and on a //e those are
    write-only switches. `$C01F` acts only with bit 3 set, and it is a
    status read. Settled by: `LDA $C029` on a //e with a VidHD
    while the floating bus shows video data.
* **NEWVIDEO bits 1-4 select extended modes.** At va `0x409250-0x409264`,
  if (NEWVIDEO >> 1 & 15) ∈ {1, 2, 3}, the mode becomes 12-14. These look
  like the card's extended text modes; the panel's Text Columns table at va
  `0x4129d0` lists 80×45, 120×67 and 240×135. Relevant to "NOT modelled:
  extended text modes".
* **The SHR capture depends on bit 6 or 7 when the byte is WRITTEN.** At va
  `0x411b7c-0x411ba8`, aux `$2000-$9FFF` writes are stored remapped
  (`((off & 1) << 14) | off >> 1`) only while the linear flag (bit 6 | bit 7)
  is set. Otherwise they are stored plain. Total Replay writes `$41` before
  `$C1`, consistent with this.
  * POM2 reads aux RAM as linear whatever the flag was at write time.
    DEV's "$C029 bit 6 ignored (SHR memory always linear)" is therefore not
    what the card does.
  * MEDIUM confidence: the renderer's side of that layout was not traced.
* **The pause test runs before everything.** At va `0x411960`, a paused
  card ignores memory writes, soft switches and the RESET packet. The DEV
  pause paragraph is right about bus accesses; add RESET.
* **The card syncs to the beam without a IIgs** in two ways. On a IIgs it
  sniffs `$C02E/$C02F` reads (va `0x41210c-0x412184`). On a //e it watches
  `$C070` access spacing of 16575 = 255 × 65 or 19825 = 305 × 65 cycles (va
  `0x411f0c-0x411f48`). Background for DISPLAY-016/017 only.

---

## 3. Claims searched but not improved, and what would settle them

| Claim | What I tried | Settled by |
|---|---|---|
| `VidHDPreferences.h:118` MIXED band crisp per Video Mode | Not traced in `DrawVideo` (large per-mode switch) | Trace `DrawVideo`'s mixed-band path per state+4 Video Mode, or photographs per mode (A) |
| `VidHDCard.h:127` colour change inside a line; `:129` MIXED band tinted | `$C022` updates fg/bg immediately in `Video_Simulate`; whether `DrawVideo` reads them per byte not traced | Trace the per-cycle draw records (va 0x411a30-0x411a5c) into `DrawVideo`; or a mid-line `$C022` capture |
| `VidHDCard.cpp:209-211` Wide Borders = No width; 192-line centring | Vertical scale found (row 10 above); horizontal: 32 px per bus cycle (1920/60) visible in `DrawVideo`'s `(h + 50) << 5` arithmetic (va 0x40abf8-0x40ac00) but the origin of h was not pinned | Trace the Wide Borders panel case in `Video_Report`; or an HDMI capture |
| `VidHDCard.cpp:353` grey of the SHR picture in HDTV B&W | `ColorModel_aacolorGray` (64 KB) exists; SHR palette path not traced | Trace the SCB-palette conversion (va 0x40a3d8 neighbourhood) for state+4 == 3 |
| `VidHDCard.cpp:50` / `VidHDCard.h:118` 5→8-bit widening | The firmware writes ARGB1555 into the framebuffer; the expansion is the Allwinner H5 DE2.0's. linux-sunxi's `Allwinner_DE2.0_Spec_V1.0.pdf` sits behind a bot wall (HTTP 521 to scrapling) | The DE2.0 spec's "UI channel" input-format section, or the sun8i mixer driver's comments |
| `VidHDCard.h:141` the card's memory copy under a pause | Firmware confirms writes are dropped while paused (va 0x411960) | Already [C]-backed; modelling it is DISPLAY-017 |
| DEV `$Cn05` reads `$38` vs `$2C` | The slot-ROM bytes live in the PSoC image `CreatorProgramBytes_dat` (va 0x426898, 48 KB), which I did not disassemble | Disassemble the PSoC 5 (Cortex-M3) program, or a PEEK on a card |
| `LeChatMauveCard.cpp:108` / `.h:92`, `:361` Eve and RVB Graph power-on latch COL140 | The Eve manual gives only «à l'allumage … ils sont tous débranchés» (the switches); the RVB Graph has no DHGR latch at all | An Eve owner; for the RVB Graph the latch is moot (no 80COL / AN3, plan § 3.6) |
| `LeChatMauveCard.cpp:416` RVB Graph DHGR on a //e | The patent decodes the video stream from TEXT and HR only (no 80COL, no AN3: «2 signaux indiquant le mode de visualisation (TEXT et HR)»). It would see a //e's 560-dot DHGR stream as hi-res at 14 MHz sampling, with no latch | Owner of an RVB Graph in a //e. The patent suggests "HGR decode of the DHGR stream", not COL140/BW560 — **a hint against POM2's choice**, [B]-inferred, LOW confidence |
| `LeChatMauveCard.h:237` RVB Graph in slot 3 | Patent: needs SYNC (pin 19) and COLOR REF (pin 35), slot 7 only | — (POM2's fallback is a choice, correctly marked) |
| `LeChatMauveCard.cpp:446/454/466/512/520`, `.h:166-167` Eve HR rows, latch at HR 000, SPEC1/2 5-dot rule | Eve manual re-read (OCR). No schematic online; fenarinarsa's blog restates SPEC1 = `11011` and SPEC2 = `00100` (the same prose source) | An Eve owner's captures; the Eve schematic (not public) |
| `LeChatMauveCard.h:33` //c adapter "a Féline without RAM" [E] | fenarinarsa ?p=1370 body: «Le Chat Mauve réussit à mettre toute la logique de la carte Féline dans cet adaptateur … Seule l'extension mémoire n'est pas incluse» (same author as #764, no new grade). AtariAge "Apple IIc (PAL) RGB adapter" thread (7 pages) is a DIY adapter, not the LCM; no A2M4020 manual found | The A2M4020F's manual or schematic; a teardown |

---

## 4. Documents worth keeping

* **Video-7, *64K RGB Interface Manual*** (© 1984, 56 pp., image-only scan).
  https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/video/Video-7%20RGB-SL7.pdf
  * Covers: power-on modes (§ 1.1.2); text-colour switches and inverse
    white (p. 3); AN3 power-up (§ 6.4 p. 34); F/B text and F/B HIRES
    (§§ 7.2-7.5); the four DHGR modes with Flg1/Flg2 (§ 7.6, pp. 37-40);
    Appendix A, the switch table (p. 41).
  * I read it by tesseract OCR; pp. 3, 40 and 41 were checked on the page
    images.
* **Apple, *Apple IIe Extended 80-Column Text/AppleColor Adaptor Card***
  (128 pp., Acrobat OCR layer).
  https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/video/Apple%20Extended%2080-Column%20AppleColor%20Card.pdf
  (alternate scan `Ext80ColumnAppleColorCard.pdf`).
  * Covers: text-colour switches (Fig. 2-1, PDF p. 26); "inverse always
    white" (PDF p. 21); the three DHGR mode sequences (ch. 6, PDF pp. 74-75).
  * It documents neither F/B nor the 160 mode, which is an absence, not a
    contradiction.
* **The same directory** also holds `lechatmauve_eve_manuel_ocr.pdf` and
  `lechatmauve_feline_manuel_ocr.pdf`. These are OCR'd copies of the Eve and
  Féline manuals, easier to grep than POM2's scans. They also hold the
  Taxan, Checkmate MultiRam RGB, DIGICARD and AE RGB manuals, which are
  other RGB cards.
* **VidHD firmware 1.15** (`VidHD-1.15-20190215.img.zip`, sha256
  `fe86843a…7b342`). https://www.callapple.org/docs/vidhd/VidHD-1.15-20190215.img.zip
  * It is the latest firmware: the callapple.org VidHD page lists only 1.15
    (Feb 2019) and Manual 1.2 (Mar 2023).
  * How to get at the program: FAT partition at LBA 2128 → `Image` (arm64
    kernel) → gzip initramfs at file offset 10291444 → cpio →
    `usr/bin/vidhd` (ELF aarch64, dynamic symbols intact).
  * The `$C0xx` jump table is at va `0x4133bc`, with targets at
    `0x411ecc + 4·entry` (the full decoding is in § 1 above).
  * The card has a **PSoC 5 bus sniffer** whose program is embedded as
    `CreatorProgramBytes_dat` (va 0x426898, 48 KB). That program is where
    the slot-ROM bytes, the packet format and RESET detection live. It is the
    next thing to read.
* **FR 2 509 560 A1.** https://patents.google.com/patent/FR2509560A1/fr — the
  text-mode and power-on paragraphs quoted above. POM2 already cites it.
* **fenarinarsa, *Le Chat Mauve sur Apple II***.
  https://www.fenarinarsa.com/?p=1370 — the dated update notes (20/02/2020,
  12/08/2020, 05/06/2022), including the Eve DGR correction.

All downloads are under
`(local download folder) rgbcards/`.
They include `video7_ocr.txt`, `video7_png/` (page images), `vidhd/vidhd.dis`
(the full disassembly) and `vidhd/vsim.dis` (`Video_Simulate` alone).
