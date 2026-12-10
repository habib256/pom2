# Video generation and display — sources found to raise F / E / D claims

Research of 2026-12-10, video domain (input: `research/video.txt`, 72 F/E + 73 D claims).
Everything below was read by me in the downloaded document (text layer or page image) unless
it is marked "inferred". Downloads are under
`(local download folder) video/`.
OCR is flagged where a quote comes from an OCR text layer.

Summary: 12 claims improved (5 raised in grade, 7 refined or contradicted with a better source),
4 contradictions or conflicts worth a code decision, 1 self-contradicting primary document.

---

## 1. Contradictions and conflicts (read first)

### C1. Green monochrome phosphor: neither the tint nor the afterglow is P31 — `src/Apple2Display.cpp:1137`, `src/Apple2Display.h:77` [E]

What the code does: `kPhosphorGreen = {0x33, 0xFF, 0x33, 0.85f}` with the comment
"P31 (CIE x=0.280, y=0.595)"; 0.85 is a per-frame multiplier on the history buffer.

What the sources say:
- The monitor IS P31. [B] *Apple Monitor II User's Manual* (Apple, 1982), Specifications § A
  "Cathode Ray Tube (12GBY) ... 5. Phosphor: P31 (green)", video bandwidth 18 MHz (text layer,
  clean). [B] *Apple II Monochrome Monitors* data sheet (Apple, Sept. 1988): Monochrome Monitor
  IIe "Green phosphor (EIA Type P31)", -3 dB at 10 MHz; the //c/IIGS Monochrome Monitor is
  "White phosphor (EIA Type P4)", -3 dB at 12 MHz.
  P31-GH ZnS:Cu, grades GL29/N-C1 and GL29/F-C1: **CIE x = 0.287, y = 0.521**
  (https://www.phosphor-technology.com/crt-phosphors/). POM2's comment (0.280, 0.595) is not
  this point, and it lies OUTSIDE the sRGB gamut (it needs a negative red, computed). The tint
  actually painted, sRGB #33FF33, is x = 0.301, y = 0.578 (computed). P31 at (0.287, 0.521)
  is inside sRGB: normalised to full green it is about **#3DFF6F** (computed, sRGB D65 matrix,
  exact transfer curve).
- P31's persistence: [B] Tektronix C-50 Series Camera manual (070-1011-03), Table 3-1
  "Common phosphor summary": P31 peak 530 nm, **decay to 0.1 % of initial value: 32 ms**,
  yellow-green; EIA class "medium short" (Jankowiak's compilation, secondary). POM2's 0.85 per
  frame reaches 0.1 % after ln(0.001)/ln(0.85) = 42.5 frames, about 0.7 s at 60 Hz: twenty
  times P31's. A P31 decay is about 0.03 per 60 Hz frame (0.001^(16.7/32)), i.e. nearly none.
- Certainty: high on the numbers. Whether the long afterglow is a deliberate look rather than a
  model of P31 is the owner's call; the comment as written claims P31.
- Ready-to-paste:
  ```
  // [B] Apple Monitor II User's Manual (Apple, 1982), Specifications A.5: "Phosphor: P31 (green)".
  // [B] Phosphor Technology Ltd, CRT phosphor table: P31-GH (ZnS:Cu) CIE x 0.287, y 0.521 — ~#3DFF6F in sRGB.
  // [B] Tektronix C-50 camera manual 070-1011-03, Table 3-1: P31 decays to 0.1 % in 32 ms (peak 530 nm).
  ```
- The amber: the Monitor II manual's features list says "Choice of amber or green display"
  but the spec block names only P31; no amber phosphor type found (P3 per the EIA list is
  "medium", ~13 ms; a long-persistence amber would be P134 — no Apple document found naming it).

### C2. UltraTerm ninth dot: the manual says it is BLANK except for line-drawing characters — `src/VidexUltratermCard.h:59-61` (MAME rule kept, "no manual page to settle it")

What the code does: every glyph gets bits 7..0 then bit 0 again as the 9th dot (MAME).

What the source says: [B] *Videx UltraTerm Installation and Operation Manual*, Appendix Y
§ Y.5 "Character generation" (PDF p. 148, page image checked): "The eight output bits of the
character generator EPROM make up the first 8 dots of a 9-cell wide matrix for the displayed
character. **The ninth dot is normally off, resulting in a space between characters.** Sections
of U27 and U28 and U34 are used to select certain characters (the line drawing and graphics
characters) which will have the eighth dot duplicated into the ninth dot position."

So izapple2's rule (repeat only for the line-drawing set, codes below $20) is the one the manual
describes; MAME's is not. Which codes U27/U28/U34 select is not in the text (the schematic,
Appendix S, is a blank page in this scan — the fold-out was not scanned). Certainty: high
on the rule, medium on "codes below $20".

