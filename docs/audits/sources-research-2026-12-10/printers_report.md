# Printers and their interfaces — evidence-grade research report

Date: 2026-12-10. Scope: the F/E/D claims in `printers.txt` (ImageWriter II, its serial link, SSC / 6551, 6850, parallel cards, Diablo / PostScript).

## How the evidence was read (say this when you cite it)

- **The ImageWriter II ROM (grade C).** I used the uPD7810 listing in `github.com/RealDeuce/iw2analysis @ d05862c0`, `disasm/iw2_upd7810_full.lst`. I rebuilt the 32 KB image byte for byte from that listing. Its SHA-256 is `06f6e22c4bce0540ce3f29579086e90babdce0913028917a152ef9d6bcdb0f41`, the hash the repository gives for `ImageWriter2_new.bin`, so the listing is complete and faithful to that dump.
  - I read the addresses quoted below myself, except where a row says "third-party trace". Those rows rest on the repository's `docs/rom-command-map.md` / `docs/firmware-map.md`.
  - **Caveat:** MAME's `upd7810` decoder turns some `0x50 xx` pairs into nonsense (`EXH; …`), for example inside the self-ID builder. Where a reading depends on one of those bytes, the row says so.
  - Skip semantics used throughout: `BIT`, `NEI`, `EQI`, `DEQ` and the like skip the next instruction when their condition holds. `TABLE` reads `(PC+A+1)` with PC after the opcode (MAME `upd7810_opcodes.cpp`).
- **Apple manuals.** The Technical Reference (TR), Owner's Manual, Technical Procedures and Service Source came from the PDFs in the same repository. I read them through their text layers, which are OCR: the Owner's Manual layer is very poor, the others are fair. Page numbers are the printed ones. Re-read any quote on the page image before pasting it.
- **Sams Computerfacts "Technical ImageWriter II"** (Howard W. Sams). Read through its OCR text layer, from `iw2analysis/Sams_Technical_Imagewriter_II.pdf`. Its "General Operating Instructions" page is printed twice in the PDF; the OCR is consistent between the two copies.

---

## 1. CONTRADICTIONS (detail)

### C1. `ESC ?` reply ends with a CR — `src/ImageWriterSerialLink.h:99` [F] → [C], contradicts
- **What POM2 does:** `identification()` returns `"IW10"[C][F]` with no terminator. The [F] says "No terminator is documented and none is sent".
- **What the ROM does:**
  - At `0x217A-0x219D` the builder writes `I` `W` `1` `0` into a buffer at `$AA83` (`MVI A,$49/$57/$31/$30; STAX (HL+)`). Then come the conditional `C` (`MVI A,$43` at `0x218E`) and `F` (`MVI A,$46` at `0x2193`), then `MVI A,$0D; STAX (HL+)` (`0x2198`) and `MVI A,$00; STAX (HL)` (`0x219B`).
  - The transmit routine `0x21DC-0x21E3` (`LDAX (HL); NEI A,$00; RETS; MOV TXB,A`) sends bytes until the NUL, and the polled path `0x21B9-0x21C6` loops to the NUL too. So the NUL is a terminator and is not sent; **the CR is sent**.
  - The third-party map agrees: "Constructs `IW10C...F...CR,NUL`" (`docs/firmware-map.md`, anchor `0x217A`).
- **What the TR says:** Table 6-7 / p. 89 shows only `IW10CF` and says nothing either way about a terminator.
- **Confidence: high for the trailing CR.** The test that decides whether `C`/`F` are written is one of the mis-decoded `0x50 xx` bytes (`0x2190`, `0x2195`), so that part comes from the manual, not the listing.
- **Suggested change:** append `'\r'`. Keep the [F] only for "measured on a TxD line".

### C2. The Print Quality button and `ESC a/m/M` share one byte, and `ESC c` sets it to draft — `src/ImageWriter_Panel.cpp:44` [F] → [C] (+[B]), contradicts
- **What POM2 does:**
  - It keeps `panelQuality_` (the button) separate from `quality_` (the escapes).
  - `ESC c` returns `quality_` to the **button's** setting (`ImageWriter.cpp:497-498`).
  - The panel lights show `panelQuality_`, so an `ESC M` never lights NLQ.
