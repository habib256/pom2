# rgbcards — applied (2026-12-10)

All firmware readings below were re-verified in
`research/downloads/rgbcards/vidhd/vidhd.dis` and on the binary itself
(`rootfs/usr/bin/vidhd`, sha256 94c25a8744d0…c26dbd, read with `python3 -I`).
The $C0xx jump table holds halfword entries: $1F → 0x41228c, $21 → 0x412268,
$22 → 0x412230, $29 → 0x4121ec, $2B → 0x4121bc, $34 → 0x4120d4, $68 → 0x411f58.
The Video-7 passages were re-read in the OCR text, `video7_png/p-NN.txt`, where
printed page n is p-(n+10). The Eve passages were re-read in `eveocr/a.pdf.txt`.
FR 2 509 560 A1 was re-fetched from patents.google.com for the two quotations.

## Behaviour changes

1. **VidHD Show Scan-lines** (`src/VidHDPreferences.h:118` `scanLineGapPercent`,
   new `:129` `scanLineGap`; `src/VidHDCard.cpp:368`).
   - Light 50 → **75 %**, Medium 25 → **50 %**; Dark 0 % and No 100 % unchanged.
   - The gap row is now computed as the firmware computes it: c − ((c >> s) & m)
     per component.
   - Source [C], firmware 1.15:
     - the name table at va 0x4129f8 is ordered No, Light, Medium, Dark;
     - `Video_Report` at va 0x4099a0-0x4099dc indexes the shift table
       (file 0x164a8: 0,2,1,0) and the mask table (file 0x164b0: 0, $1CE7…,
       $3DEF…, $FFFF…) with that same index;
     - `DrawVideo` at va 0x40ac40-0x40ac58 does `lsr; and; sub`, stores the
       whole pixel on four rows (0x40ac60 loop) and the gap on the fifth
       (0x40ac8c).
   - **Saved preferences keep their meaning.** `vidhd_scanlines` stores the
     *key* (`light|medium|dark|no`), not an index, so a saved "light" is still
     Light. The enum order and the panel order (the manual's printed order) are
     unchanged.
   - [F] kept: POM2 subtracts on 8-bit components, the card on 5-bit ones, so
     the floor rounds at a different place (at most one 5-bit step).
   - Pinned by `vidhd_preferences` (percentages, `scanLineGap` on 0xFFFF8040,
     key round-trip) and `vidhd_card` §§ 1 and 13 (gap rows 0xC0 / 0x80 / 0 /
     whole).

2. **VidHD $C021 bit 7 is the "Monochrome: Hi-Res and DHGR" flag, not grey**
   (`src/VidHDPreferences.h:168` `drawsGrey(VideoMode)`, new `:194`
   `monochromeFlag`; `src/VidHDCard.cpp:233` `appleModeRules`; `VidHDCard.h`
   `grey()`).
   - Grey now comes from Video Mode HDTV Black & White only. This applies to
     the text and border tables and to the SHR luminance.
   - $C021 bit 7 → monoHiRes + monoDouble. In the IIGS Video Mode it also means
     no lo-res colour table.
   - Re-verified [C]:
     - the $C021 case (va 0x412268) skips type-bit-3 packets (reads), then
       stores bit 7 at state+0x20164;
     - the panel writes the same field: index 1 sets 0x164 and 0x178
       (va 0x409a14), index 2 sets only 0x178 (va 0x409d30), "No" clears both
       (va 0x409c30); the name table at va 0x412a18 reads No / Hi-Res and DHGR /
       Double Hi-Res (DHGR);
     - the mode select (va 0x4092e4-0x40931c) makes HGR 5+flag and DHGR
       7+flag (NEWVIDEO bit 5 forces 8). SHR, mode 9, never reads the flag;
     - grey tables are used only when Video Mode == 3 (the $C022 case at
       va 0x412248 → 0x412634, the $C034 case at 0x4120e0 → 0x412618);
     - the lo-res painter leaves the GS table when the flag is set
       (va 0x40c800 → 0x40d598).
   - Pinned by:
     - `vidhd_preferences`: `drawsGrey` is HDTV B&W only; `monochromeFlag`;
     - `vidhd_card` § 7: after $C021=$80 the text stays in colour; rules
       give mono HGR and DHGR, no grey, and no IIGS lo-res palette; after
       $C021=$00 they are back; HDTV B&W gives grey text.
   - Simplification noted in the comment: POM2 ORs the register with the
     panel preference. On the card they share one field, so a program writing
     $C021=0 also clears the panel's choice.

Results:
- ctest `vidhd_card`, `vidhd_preferences`: pass.
- Chat Mauve tests: see "Tests" below.

## Citation / comment changes (≈ 30 sites)

### VidHD

- `VidHDPreferences.h` scanLineGapPercent: F → C (above).
- `drawsGrey`: F/D → C.
- `monochromeFlag`: new C. One [F] kept: whether modes 6 and 8 paint white or
  the text colour.
- `VidHDCard.h` firmware source paragraph: sha256, the provenance, the
  **va vs file offset convention**, and the jump table.
- `VidHDCard.h` colours:
  - "file offsets 0x409844/0x409b18/0x409a50" → **va** (labelled as
    corrected);
  - the path of a guest's $C022 write: F → C (va 0x412230/0x412634; $C034 at
    0x4120d4);
  - the 5→8-bit widening: F refined. It is the Allwinner DE2.0's job (the
    framebuffer is ARGB1555); settled by the DE2.0 spec.