```
// [B] Videx UltraTerm manual, App. Y § Y.5 (p. Y.3): "The ninth dot is normally off ...
//     certain characters (the line drawing and graphics characters) ... have the eighth dot
//     duplicated into the ninth dot position." [D] MAME repeats it for every glyph.
```
The Videoterm manual says only "7 by 9 ... (the full matrix is actually 9 by 9)" — nothing on
the ninth dot; the Videoterm rule stays [D].

### C3. TMS9918A sprite collision in the border — `src/TMS9918.cpp:1712-1725` [F] / [D] openMSX

What the code does: collision is checked on the 256 visible pixels only (openMSX, meisei).

What the source says: [B] TI *TMS9918A/TMS9928A/TMS9929A Video Display Processors Data
Manual* (Nov. 1982) § 2.3.2 p. 2-11 (text layer, clean): "Coincidence occurs if any two sprites
on the screen have one overlapping pixel. Transparent colored sprites, **as well as those that
are partially or completely off the screen, are also considered** ... **The VDP checks each
pixel position for coincidence during the generation of the pixel regardless of where it is
located on the screen.**" POM2 quotes only the first half.

Read literally, this argues FOR border collisions, against POM2. Against the literal reading:
"completely off the screen" cannot be literally true for a sprite below line 191 (the chip only
evaluates sprites line by line), so the sentence is loose. openMSX's own comment
(SpriteChecker.cc @ 998806a7, lines 193-197) gives no measurement or test for its rule, only a
statement. Nouspikel's TI-99/4A page says nothing about borders. An AtariAge thread (nanochess)
reports a ColecoVision test where "the collision bit was not affected by offscreen sprites"
— offscreen vertically, not side border; not decisive.
Both readings stand; settled by the test POM2 already names (a pair overlapping only in the
left or right border, on a real TMS9918A).

```
// [B] TI TMS9918A Data Manual (Nov 1982) § 2.3.2 p. 2-11: off-screen sprites "are also
//     considered"; "checks each pixel position ... regardless of where it is located on the
//     screen" — read literally, border pixels collide. [D] openMSX SpriteChecker.cc @ 998806a7
//     :193-197: in-screen pixels only, with no test cited. Conflict kept; [F] settled by a
//     pair overlapping only in the border on a real chip.
```

### C5 (a document against itself, not against POM2). Videx Soft Video Switch: $C058/$C059 swapped in the manual's prose

[B] *Videx Videoterm Installation and Operation Manual*, § 6 "Soft Video Switch Theory of
Operation" (p. 6-6; same text in the separate *The Soft Video Switch* leaflet, page image
checked): "To turn annunciator zero on, a memory reference to $C058 (-16296) must be made. To
turn it off, $C059 (-16295)." This contradicts (a) Apple's map (AN0 off = $C058, on = $C059),
(b) the same paragraph ("set to off by Autostart on power up and reset" — Autostart reads $C058)
and the installation step 9 ("type C058" to see the 40-column screen), and (c) the firmware
listing in the same manual (`C82A: 8D 59 C0 SETEXIT STA $C059`, `C995 STA $C058` on the way
out). POM2 follows the firmware and Apple: right. Worth a comment so nobody "fixes" it.

