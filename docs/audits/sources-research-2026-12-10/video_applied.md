# Video domain — applied (2026-12-10)

## Behaviour changes

1. **UltraTerm ninth dot** — `src/VidexUltratermCard.cpp` `paintPicture` (the per-cell dot loop,
   ~line 165): the ninth dot of a cell is now BLANK, except for codes $00-$1F (VRAM bit 7 ignored),
   which repeat bit 0; the cursor cell stays all lit (9 dots). Before: bit 0 repeated for every glyph
   (MAME).
   - Source: [B] Videx UltraTerm Installation and Operation Manual, App. Y § Y.5 (PDF p. 148): "The
     ninth dot is normally off, resulting in a space between characters. Sections of U27 and U28
     and U34 are used to select certain characters (the line drawing and graphics characters) which
     will have the eighth dot duplicated into the ninth dot position." Re-read by me in the text
     layer (asimov3/out.txt:6089-6095); the research pass checked the page image. Which codes:
     [B] same manual App. B § B.2 ("sixteen block graphics characters and sixteen line-drawing
     characters") + ch. 8 (Ctrl-Z @.._ displays them = $00-$1F), OCR; [D] izapple2
     cardVidexUltraterm.go:331-336 @ 9d8aafa596bb (`char&0x7f < 0x20`), fetched and read. The exact
     decode of U27/U28/U34 stays [F] (schematic page blank in the scan). Also checked on the real
     char ROMs (roms/videx_ultraterm_chs_7859.bin): $00-$1F are the block/line glyphs with full-width
     rows; 'A' ($41, rows like $63) has bit 0 lit, so MAME's rule joined ordinary letters.
   - Test: `tests/videx_ultraterm_test.cpp` new `testNinthDot()` ('A' ninth off; $11 and $91
     repeated; $12 repeats a dark dot; steady cursor = 9 lit dots). ctest `videx_ultraterm`: Passed
     (firmware part ran — ROMs present).
   - Not a French Touch path (UltraTerm is a ][ / ][+ 80-column card; no corpus title uses it).

No other behaviour changed.

## Citation / comment changes (16 places)

| file:line (approx.) | was | now |
|---|---|---|
| `src/VidexUltratermCard.h:59-80` ninth dot | D (MAME) | **B** (manual App. Y § Y.5) + D izapple2 pinned + F for the exact code set; cursor ninth dot F |
| `src/VidexUltratermCard.h:36-47` $C0n0-$C0nF decode | F | **B partial** (manual ch. 8 I/O table, § Y.1 "two low-order address bits", § Y.4 block latched on READ) + F mirror / write-latch |
| `src/Apple2Display.cpp:1135-1158` green phosphor | E ("P31 CIE 0.280/0.595") | **B** for what P31 is (Monitor II manual A.5; Apple Monochrome Monitors 1988; Phosphor Technology table x 0.287 y 0.521 — re-fetched and read; Tektronix 070-1011-03 Table 3-1, 32 ms to 0.1 % — read) and an explicit statement that POM2's #33FF33 / 0.85 is a LOOK (computed x 0.301 y 0.578; 42.5 frames to 0.1 %). Amber stays **E**. Look unchanged (owner's call). |
| `src/Apple2Display.h:75-80` mono variants | E | points at the graded block; "Green is a green look ... NOT P31's" |
| `src/TMS9918.cpp:~1714-1733` border collisions | B (half-quoted) / D openMSX @ dc7fbd29 / F | both readings in full: **B** TI Data Manual § 2.3.2 p. 2-11 (both sentences, re-read in text layer) vs **D** openMSX SpriteChecker.cc:193-197 @ 998806a748dc (fetched, lines verified); F kept with its settling test. Behaviour unchanged. |
| `src/TMS9918.cpp` 5th-sprite number with 5S = 0 | D | D + **B** bound (§ 2.3.3 "valid whenever the 5S flag is 1") |
| `src/TMS9918.cpp:225-229` R1 bit 7 4K/16K | B/D | B/D refined: TI Table 3-1 gives pin wiring only |
| `src/TMS9918.cpp` blanked-display status $1F | ungraded "silicon doesn't" | **D** meisei vdp.c:437,512 (wording fixed: it is meisei's claim) |
| `src/VidexVideotermCard.h:44-70` soft video switch | D izapple2 | **B** Videoterm manual § 6 p. 6-6 (+ leaflet) and a **DO NOT SWAP** paragraph on the manual's $C058/$C059 typo (verified against the manual's own listing: `C82A STA $C059`, `C995 STA $C058`, and step "C058") |
| `src/VidexVideotermCard.h:41` Videoterm ninth dot | MAME implied | explicitly D, manual silent ("7 by 9 ... actually 9 by 9", verified), UltraTerm rule not carried over |
| `src/VidexVideotermCard.cpp:103` write moves the bank | D | D + B (manual PEEK text, verified) + F |
| `src/PalColourEncoder.h:130` //c PAL | E | A + B + E (as above) |
| `src/PalColourEncoder.h:166` kTtlSwingVolts | F | **B** TI SDLS068A p. 5 (page image, research pass — I could not re-read it: no text layer) + F at 1-2 mA |
| `src/PalColourEncoder.cpp:43` V_CE(sat) | F | **B** ST 2N3906 sheet (re-read: ≤ 0.25 V at 10 mA) + F exact value |
| `src/Apple2Display_LoRes7M.cpp:47` //c 7M LORES | F | F refined with **B** IIc Tech Ref Table 11-9 p. 245 (TMG inputs, no AN3; verified in OCR) |