- `VidHDCard.h` pause:
  - "file offsets 0x411954/0x411d1c/0x411960/0x41132c" → **va**;
  - added that a paused card ignores RESET too ([C] va 0x411960).
- `VidHDCard.h` `shrEnabled`, the $81 case: F → C (va 0x4121ec; mode select at
  0x409268; the extended text modes take precedence).
- `VidHDCard.h` `onReset`: now carries both readings. Behaviour unchanged (see
  the owner items below).
  - [D] AppleWin;
  - [C] the firmware's reset routine (va 0x40a370-0x40a47c, what it clears
    and keeps);
  - **[B] new corroboration**: the VidHD Manual 1.2 Firmware History, 1.15
    item 4: "Fixed a bug which caused Ctrl-Reset on PAL machines to
    incorrectly switch VidHD to 60 Hz mode";
  - [F] kept: that the type-0 packet is /RESET.
- `VidHDCard.h` NOT-modelled paragraph:
  - $C068 bits [C] (bit 6 PAGE2, bit 5 RAMRD, bit 4 RAMWRT);
  - $C02B bits [C] (bit 4 = 312/262 lines, bits 7-5 = font);
  - NEWVIDEO bits 1-4 = the extended text modes;
  - two firmware readings that POM2 does not follow, each graded with how to
    settle it: reads latching $C022/29/2B/34/35/68, and the SHR remap that
    depends on bit 6|7 at write time.
- `VidHDCard.cpp`:
  - colour tables: va added next to the .data file offsets (those were
    correct);
  - argb1555 widening: F refined;
  - `iigsLoResPalette`: F → C (va 0x40c7f0-0x40c868);
  - the SHR grey comment rewritten: $C021 no longer greys, and the SHR grey
    path stays [F].

### Le Chat Mauve / Video-7 (all from the Video-7 *64K RGB Interface Manual*, 1984, OCR)