- **What the ROM does:** `$AA70` (requested) and `$AA71` (effective) are the only quality state (0 = correspondence, 1 = NLQ, 2 = draft).
  - **The button:** `0x0784-0x0793`: `LXI BC,$AA70; LDAX; INR A; NEI A,$03; MVI A,$00; STAX; CALL $0B9F`. This is reached through the panel-key dispatch `TABLE` at `0x076D`, called from the main scheduler via `0x074D`.
  - **The lights:** `0x0B9F` is `TABLE` → port A bits 7-6 (`MOV A,PA; ANI $3F; ORA C; MOV PA,A`), with table bytes `$40 $C0 $80` at `0x0BA2` for 0, 1 and 2. 1 = NLQ = both lights, as the Owner's Manual p. 43 says ("Both lights on means near letter quality"). This independently checks the 0/1/2 meaning.
  - **The escapes:** `ESC a` / `ESC m` / `ESC M` write the **same** two bytes and jump to the same light routine: `0x3121-0x3129` `MOV ($AA70),A; MOV ($AA71),A; JMP $0B9F`.
  - **`ESC c`:** the handler at `0x31E3` queues a record with `DE=$0005` (`0x31E9-0x31EC`) and jumps to `0x275D`. The engine's record dispatcher (`0x1117-0x1135`, the `DCR A` chain ending in `JMP $398F`) then runs the default setup. `0x398F` calls `0x39DB`, which stores 2 (draft) in `$AA70/$AA71` and calls `0x0B9F` (lights). I inferred this record-to-`0x398F` path from the chain; I did not trace it at run time.
- **What the TR says:** Table A-2 ("after ESC c") says "Font: Draft". That agrees with the ROM, against POM2's "returns to the button".
- **Consequences on a real printer:**
  - After `ESC c` with the panel on NLQ, the printer prints draft and shows the draft light.
  - After `ESC M`, both lights come on, and the next press of the button goes NLQ → draft.
- **Confidence:** medium-high for the shared byte, the button and the lights, which I read directly. Medium for the `ESC c` path, which is inferred.
- **Settled by:** `ESC c` on a real printer with the panel on NLQ, plus watching the lights after `ESC M`.

### C3. The self-test is a ripple pattern and its lines fill the carriage — `src/ImageWriter_Panel.cpp:86` (the `selfTestStream` body; the [F] there covers the header) → [B]+[C], contradicts the body
- **What POM2 does:** 30 lines, each `$20..$7E` (95 characters) then LF, with `ESC K` cycling 0-6 per line.
- **What Sams says:** "The test will print ROM revision number, DIP switch settings and indicate which option card is installed, then **the ripple pattern** will be printed continuously until the test is stopped." (General Operating Instructions, OCR.) The Service Source "Self-Test - 14" says "Each line contains the letters of the alphabet, the numbers 0 through 9, and a series of special characters".
- **What the ROM does:** the routine `0x2358-0x23A9` supplies the self-test characters.
  - **Each new line starts one character later:** `$AAAE` is incremented at `0x2375-0x237B`, wrapping `$7F` to `$20`.
  - **Within a line the characters run on consecutively,** with the same wrap: `$AAAD`, via the `0x235B` path.
  - **Width is accumulated per character and the line ends when the next character no longer fits:** `$AAA9` via `CALL $38D6`, then `CALT $00AE` → `SK CY` at `0x23A0`. At that point it injects `$0D` (`0x23A4-0x23A6`, `CALT $0088` = `0x2137`, the input-buffer append). The LF comes from switch A-8, which the power-on-test dispatcher sets at `0x21F5-0x21FB` (`$AA6A |= $80`).
  - **Each line opens with `ESC K n`, n cycling `0`..`6`:** `0x23AE-0x23C8`. POM2's `pass % 7` is right.
- **So on a real printer:** at 10 cpi each line holds 80 characters (not 95) and the pattern slides by one character per line.
- **How it is stopped (Sams, and Technical Procedures 1.8):** Line Feed stops the test, Select resumes it, and the print quality may be changed in between. On resume the printer "continues printing in the previous print quality mode for another two or three lines".
- **Confidence: medium-high.** The ROM reading is direct, and Sams uses the word "ripple".
- **Settled by:** a photo of a real self-test. I found none; see § 3.

### C4. A hand-loaded sheet's top of form is 1/6 inch below its top edge — `src/ImageWriter_Paper.cpp:367` [F] → [B], contradicts
- **What POM2 does:** `loadPaper()` puts the sheet's top edge at the print line ("its top at the sheet's top edge", printer_plan § 16 H).
- **What the Owner's Manual says:**
  - p. 44 (The Form Feed/Paper Load/Eject Button): "2. Paper Load. When loading a single sheet of paper, pressing the Form Feed button causes the printer to load the sheet with its top of form set 1/6 inch below the top edge of the paper. In this position, printing begins on the first line of the page."
  - Glossary p. 115: "paper load: A function performed on single sheets of paper by the Form Feed button. The paper load function loads a sheet of paper and set[s] its top of form to 1/6 inch from the top edge of the paper."
  - p. 44 also defines top of form as "the position of the print line relative to the top edge of the paper".