### C6 (possible). Videoterm/UltraTerm 512-byte block select: reads, or every access?

POM2 (`VidexVideotermCard.cpp:97,108`; UltraTerm header line 30-31 "EVERY access also selects
the 512-byte VRAM block") selects the block on reads AND writes. [B] UltraTerm manual § Y.4
(PDF p. 148, page image): "The upper two bits are latched from Apple addresses A3 and A2 when
the slot-dependent I/O locations are **read**." [B] Videoterm manual pp. 4-16 and 5-12: the
page is set by a "PEEK" of $C0B0/$C0B4/$C0B8/$C0BC — "It is important that a 'PEEK' access be
utilized". Neither manual says a write does NOT latch; the firmware only uses reads, so no known
software tells the two apart. Certainty low-medium; settled by the schematic (missing from both
scans) or a write-then-read test on a card.

---

## 2. Table — claims improved

| # | file:line | was | now | source | says | effect | citation line |
|---|---|---|---|---|---|---|---|
| 8 | `VidexUltratermCard.h:59` (ninth dot) | D (MAME) | **B** | UltraTerm manual App. Y § Y.5 | see C2 | CONTRADICTS MAME's rule; supports izapple2's | see C2 |
| 9 | `VidexUltratermCard.h:36` ($C0n0-$C0nF decode "unknown") | F | **B (partial)** | UltraTerm manual ch. 8 pp. 8-9/8-10 (PDF p. 72-73, OCR) and App. Y § Y.1 (PDF p. 146) | I/O table: read $C0B0/$C0B4/$C0B8/$C0BC = select character-RAM page 0-3 (512-byte mode); write $C0B0 = CRTC register select ("Select UltraTerm video" also printed there), $C0B1 = CRTC data, $C0B2 = Mode Control Port, $C0B3 = Video Attribute Register; every other cell "No Effect", defined as "no predictable effect ... it may have unpredictable effects!". § Y.1: "The CRTC and the video refresh memory are selected by strobe outputs from Videx1 and Videx2 ... **The device selected is determined by the two low-order address bits from the Apple.**" | REFINES: the strobe decode uses A0-A1 (which leans toward izapple2's mirroring, against MAME's exact decode), but the table leaves $C0B4-$C0BF writes undefined, so POM2's choice to keep `STA $C0n6` off the MCP is not excluded. The PAL equations (Videx1/2, ULT-VXP-003/004) settle it; not published | `// [B] Videx UltraTerm manual pp. 8-9/8-10: $C0B0-$C0B3 W = CRTC addr, CRTC data, MCP, attributes; R $C0B0/4/8/C = block 0-3; others "No Effect" (undefined). § Y.1: device chosen by A0-A1 (PALs Videx1/2). [F] the mirror itself.` |
| 10 | `VidexVideotermCard.h:52` (`ownsScreen` = TEXT + AN0, [D] izapple2) | D | **B** | *Videx Videoterm Installation and Operation Manual*, § 6 "Soft Video Switch Theory of Operation" p. 6-6; same text in Videx *The Soft Video Switch* leaflet p. 2 (page image) | "The Soft Video Switch is controlled by two conditions: the state of annunciator zero and the color killer signal. If the color killer is off, the Apple ][ is in its color graphics mode and the Soft Video Switch will always display 40 columns ... If the color killer is on, the Soft Video Switch follows the state of annunciator zero (set to off by Autostart on power up and reset) ... If the annunciator is on, 80 columns is displayed. The firmware on the Videoterm sets annunciator zero on as EACH character is output." | CONFIRMS the rule. Note the switch looks at the COLOR KILLER line (= TEXT on Rev 1+), so on a Revision 0 ][ (no killer) it would never show 80 columns — an edge POM2 can ignore. See C5 for the $C058/$C059 typo | `// [B] Videx Videoterm manual § 6 p. 6-6 (Soft Video Switch theory): 80 columns when the color killer is on (TEXT) and AN0 is on; 40 otherwise; AN0 off at Autostart reset. Its "$C058 turns it on" is a typo: the firmware's SETEXIT is STA $C059.` |
| 11 | `PalColourEncoder.h:166` (kTtlSwingVolts = 3.0, "VOH ~3.3 V sourcing 1-2 mA, VOL ~0.3 V") | F | **B (refined)** | TI *SN54LS174/175, SN74LS174/175* data sheet SDLS068A (Dec 1972, rev. Oct 2001) p. 5 (page image) | SN74LS175: VOH min 2.7 V, **typ 3.5 V** at IOH = -400 µA; VOL typ 0.25 V / max 0.4 V at IOL = 4 mA (0.35/0.5 V at 8 mA); recommended IOH max -400 µA | REFINES: typical light-load swing is 3.25 V; at the 1-2 mA the comment assumes, the output runs past the recommended IOH, where VOH drops (no curve in the sheet). 3.0 V sits inside the band | `// [B] TI SN74LS175 data sheet SDLS068A p. 5: VOH typ 3.5 V (min 2.7) at -0.4 mA, VOL typ 0.25 V at 4 mA. [F] VOH at the 1-2 mA these loads draw (beyond the rated -0.4 mA).` |
| 13 | `TMS9918.cpp:1717-1721` (5th-sprite number when 5S = 0: "last sprite walked") | D | D (no raise; B bounds it) | TI Data Manual § 2.3.3 p. 2-11; Nouspikel, *TI-99/4A Tech Pages — Video Display Processor* (unige.ch, via scrapling) | Manual: the number "is valid whenever the 5S flag is 1" — silent otherwise. Nouspikel: "only meaningful if bit 2 is set as 1 (else it may contain the number of the last displayed sprite, but no guaranty)" | CONFIRMS that no primary document defines the 5S = 0 value; meisei/openMSX remain the only source | `// [B] TI TMS9918A Data Manual § 2.3.3: the 5th-sprite number is "valid whenever the 5S flag is 1" — undefined otherwise; [D] meisei/openMSX: the last sprite walked.` |
| 14 | `TMS9918.cpp:226-233` (R1 bit 7 4K/16K remap) | D/F | D/F (bounded) | TI Data Manual § 3.1.2-3.1.3 and Table 3-1 p. 3-1 | gives only the PIN wiring: 4116: AD1→A6, AD2..AD7→A5..A0; 4027: AD1 "data only" and CE grounded; "A jumper can be used to select the VRAM type". Nothing on which VA bits the chip puts on RAS/CAS in each mode | no raise: the internal VA→row/column split is undocumented by TI; openMSX stays [D] | `// [B] TI TMS9918A Data Manual Table 3-1: pin wiring only (4116 A6 on AD1); the VA→RAS/CAS order per mode is not documented. [D] openMSX change4k8kMapping.` |

Also confirmed, no code change, useful as second sources:
- [B] Gayler pp. 40-41: in MIXED mode on a ][ the four text lines are fringed ("most tv sets
  would display text characters with an annoying color tint or fringe. To see this effect,
  observe the four lines of text in a LORES or HIRES mixed mode display") — matches Sather II
- [B] Apple IIc Technical Reference p. 245 Table 11-9: the //c's timing generator is a custom
  TMG chip (inputs 14M, 7M, CREF, H0, VIDD7, SEGB, TEXT, CASEN', 80COL', TMGEN'; output VID7M
  "Video dot clock enable, 7 MHz or continuous") and the GLU holds "double high-resolution
  enable/disable" (p. 245). Relevant to `Apple2Display_LoRes7M.cpp:47` [F]: the //c does NOT
  carry the //e's timing HAL; its TMG takes TEXT and 80COL' as the //e HAL takes them, but no
  AN3 input is listed, so whether 7M LORES exists on a //c depends on how the //c drives the
  TMG's TEXT/80COL' lines when DHIRES is set — not stated. REFINES the F (the //c's VID7M comes
  from a different chip); still settled only by a photo of a real //c.

---

## 3. Searched, not improved — and what would settle them

| claim | searched | what would settle it |
|---|---|---|
| `Hd6845Crtc.cpp:46` AR on RES; `:130` blink phase | Hitachi U70 already cited by POM2; Motorola MC6845 sheet has the same RES text (counters cleared, registers kept), nothing on AR | a write/reset/read on an HD6845S; not observable by the Videx firmwares anyway |
| `Apple2Display_Beam.cpp:382` ALTCHAR placement | Sather IIe not reachable (archive.org lending-only, 401); //c Tech Ref p. 263: the IOU "modifies" the high-order character bits and sends them on RA9'/RA10' (IOU pins 35-36) to the character generator — so ALTCHAR is an address input of the video ROM like the data byte, which hints it may behave like a PAGE2-class fetch change rather than TEXT's GR+2 delay (inferred, weak) | a logic-analyser trace of RA9/RA10 against a `STA $C00F` |
| `Apple2VideoDecode.h:144` 7M load bit order | nothing beyond Sather/AccurApple | a capture of AccurApple's multi_mode.s TEST 8 on a //e |
| `Apple2Display_LoRes7M.cpp:27,47` | //c Tech Ref TMG/GLU (above) | a photo of the 7M LORES screen on a //c; Le Chat Mauve's own decode unknown |
| `Apple2Display.cpp:2043` Video-7 160 mode split / nibble order; `:2094` repeat rule | Video-7 RGB-SL7 manual (no text layer, 56 pages of images, not read), *Video-7 for Apple IIc* manual (modes list only: "16 color 140X192", "2 color 560X192", mixing modes) | a capture of a Video-7 card in that mode; the RGB-SL7 manual images could be read page by page |
| Le Chat Mauve [F]/[E] (`Apple2Display_ChatMauve.cpp:79,101,199,383-389,423`, `Apple2Display.cpp:236`) | the Asimov folder carries the five manuals POM2 already uses (Féline, RVB Graph, Eve, Manuel de référence) — nothing new | Eve owner captures, the PLA output mapping |
| `TMS9918.h:387` two crystals | BYTE Aug. 1982 article (already cited) | /INT vs PHI0 capture |
| `PalColourEncoder.h:111,152,186,189`, `.cpp:81` | TCA650 data already cited | scope / vectorscope on the PAL //e |
| `VidexVideotermCard.cpp:144` power-on VRAM | — | trivially a [F]; no document describes SRAM power-on content |
| `MixedTextChoice.h:25` VidHD | — | VidHD owner |
| `MemoryBeamView.cpp:38,182`, `CrtEffectStack.*`, `CrtPresets.h`, `NtscPostProcessor.h:114` | host-side; skipped per brief. For `CrtEffectStack.cpp:257` the exact sRGB curve is IEC 61966-2-1 (piecewise: 12.92·L below 0.0031308, else 1.055·L^(1/2.4) − 0.055) | — |

---

## 4. Documents worth keeping

| URL | covers |
|---|---|
| https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/video/ | the whole Asimov video-hardware folder (walked): Videx, Video-7, Le Chat Mauve, Apple monitors, AE, Taxan, Grafex-32, BYTE TMS9918 article |
| …/video/VidexUltraTermUM.pdf | UltraTerm manual (162 pp.): I/O map ch. 8, MCP bits, attributes, theory of operation App. Y (bus decode, block latch, ninth dot, video switch = MCP bit 6, DIP-switch attributes loaded on RESET, 17.430 / 28.7595 MHz, 9-dot cell). App. S schematic page is BLANK in this scan |
| …/video/Videx%20Videoterm%20-%20Installation%20and%20Operation%20Manual.pdf | Videoterm manual with firmware listing (v2.4), page-select by PEEK, Soft Video Switch theory (§ 6) |
| …/video/Videx%20-%20The%20Soft%20Video%20Switch.pdf | 4-page leaflet, same theory text (page images) |
| …/video/PAL%20Apple%20IIc%20outputs%20colour%20directly%20to%20240V%20AppleColor%20Composite%20Monitor%20IIe%20A2M6021X.jpg | photograph of a UK //c in colour on the European AppleColor monitor, with the NTSC-50 caption |
| …/video/Apple%20Monitor%20II%20User%27s%20Manual_HQ.pdf | Monitor II: 12GBY CRT, P31, 18 MHz, 15.2-16.3 kHz free-run, 47-63 Hz vertical |
| …/video/Apple_II_Mono_Monitors.pdf | Monochrome Monitor IIe (P31, 10 MHz) and Monochrome Monitor (P4, 12 MHz), 1988 |
| …/video/Extended%2080-Column%20Text%20and%20Video%20Card%20Addendum%20%2850Hz%20NTSC%20Colour%20Card%20for%20PAL%20Apple%20IIe%29.pdf | Australian "AIIE 80COL/64K memory expansion and video" card (A661-91097): a separate composite-colour output for the Colour Monitor IIe on PAL //e machines, the standard output "monochrome output only" (OCR) — bears on which PAL //e outputs carried colour; not cross-checked with Sather's built-in Eurocolor |
| …/video/Hi-Res%20Graphics%20TMS9918_BYTE%200882.pdf | the E-Z Color BYTE article (already POM2's B) |
| …/video/Video-7%20RGB-SL7.pdf, Video7%20for%20Apple%20IIc%20Manual.pdf, Video-7%20Color%20Enhancer%20IIc%20-%20Manual.pdf | Video-7 cards (RGB-SL7 has no text layer) |
| https://archive.org/details/Apple_IIc_Technical_Reference_Manual (djvu.txt) | //c Tech Ref 2nd ed. 1987: IOU/TMG/GLU pinouts (Tables 11-8..11-10 pp. 243-246), video chapter pp. 257-270, PAL note p. 257 |
| https://archive.org/details/Understanding_the_Apple_II_1983_Quality_Software (djvu.txt) | Sather II full text (open); Sather IIe (`understandingapp0000sath`) is lending-only |
| https://git.applefritter.com/Apple-1-Tools/apple1-videocard-lib/raw/branch/main/docs/TMS9918A_TMS9928A_TMS9929A_Video_Display_Processors_Data_Manual_Nov82.pdf | TI Data Manual with a clean text layer |
| https://unige.ch/medecine/nouspikel/ti99/tms9918a.htm | Nouspikel's TMS9918A page (403 to WebFetch, fetched with scrapling): registers, status, RAM interface, address derivation table, PAL/NTSC video timing diagrams |
| https://www.ti.com/lit/ds/symlink/sn74ls175.pdf | SN74LS175 electrical characteristics (scanned; p. 5) |
| https://www.sparkfun.com/datasheets/Components/2N3906.pdf | ST 2N3906 sheet |
| https://www.rcscomponents.kiev.ua/datasheets/datasheet_tda4510.pdf | Philips TDA4510 product spec, March 1986, text layer |
| https://www.phosphor-technology.com/crt-phosphors/ | phosphor maker's CIE table (P1, P31, P39) |
| https://w140.com/tekwiki/images/c/ce/070-1011-03.pdf | Tektronix C-50 manual, phosphor summary Table 3-1 (decay to 0.1 %, peaks) |
| https://raw.githubusercontent.com/openMSX/openMSX/master/src/video/SpriteChecker.cc (@ 998806a748dc) | openMSX collision rule text, no test cited |

Honesty notes: the Gayler quotes are from an OCR text layer (several symbols garbled: "H2 o HB o
HBL" read as H2·H3·HBL by matching Sather's Rev 7 equation); the //c Tech Ref, Sather II and
the Videoterm manual quotes are OCR too, but the decisive UltraTerm, Soft Video Switch and LS175
passages were checked on page images. The //c 7M remark is
an inference from documents, not a measurement. I did not read any schematic image.