- `LeChatMauveCard.cpp` `armPowerOnLatch`: added [B] manual § 7.6.1 p. 37
  ("default double HIRES video mode upon power-up") and § 1.1.2 p. 2 ("modes
  1 through 8", where mode 8 = 560 B&W). AppleWin/MAME's colour power-up is
  marked wrong for this card ("do not align").
- `LeChatMauveCard.cpp` `onPowerCycle`, AN3 powers up high: D → B (Video-7
  § 6.4 p. 34; Eve manual ch. VII "AN3 est branché à l'allumage").
  `.h` an3Prev comment: D → B.
- `.cpp` `dhgrModeFor` Video7: D → B (App. A p. 41, F2F1 table; POM2's latch is
  the bit-inverse). Added a warning not to follow § 7.6.4's mix sequence, which
  is an error in the manual; App. A, Apple's AppleColor manual ch. 6 and the
  patent all agree.
- `.cpp` Video7 F/B HGR: D → B (§ 7.5 p. 36, App. A row 11).
- `.cpp` Video7 F/B text: D → B (§ 7.2 p. 35, App. A row 7).
- DIP colours: names D → B (p. 3, Apple Fig. 2-1); the indices stay [D] AppleWin.
- `.cpp` Eve read-decode: F refined (p. 117 quotations). Still [F].
- `.cpp` Eve CPREG kept on Ctrl-Reset: E refined (p. 119 quotation).
- `.cpp` Eve TXT16+TXTGREEN: E refined (reasoned from the p. 119 "monochrome
  blanche").
- `.h` Video7 variant header: D → B.
- `.h` nibble order: D → B.
- `.h` DIP setter: names B.
- `.h` inverse kept white: B second-hand (PR #837) → B direct (p. 3, § 7.1);
  flashing stays [D].
- RVB Graph "tints every character": F → B (FR 2 509 560 A1 text-mode
  paragraph, re-fetched).
- `.h` `onPowerCycle`, RVB Graph power-on colours: F → B for the displayed
  colours (patent: "informations couleur prédéfinies à l'allumage"). The
  register contents stay [F].
- `.h` Eve variant: added the double lo-res note ([E] fenarinarsa
  2022-06-05, POM2 renders it [F]). Comment only.
- `LeChatMauve_ImGui.cpp` bit-7 polarity baseline: D → B (§ 7.6.4 p. 40).
- `Apple2Display_ChatMauve.cpp` F/B nibble order: D → B. Inverse white: "SL7
  manual via PR #837" → B direct.
- `tests/le_chat_mauve_smoke_test.cpp` Video-7 power-up comment: added the
  manual.

### Docs

- **DEV.md § VidHD:**
  - the sources paragraph (va convention, sha256);
  - register-table rows $C021 (rewritten), $C029 bit 7 / bit 6, $C02B and $C068;
  - the RESET paragraph (both readings);
  - the $81 paragraph ([C], no longer [F]);
  - Colours (va, the $C022 path, widening);
  - the pause (va, RESET);
  - preference rows: IIGS, Hi-Res and DHGR, Show Scan-lines (75/50/0/100).
- **DEV.md § Le Chat Mauve:** the Video-7 power-up now cites the manual.
- **docs/chatmauve_plan.md:**
  - § 3.1.1 rewritten on the manual read directly (power-up, inverse,
    F/B, App. A, the § 7.6.4 warning);
  - § 3.3's "[B via D]" is now [B] direct;
  - Eve double lo-res: the [E] fenarinarsa note added in the § 1 table,
    the Eve section and the open-questions table.

## Not changed, and why

### Needs the owner's decision

- **VidHD RESET** (C3): POM2 still clears only NEWVIDEO.
  - The firmware's reset routine also restores white on black, clears the
    border, clears $C02B's language, loses a panel phosphor, and is ignored
    while the card is paused.
  - The manual's 1.15 note now confirms that the card acts on Ctrl-Reset.
    This raises the report's MEDIUM somewhat.
  - The proposed change, in `VidHDCard.h` `onReset`: if `!paused()`, set
    `newVideo_ = 0`, `langSel_ &= ~0xE8` (language bits and bit 3; keep bit 4,
    50/60 Hz), `screenColor_ = 0xF0`, `panelText_ = kNoPanelText`,
    `borderColor_ = 0`, then `restartBeamRecord()`. Extend `vidhd_card` to
    match.
  - Left for the owner per the coordinator's instruction. Settled by a
    Ctrl-Reset on a card after POKE 49186,214.
- **Panel ↔ $C021 shared field:** on the card, a program writing $C021 = 0
  undoes the panel's "Hi-Res and DHGR", and a write of $C029 with bit 5 clear
  undoes "DHGR". POM2 ORs them, because the preferences are host-persisted by
  the 2026-12-05 decision. The owner may want register writes to override the
  preference for the session.

### Needs a real-hardware measurement or a deeper trace

- Whether VidHD mono HGR/DHGR (modes 6 and 8) paints white or the text colour.
- What va 0x40d598 paints.
- The SHR grey in HDTV B&W (`ColorModel_aacolorGray` path).
- The MIXED band per Video Mode.
- Colour changes inside a line.
- Wide Borders = No; 192-line centring.
- Whether the scan-line gap also applies to the Apple's own modes. The
  subtraction recurs at 8+ sites in `DrawVideo`, so it probably does; POM2
  applies it to SHR only.
- The $Cn05 byte (in the PSoC program, not read).
- The 5→8-bit widening (Allwinner DE2.0 spec, bot-walled).

### Confidence too low (comment only)

- VidHD reads latching $C022/$C029/$C02B/$C034/$C035/$C068 (MEDIUM; this rests
  on type bit 3 = read).
- The SHR aux remap depending on NEWVIDEO bit 6|7 at write time (MEDIUM; the
  renderer side was not traced). DEV's "$C029 bit 6 ignored" row now carries
  it.
- Eve double lo-res unsupported ([E], no measurement).
- RVB Graph in a //e decoding DHGR as HGR (LOW, patent-inferred). Not touched.

### Video-7 power-up

No change was needed: POM2 already powers the Video-7 up in 560 mono. The test
`le_chat_mauve_smoke` pins it (`v7.fifoBits() == 0b00` after onPowerCycle), as
does `chatmauve_latch_split`. The manual passage (§ 7.6.1, plus § 1.1.2) is
unambiguous and now cited. AppleWin and MAME are flagged as wrong for this card.

### Outside my files

- `src/VidHD_ImGui.cpp` (the panel) lists the Scan-lines choices in the manual's
  order. That is fine and no change is needed. If the owner wants the
  firmware's cycle order (No, Light, Medium, Dark), reorder `kScanLineLabels`,
  `kScanLineKeys` and the enum together. That is safe, since only keys are
  stored.
- Nothing else.

## Tests and guards

- ctest `vidhd_card`, `vidhd_preferences`: pass (after updating the § 1
  Light-gap expectation 0x7F → 0xC0).
- ctest `le_chat_mauve_smoke`, `chatmauve_latch_split`, `chatmauve_dot_rules`,
  `video7_parity_smoke`, `chatmauve_feline_screens`: all pass (7/7 with the two VidHD tests, rebuilt after every edit)
- `tools/check_file_sizes.sh`: none of my files is over budget. Its FAILs
  (DiskImage.cpp, ImageWriter.cpp, Memory.cpp, Scc8530Device.cpp, TMS9918.cpp,
  W5100Device.cpp) are other domains' files.
- `tools/check_includes.sh`: clean.
- `tools/check_doc_refs.sh`: passed (0 errors).
- Headers changed: `VidHDPreferences.h` and `VidHDCard.h`, included by the VidHD
  card, the panel, SlotCardFactory and the tests. `drawsGrey`'s signature
  changed (one argument). Its only callers are `VidHDCard.h` and
  `vidhd_preferences_test.cpp`.