- **Confidence: high.** The two pages agree; read through poor OCR, so check the page images.
- **Still open:** where the dot cell sits relative to the "print line" mark on the paper guide (the TOF reference).

### C5. CAN keeps the settings changed inside the cancelled line — `src/ImageWriter_LineBuffer.cpp` `cancelLine()` (the "unexecuted commands" reading) → [C] against POM2's reading of [B]
- **What POM2 does:** at CAN it restores every setting noted at line start (`LineState`): pitch, style, quality, switches, tabs, margins, page length, and so on.
- **What the ROM does:** `CTRL-X` is `0x37C8: JMP $275D`. `0x275D-0x27BA` (the shared line-reset routine) does only these things:
  - restores the staged-record pointer `$AA3A ← $AA52`, which drops the line's queued print and feed records;
  - restores the horizontal position `$AA26 ← $AA3C`;
  - clears `$AA5C` and `$AA44` (third-party trace, which matches my reading).

  The commands themselves write their state **at parse time**:
  - pitch `$AA5B`;
  - quality `$AA70/71` (`0x3121`);
  - switches `$AA6A/6B` (`0x302A-0x3045`);
  - tabs `$A9C0+`;
  - page length `$A8DA` (`ESC H`).

  The reset routine restores none of them.
- **The two readings:**
  - The TR p. 84 says CAN "cancels all text and unexecuted commands" in the current line.
  - In the ROM, only what lives in the staged-record stream is "unexecuted" (motion and colour records). A pitch or quality change is already executed when parsed, so it survives the CAN.