Docs: DEV.md § Videx UltraTerm (ninth dot), § Videx Videoterm (ninth dot = MAME/manual silent; the
$C058/$C059 typo), Display list (MonoGreen is a look, not P31), § PAL colour encoder (//c PAL: A + B).
docs/graphics_modes_comparison.md § 7 MonoGreen (the unsourced CIE removed, P31's real values, the
look stated).

## Not changed, and why

**Owner's decision**
- Green phosphor tint #33FF33 and decay 0.85 vs P31 (~#3DFF6F, ~0.03/frame): comments now honest;
  the look is the owner's call (as instructed).
- TMS9918 border collisions: both readings commented; no behaviour change (as instructed).

**Needs a real-hardware measurement**
- UltraTerm: exact code set U27/U28/U34 decode (schematic or a card photo); $C0n4-$C0nF mirror and
  whether a write latches the 512-byte block (Videx1/2 PAL equations or a card). Videoterm: same
  write-latch question.
- TMS9918 border collision (a pair overlapping only in the border).
- LS175 VOH at 1-2 mA, Q9 V_CE(sat) (scope on a PAL //e).

**Confidence too low / not re-readable by me**
- LS175 figures: from a page image the research pass read; no text layer here to re-check. Cited
  with that caveat.

**Outside my files (for the coordinator)**
- `src/CrtPanelPolicy.h:175` label "Monochrome — Green (P31)", DEV.md:2323 / docs/session-format.md:652
  "Green P31 (16)" — UI labels naming the phosphor; accurate as the monitor's name, but the picture
  painted is not P31's. Proposed: leave the label (it names the monitor type), or "Green (P31 look)".
- `docs/measurement_disk_plan.md:51` lists "P31 phosphor colour" as something to measure: P31's
  chromaticity is now [B] (Phosphor Technology), so it is no longer a measurement need; only the
  owner's look question remains.

## Tests run
- `videx_ultraterm` — Passed (after the behaviour change; includes the firmware part).
- `pal_colour_encoder`, `videx_videoterm_render`, `ezcolor_card`, `display_persistence_smoke` —
  Passed (comment-only changes in their sources).
- Re-run after the TMS9918.cpp comment compaction: `ezcolor_card` and `videx_ultraterm` rebuilt,
  both Passed; check_doc_refs and check_includes clean again.

## Guards
- `tools/check_file_sizes.sh`: none of my files over budget (TMS9918.cpp brought back to 2056 =
  its ceiling by compacting comments; failures listed are other agents' files: DiskImage.cpp,
  ImageWriter.cpp, M6502.cpp, Memory.cpp, Scc8530Device.cpp).
- `tools/check_includes.sh`: clean. `tools/check_doc_refs.sh`: passed (0 errors).

PalColourEncoder.h, VidexVideotermCard.h, VidexUltratermCard.h — they trigger rebuilds but change no code.