- **Confidence: medium.** It rests on reading what `0x275D` does *not* touch, and records emitted through `CALT $00AA/$00AC` could carry some state.
- **Settled by:** `ESC E A B C CAN D E F CR` on a real ImageWriter II. Does DEF print at elite (the ROM reading) or pica (POM2's)?

### C6. A deselected ImageWriter II keeps its buffer — `src/ImageWriter.cpp:936-943` `acceptByte`, and the `advance()` drain (ungraded comment: "deselected … DROP the byte … a real printer has no backlog to flush") → [B], contradicts
- **What POM2 does:**
  - When the user presses SELECT (`setOnline(false)`), `advance()` keeps draining `pending_` and `acceptByte` throws every byte away. A paused job loses its backlog.
  - `queueBytes` also refuses new bytes while the printer is user-deselected (line 1264).
- **What Apple says:**
  - Technical Procedures ImageWriter II, "Basics" 1.2 (rev. Aug 87), table "Changed Features", row "Deselect Action": "ImageWriter: The entire buffer is printed before stopping. ImageWriter II: **At the most, 2 more lines are printed before the printer stops.**"
  - Same document, "Basics" 1.8 (rev. May 91), step 6: after Line Feed stops the self-test and SELECT resumes it, "the printer continues printing in the previous print quality mode for another two or three lines".
  - Owner's Manual p. 42 (paper out): "you can resume printing without losing any text".

  All three describe a **stop and resume**, with the buffer kept.
- **What the ROM does:** the receive interrupt `0x2102-0x2126` appends each `RXB` byte to the buffer and checks only the full-buffer case (C7 below). I found no select-state test there (medium confidence).
- **Confidence: high** that the backlog is kept. How many lines print after a deselect ("at most 2") is a documented bound, not a measured one.

### C7. The "Backes et al." citation relayed by web-a2e does not hold — `src/PrinterSoundDevice.cpp:20-24` and `src/PrinterSoundDevice.h:44` (the "~900-1000 Hz … skirt to ~5 kHz" sentence)
- **What the paper says:** Backes, Dürmuth, Gerling, Pinkal, Sporleder, "Acoustic Side-Channel Attacks on Printers", USENIX Security 2010, `usenix.org/event/sec10/tech/full_papers/Backes.pdf`.
  - It measured an **Epson LQ-300+II (24 needles)**, not an ImageWriter.
  - Its spectral statement is the opposite of a 1 kHz band: "for printers, our experiments show that most interesting features occur above 20 kHz, and a logarithmic scale cannot be assumed" (§ 1.1). The features use 20-48 kHz (§ 3).
  - The paper gives no 900-1000 Hz figure. ("JSPE noise studies" is not in the paper's references as I read them; not checked further.)
- **What the paper does support:** Figure 3 / § 1.1, "there is a correlation between the number of needles and the intensity of the acoustic emanation". That backs POM2's `strike(pins)` scaling, as grade A on another printer.
- **Suggested change:** drop the band attribution to Backes, and keep the band itself as [F].

### C8. (minor, a documentation defect) "TDRE is pinned high" is stale — `src/SuperSerialCard.cpp:73`, `src/SuperSerialCard.h:693`
- Both comments say TDRE is pinned high so the transmit IRQ "never fires". `advanceCycles()` (`SuperSerialCard.cpp:948-967`) models the R6551 continuous-transmit re-interrupt and a TDRE held at 0 behind CTS.
- A warning for anyone citing the WDC part here. **WDC W65C51N data sheet (March 18, 2024)**, "Transmitter Data Register Empty (Bit 4)": "The Transmitter Data Register Empty (TDRE) bit is always a 1 because the TSR is loaded when the TDR is written to … Transmitter Interrupts should never be enabled."
- That erratum is specific to the WDC part. The SSC carries a **Synertek SY6551** (POM2 already reads schematic 050-0045-A), and the //c a 6551 drawn with Synertek's figures. So never cite the W65C51N for TDRE. POM2's other W65C51N citations (DCD/DSR edges, IRQ cleared on a status read) are behaviour shared with the R6551.

---

## 2. Table — claims improved

Columns: location · grade (old → new) · source · quote or paraphrase · verdict · citation to paste.

**1. `src/ImageWriterSerialLink.h:99`** · F → C
- **Source:** IW II ROM listing (iw2analysis @ d05862c0) `0x217A-0x219D`, `0x21DC-0x21E3`; `docs/firmware-map.md`.
- **Reading:** the ID string is built as `IW10[C][F]` + `$0D` + NUL terminator; the sender stops at the NUL.
- **Verdict:** CONTRADICTS
- **Citation:** `// [C] IW II ROM listing (iw2analysis @ d05862c0) 0x2198-0x219D, 0x21DC — the ID string ends with CR ($0D); the NUL after it ends the send and is not sent.`

**2. `src/ImageWriter_Panel.cpp:34`** · F → B + C
- **Source:** Sams Computerfacts "Technical ImageWriter II", General Operating Instructions (OCR); ROM `0x0784-0x078D`, `0x0B9F-0x0BAD`.
- **Quote:** "When Printer is turned On, the Print Quality will be in Draft Quality mode (left LED On). Pressing the Print Quality button once puts Printer in Standard Quality mode (right LED On). Pressing the button again puts Printer in Near Letter Quality mode (both LED's On)." ROM: `$AA70` = (value+1) mod 3, over 2 → 0 → 1 → 2.
- **Verdict:** CONFIRMS
- **Citation:** `// [B] Sams Computerfacts Technical ImageWriter II, General Operating Instructions (OCR) — draft at power-on, then standard, then NLQ.` and `// [C] IW II ROM 0x0784 — the button steps $AA70 2→0→1→2 (draft, corr, NLQ); 0x0B9F lights $80/$40/$C0.`

**3. `src/ImageWriter_Panel.cpp:44`** · F → C (+B)
- **Source:** ROM `0x0784`, `0x3121-0x3129`, `0x31E3-0x31F3`, `0x1117-0x1135` → `0x398F` → `0x39DB`; TR Table A-2.
- **Reading:** one quality byte for the button and `ESC a/m/M`, the lights follow it, and `ESC c` sets it to draft (2).
- **Verdict:** CONTRADICTS (see C2)
- **Citation:** `// [C] IW II ROM 0x3121/0x0784/0x39DB — the button and ESC a/m/M write the same $AA70 and the lights; ESC c's reset stores draft (2). [B] TR Table A-2 "Font: Draft".`

**4. `src/ImageWriter_Panel.cpp:86`** (self-test body) · F → B + C
- **Source:** Sams (as above); Service Source "Self-Test - 14"; ROM `0x2358-0x23C8`, `0x21F5`.
- **Reading:** a "ripple pattern"; each line starts one character later, fills the line, then CR (plus LF from A-8) and `ESC K n+1`.
- **Verdict:** CONTRADICTS the body; REFINES the length (continuous; LF stops it, SELECT resumes).
- **Citation:** `// [C] IW II ROM 0x2358-0x23A7 — self-test lines start one char later each line ($AAAE, $7F→$20), run until the line is full, then CR; 0x23AE: ESC K 0-6 per line. [B] Sams: "the ripple pattern will be printed continuously until the test is stopped".`

**5. `src/ImageWriter_Panel.cpp:135`** · F → C
- **Source:** ROM `0x2214-0x221F` (dump mode, `VV:09` bit 5: `$AA6A |= $20`); `0x21F5-0x21FB` (`$AA6A |= $80`); `0x2223` (`$AA5B &= 7`); third-party trace of A-6 in the overflow path (`0x2A78-0x2AA5`).
- **Reading:** in dump mode the firmware sets switch A-6 (line feed when the line is full) and A-8, and selects pica.
- **Verdict:** CONFIRMS
- **Citation:** `// [C] IW II ROM 0x221A-0x221F — the hex dump sets switch A-6 ($AA6A bit $20), so a full line feeds; 0x2223 forces pica.`

**6. Hex dump separator** (`Panel.cpp` comment "two capital hex digits, no separator") · B (TR's "1B63") → C lead, low confidence
- **Source:** ROM `0x23C9-0x243B` (called from `0x3C95` in dump mode).
- **Reading:** a 4-phase counter `$AAB3` per input byte: high digit (`0x242B`), low digit (`0x2433`), `$20` (`0x2428`), then a dequeue that probably ends in `$20` as well.
- **Verdict:** possibly CONTRADICTS (spaces between pairs). The TR example's OCR reads "!B63", and the typesetting may hide a space.
- **Citation:** `// [C] IW II ROM 0x23C9-0x243B — four output characters per dump byte (two hex digits, then space(s)); not checked against a printout.`

**7. `src/ImageWriter_LineBuffer.cpp:22`** · F → C
- **Source:** ROM `0x318F-0x31BB` (`ESC I` writes glyphs into RAM `$A200-$A85F` at parse time); `0x317B/0x317E` (`ESC -/+` clear at parse); `0x275D` (CAN) touches neither (third-party trace plus my reading).
- **Reading:** a custom load inside a cancelled line stays loaded.
- **Verdict:** CONFIRMS
- **Citation:** `// [C] IW II ROM 0x318F (ESC I writes $A200+ as it parses) and 0x275D (CAN restores only the line pointer and position) — a load in a cancelled line is kept.`

**8. `src/ImageWriter_LineBuffer.cpp:34`** · F → C (medium)
- **Source:** ROM `0x37CB-0x37D4` (DC3 acts only if `$AA6A` bit `$10`, switch A-5, is clear, then `0x0449`, which clears port A bit 5); `0x3C40-0x3C52` (while deselected, the consumer dequeues bytes and loops until `EQI A,$11`).
- **Reading:** bytes received while deselected are read and dropped until DC1 arrives.
- **Verdict:** CONFIRMS (and the web-a2e D)
- **Citation:** `// [C] IW II ROM 0x3C40-0x3C49 — deselected by DC3, the parser drops each byte until a DC1 ($11).`

**9. `src/ImageWriter.cpp:1270`** · F → C
- **Source:** ROM `0x2116-0x2123` (`MOV A,RXB; … DEQ EA,BC; CALL $2137`).
- **Reading:** when the count `$AA00` equals the capacity `$AA64`, the append is skipped and the byte is lost.
- **Verdict:** CONFIRMS
- **Citation:** `// [C] IW II ROM 0x2116-0x2123 — a byte arriving with the buffer full is read from RXB and not stored.`

**10. `src/ImageWriterSerialLink.h:32`** · F (on what the silicon does) → C
- **Source:** same as row 9. TR p. 190 "the excess data is lost".
- **Reading:** the silicon loses the byte; POM2's kindness stays a deliberate departure.
- **Verdict:** CONFIRMS what the hardware does
- **Citation:** `// [C] IW II ROM 0x2116-0x2123 — the silicon drops it (TR p. 190); POM2 keeps it on purpose.`

**11. `src/ImageWriter_Paper.cpp:367`** · F → B
- **Source:** Owner's Manual (Apple, 1985) p. 44 and glossary p. 115 (OCR).
- **Quote:** "load the sheet with its top of form set 1/6 inch below the top edge of the paper".
- **Verdict:** CONTRADICTS
- **Citation:** `// [B] ImageWriter II Owner's Manual p. 44 (and glossary p. 115) — Paper Load sets the top of form 1/6 inch below the sheet's top edge.`

**12. `src/SuperSerialCard.cpp:1079`** · E → B
- **Source:** Apple IIc Technical Reference Manual, 2nd ed. (© 1984, 1986; first printing March 1987), App. E p. 346 "Using ACIA interrupts without the firmware"; ch. 11 p. 276, Table 11-19, pin 17. OCR via archive.org `Apple_IIc_Technical_Reference_Manual`.
- **Quote:** "Port 1: DSR line connected to the EXTINT line on the external disk port … Port 2: DSR line goes high when a key is pressed." Pin 17 = "KSTRB Keyboard strobe input (port 2 ACIA)"; EXTINT is "tied to +5V through a 3.3-KΩ pullup". Status bit 6: "0 = DSR* low".
- **Reading:** port 2's DSR idles low, so status bit 6 reads 0 (active); port 1's idles high (inactive).
- **Verdict:** CONFIRMS both
- **Citation:** `// [B] Apple IIc Technical Reference 2nd ed., App. E p. 346 — "Port 2: DSR line goes high when a key is pressed" (idle low = active; bit 6 reads 0); port 1's DSR is EXTINT, pulled up (p. 276).`

**13. `src/SuperSerialCard.cpp:1086`** · F → B (partial)
- **Source:** same p. 346.
- **Reading:** a key press drives port 2's DSR high (inactive) for the strobe. The pulse length is not given.
- **Verdict:** REFINES
- **Citation:** `// [B] IIc TR 2nd ed. p. 346 — a key press takes port 2's DSR high; the strobe's length is not given ([F]).`

**14. `src/PrinterCard.h:77`** · D → B
- **Source:** Apple schematic "Parallel Printer Circuit Schematic" 050-0003-01, 11/79 (Apple Service Level 2 Technical Reference #204-1011 vol. 2; D. T. Craig "Document 511"), `mirrors.apple2.org.za/Apple II Documentation Project/Interface Cards/Parallel/Apple II Parallel Printer Interface Card/Schematics/`.
- **Reading:** data held in a 74LS174 (A4) and a 74LS298 (B3); a 74LS74 (B2) holds two flip-flops (strobe / ACK); a 6309 PROM (B4); a 74LS00 (A1); no PIA. Read on a 100 dpi render; re-read the chip labels at full resolution before quoting.
- **Verdict:** CONFIRMS
- **Citation:** `// [B] Apple schematic 050-0003-01 (Parallel Printer Card, 11/79) — 74LS174 + 74LS298 latch, 74LS74 (two flip-flops), 6309 PROM; no PIA.`

**15. `src/ImageWriter_Diablo.cpp:321`** · E → B (partial)
- **Source:** Diablo 630 SPI Interface manual, 90449-01A (Nov 81), § 3.6.4.3, bitsavers `pdf/diablo/printer/630/` (OCR).
- **Quote:** "Lines per page is automatically set at 66 when the unit is initialized … The minimum number of lines per page is 1; the maximum number is 126."
- **Reading:** the manual does give a rule — a range. It says nothing of out-of-range values, and POM2 does not cap at 126.
- **Verdict:** REFINES (the comment's "the SPI manual gives none" is inaccurate)
- **Citation:** `// [B] Diablo 630 SPI manual 90449-01A § 3.6.4.3 — ESC FF n: 1 to 126 lines per page, 66 at initialize; out-of-range behaviour not given.`

**16. `src/ImageWriter.cpp:1018`** · D → C
- **Source:** ROM `0x302A-0x3045`; CALT vectors at `0x00A4` → `0x3BFC` and `0x00B6` → `0x3D07` (read from the ROM bytes).
- **Reading:** `ESC D` / `ESC Z` fetch their two bytes with `CALT $00A4` (raw, with no eighth-bit policy), not `$00B6`; masks `$F7` / `$25`.
- **Verdict:** CONFIRMS
- **Citation:** `// [C] IW II ROM 0x302E/0x303B — ESC D/Z read their pattern bytes raw (CALT $00A4 → 0x3BFC), not through the eighth-bit filter (0x3D07).`

**17. `src/ImageWriter_CustomChars.cpp:89`** · D → C (third-party trace)
- **Source:** `docs/rom-command-map.md`, `0x317B/0x317E`.
- **Reading:** `ESC -` / `ESC +` select the load width, wait for the output, and clear `$A200-$A85F`. No switch is touched.
- **Verdict:** CONFIRMS
- **Citation:** `// [C] IW II ROM 0x317B/0x317E (iw2analysis trace) — ESC -/+ clear custom RAM; no switch changed.`

**18. `src/ImageWriter.cpp:312`** (`kFeedIps = 4.0`) · B → B, second source
- **Source:** Technical Procedures ImageWriter II, Basics 1.2 (rev. Aug 87).
- **Quote:** "Vertical Paper: Feeds paper at 4.0 inches per second" (ImageWriter: 1.67).
- **Verdict:** CONFIRMS
- **Citation:** `// [B] Technical Procedures ImageWriter II, Basics 1.2 (Aug 87) — "Feeds paper at 4.0 inches per second".`

**19. `src/PrinterSoundDevice.cpp:20-24`** · D (relayed literature) → A (other printer)
- **Source:** Backes et al., USENIX Security 2010, § 1.1 and Fig. 3.
- **Quote:** "most interesting features occur above 20 kHz"; intensity correlates with the number of needles.
- **Verdict:** CONTRADICTS the band attribution; CONFIRMS the pin-count scaling.
- **Citation:** `// [A] Backes et al., USENIX Security 2010, Fig. 3 (Epson LQ-300+II) — loudness rises with the needles fired; the paper gives no ~1 kHz band (its features lie above 20 kHz).`

**20. `acceptByte` / `advance` (deselect)** · ungraded → B
- **Source:** Technical Procedures ImageWriter II, Basics 1.2 "Deselect Action" and 1.8 step 6.
- **Quote:** "At the most, 2 more lines are printed before the printer stops."
- **Verdict:** CONTRADICTS (C6)
- **Citation:** `// [B] Technical Procedures ImageWriter II, Basics 1.2 (Aug 87), "Deselect Action": at most two more lines print, then the printer stops — the buffer is kept.`

**21. `src/SuperSerialCard.cpp:73`, `.h:693`** · stale comment
- **Source:** WDC W65C51N data sheet (2024-03-18), "Transmitter Data Register Empty (Bit 4)".
- **Reading:** the TDRE "always 1" erratum is the WDC part's; the SSC's SY6551 is not affected.
- **Verdict:** documentation defect
- **Citation:** —

**Count:** 21 rows, and 18 of them raise or decide a claim.
- **Raised:** 12 of the 30 F/E claims (two of them the same F counted at two locations, rows 9-10) and 3 of the 18 D claims.
- **Contradictions:** 6 (C1-C6), plus the Backes attribution (C7).
- **Not raised:** rows 6 and 21 are leads or notes, and row 18 adds a second source to a claim already at B.

---

## 3. Searched, not improved (and what would settle them)

- **`ImageWriter.cpp:312`, graphics speed and the 0.02 s draft CR** (and `1424`, the NLQ / unidirectional return; `ImageWriter.h:478`, the time-left estimate). The TR App. D, Owner's Manual Table C-1, Technical Procedures 1.2 and Sams give character rates and line-feed speed only.
  - Apple's support spec page (`support.apple.com/kb/SP444`) gives only "2 pages per minute draft / 0.5 best". That is a sanity bound for the estimate, not a per-pass timing.
  - Settled by: timing `ESC G0576` and a CR on a real printer, or decoding the carrier-motor scheduler in the ROM (it consumes the staged records; not attempted).
- **`ImageWriter.cpp:761`, MouseText tier under a proportional face; `825`, which row half-height loses; `1076`, wire 7's second pass.** The renderer paths are in the ROM (metric tables `0x4500/0x4600`, fonts about `0x52D8-0x7FBF`, half-height bits from `ESC w` at `0x2FF1`), but I did not decode the dot-output path.
  - A future pass could dump the font tables from the rebuilt ROM and read the half-height and superscript row masks directly — a cheap [C].
- **`ImageWriter.cpp:1635`, the over-long graphics line.** The third-party trace says the *text* overflow (`0x2A78-0x2AA5`, `0x2E0C-0x2E3B`) commits the line and **retries the same byte from the left edge** (LF only with A-6). That supports the TR's "automatic CR" for text. The graphics byte loop (`0x3340+`) still needs the same check; POM2's existing lead (`0x3419-0x3446`, drop) is untouched.
  - Settled by: `ESC G1300` at 160 dpi on a real printer.
- **`ImageWriter_Paper.cpp:41` / `:64`, reverse feed across a perforation.** The ROM keeps form counters (`$A8DC/$A8DE/$A8E0`, third-party map); no mechanical limit is documented, and the TR p. 73 says only "not guaranteed". Needs a real printer.
- **`ImageWriter_ImGui.cpp:796`, the Line Feed repeat interval.** Owner's Manual p. 43 and Sams give no period.
  - The panel service at `0x074D-0x077F` counts `$A8A5` up to `$0A` before acting (the `0x0779` handler), but I do not know the scheduler's tick period, so no interval follows.
  - Settled by: timing a held Line Feed, or finding the timer setup that paces `0x036B`.
- **`Mc6850Acia.h:39`, the TDR transfer phase.** Scope only. The Passport MH-02 manual (§ 4.5) restates Motorola's "within one bit time".
- **`Mc6850Acia.h:44`, CTS / DCD wiring on the Passport card.** The Passport MIDI user's manual (§ 4.5) says only that DCD and CTS are "Not used by MIDI". No schematic exists on apple2.org.za or bitsavers, and the only card photo (602×618) is too small to trace pins 23/24.
  - Settled by: a high-resolution photo of the solder side, or continuity on a real card.
- **`PrinterSoundDevice.h:44`, matching takes to events.** Ears only.
- **`PostScriptRender.h:159`, the budget.** Policy, not hardware.
- **`SuperSerialCard.cpp:616` (host buffering) and `SuperSerialCard.h:51` (overrun).** Host and design choices; no document applies.
- **`SuperSerialCard.h:511`, the byte read at `$CFxx`.** Needs a bus capture.
- **`ImageWriter_Panel.cpp:86`, header indent, `ROMREV`, `RAM=` line.** I found no photo of a real printout. Searched the web, retrotechnology.com's IW II page (it says only "the alphabet over and over") and manual sites. The ROM reading stays [C].
- **`ImageWriter_LineBuffer.cpp`, how many lines print after a DC3 or SELECT.** "At the most 2" is documented ([B], C6); not measured.
- **Grappler / Grappler+ `$CFF0-$CFFF` (D lines).** Already [B] (schematic) and [C] (EPROM); nothing better to add.

---

## 4. Documents worth keeping

- **`github.com/RealDeuce/iw2analysis` @ `d05862c0`.** Full uPD7810 listing of a 32 KB IW II ROM (the rebuilt ROM hash matches); `docs/rom-command-map.md`, `docs/firmware-map.md`, `docs/service-source-notes.md`. It bundles the Apple TR, Owner's Manual (text PDF), Technical Procedures, Service Source (II/L), **Sams Computerfacts Technical ImageWriter II** (logic board, IC list, probe-point clocks: 12 MHz CPU, 17.2 MHz gate array, 16× baud clock at IC9 pin 19, reset low about 60 ms) and the ImageWriter I schematics (4 sheets).
  - **Sams in particular:** the General Operating Instructions (button order, self-test stop and resume, power-on with Line Feed held = carriage sweep, power-on with Print Quality held = loopback test with a pin 1-2 / pin 3-5 plug, the "LOOP BACK TEST FAILS" message).
- **Apple Technical Procedures ImageWriter II** (in the same repo; Basics 1.2 Aug 87, 1.8 May 91). The "Changed Features" table covers deselect action, feed speed, wire diameter and the IW I vs II printing area.
- **Apple Parallel Printer Interface Card:** `mirrors.apple2.org.za/Apple II Documentation Project/Interface Cards/Parallel/Apple II Parallel Printer Interface Card/` — schematics 050-0003-00 and 050-0003-01, the Installation and Operating Manual (image-only PDF), ROM images and a photo.
- **Passport Designs MIDI Interface:** `…/Interface Cards/Audio/Passport Designs MIDI Interface Card/` — user's manual (MH-02; § 4.1 addresses, § 4.4 6840, § 4.5 6850) and a front photo. No schematic.
- **Apple IIc Technical Reference Manual, 2nd ed.:** `archive.org/download/Apple_IIc_Technical_Reference_Manual/…_text.pdf`. Ch. 11 pp. 274-280 cover the 6551 wiring (CTS grounded, DSR = EXTINT on port 1 / KSTRB on port 2); App. E p. 346 covers ACIA interrupts.
- **Diablo 630 manuals:** `bitsavers.org/pdf/diablo/printer/630/` — SPI Interface 90449-01A (Nov 81), ECS/API 90440-00A (Dec 82), HPRO5 90441-01A, Maintenance 90443-02A.
- **Backes et al., USENIX Security 2010:** `usenix.org/event/sec10/tech/full_papers/Backes.pdf` — dot-matrix acoustics; Epson 24-pin; intensity versus needles.
- **WDC W65C51N data sheet (2024-03-18):** `westerndesigncenter.com/documentation/w65c51n.pdf` — useful for what is common to all 6551s; its TDRE erratum is WDC-only.
- **Apple support "ImageWriter II: Technical Specifications":** `support.apple.com/kb/SP444` — pages per minute only.

Downloads are kept, one directory per source, under `(local download folder) printers/`: `iw2analysis/` (repo + text extractions + `rom.bin` rebuilt from the listing), `apple_parprn/`, `passport/`, `iic_tr/`, `diablo/`, `backes/`, `w65c51n/`. The rebuild script is at `(local) scripts/rebuild.py`.
