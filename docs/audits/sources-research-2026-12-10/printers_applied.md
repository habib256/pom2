# Printers — applying the 2026-12-10 source research

Report: docs/audits/sources-research-2026-12-10/printers_report.md.
Sources re-read: the IW II ROM listing (iw2analysis @ d05862c0, kept in the research downloads), the Owner's Manual / Technical Procedures / Sams / TR OCR text, the IIc TR OCR text, the Diablo SPI OCR text, the Backes paper text. I re-fetched the Apple Parallel Printer schematic 050-0003-01 (PDF, rendered at 200 dpi) and deleted it afterwards.

## Behaviour changes (all on high-confidence rows, re-verified, pinned by a test)

1. **`ESC ?` ends with a CR** (C1). `src/ImageWriterSerialLink.h` `identification()` now appends `'\r'`.
   - Source: [C] IW II ROM `$217A-$219D`. The builder stores `IW10[C][F]`, then `MVI A,$0D; STAX (HL+)`, then the NUL. The sender at `$21DC` (`LDAX; NEI A,$00; RETS; MOV TXB,A`) stops at the NUL, so the CR is sent.
   - Pinned by `imagewriter_serial`: the ID string, the parser's reply, and the 6551 receiving `"IW10C\r"` (6 bytes, `pendingPrinterReply() == 6`).
2. **A hand-loaded cut sheet's top of form is 1/6 inch below its top edge** (C4). In `src/ImageWriter_Paper.cpp` `formFeed()`, in the CutSheet branch, the ImageWriter II model now sets `formTopAbs_ = sheetTopAbs_ + kPaperLoadTofIn` (1/6 in).
   - This covers `loadPaper()`, `setPaperKind(CutSheet)` and the host tear-off of a cut sheet.
   - Fanfold and the other heads (DMP, Epson, Diablo, LaserWriter…) are unchanged.
   - Source: [B] Owner's Manual p. 44 "Paper Load" and glossary p. 115 (OCR, re-read).
   - Pinned by the new `imagewriter_paper::testPaperLoadTopOfForm`: formTop 1/6, no ink above row 12 at 72 dpi, Load paper the same, fanfold 0, DMP 0.
3. **SELECT's deselect keeps the buffer** (C6).
   - New `ImageWriter::bufferHolds()` (`src/ImageWriter.h`) = `paperHolds() || !online_`.
   - `advance()`, `cyclesUntilNextUnit()` and `flushPending()` stop on it, so a backlog is held instead of being drained into a deselected head and thrown away. Ticking Select resumes it.
   - `PrinterMechanism.cpp` raises BUSY on `bufferHolds()` (it was only `paperHolds()`), so a parallel guest waits instead of feeding a deselected printer.
   - The panel says "Select off, N B held" and the status line says "what is in the printer's buffer waits".
   - POM2 stops at once. "At the most 2 more lines" is the documented bound, kept as [F].
   - Source: [B] Technical Procedures ImageWriter II, Basics 1.2 (rev. Aug 87), "Deselect Action" (re-read); Basics 1.8 step 6.
   - Pinned by the new `imagewriter_paper::testDeselectHoldsTheBuffer`: pending is unchanged over 10 s deselected, kNoUnit, and SELECT finishes the job.
   - **NOT changed:** new bytes arriving while user-deselected are still refused by `queueBytes`. The ROM reading against this (the receive IRQ has no select test) is only medium. Both readings are in the comment. Existing pins (`imagewriter_bounds_cases.h` "bytes sent offline cannot print", `printer_screen_dump` OFFLINE) still hold.

`src/ImageWriter.h` changed (one inline accessor and comments). Every target that includes it rebuilds.

## Citation / comment changes (24)

| file (approx line) | claim | old → new |
|---|---|---|
| ImageWriterSerialLink.h:96 | ESC ? terminator | F → C (+F "not seen on a wire") |
| ImageWriterSerialLink.h:32 | excess data lost on the silicon | F → C |
| ImageWriter.cpp:~1275 | full buffer loses the byte | F → C + B |
| ImageWriter.cpp:~1019 | ESC D/Z pattern bytes raw | D → C (+D kept) |
| ImageWriter.cpp:~308 | 4 in/s paper feed | B, second B source (Technical Procedures 1.2) |
| ImageWriter.cpp acceptByte / queueBytes | deselect drops | ungraded wrong comment → B (held) / C-lead comment |
| ImageWriter.h queueIdentification | "IW10[C]" | comment fixed (+CR) |
| ImageWriter.h bufferHolds | new | B + F |
| ImageWriter_Panel.cpp:34 | Print Quality order | F → B (Sams) + C (ROM $0784, $0B9F) |
| ImageWriter_Panel.cpp:~48 | ESC c / shared quality byte | F → two readings B vs C, kept for the owner |
| ImageWriter_Panel.cpp header | self-test body | two readings B (Sams "ripple") + C (ROM $2358-$23C8), kept for the owner |
| ImageWriter_Panel.cpp header | hex dump separator | B + C lead (low) |
| ImageWriter_Panel.cpp hexDumpByte | dump sets A-6 | F → C |
| ImageWriter_LineBuffer.cpp:22 | custom load kept across CAN | F → C |
| ImageWriter_LineBuffer.cpp header | CAN restores what | two readings B vs C (medium), kept for the owner |
| ImageWriter_LineBuffer.cpp:34 | bytes dropped while DC3-deselected | F → C (+D, F for the iron) |
| ImageWriter_Paper.cpp loadPaper / formFeed | hand-loaded sheet TOF | F → B (+F dot cell vs print line) |
| ImageWriter_Diablo.cpp:321 | ESC FF n range | E → B (§ 3.6.4.3); "manual gives none" corrected |
| ImageWriter_CustomChars.cpp:89 | ESC -/+ clear, no switch | D → C (third-party trace) + D |
| PrinterCard.h:77 | parallel card chips | D → B (schematic 050-0003-01, page image re-read) + D |
| PrinterSoundDevice.cpp:20 / .h:44 | ~1 kHz band "Backes et al." | attribution removed; band F; pins scaling A (other printer) |
| PrinterSoundDevice.cpp strike | loudness ∝ pins | + A (Backes Fig. 3, Epson) / F (linear law) |
| SuperSerialCard.cpp:1079-1092 | //c port DSR wiring | E/F → B (IIc TR 2nd ed. App. E p. 346, p. 276, Fig. 11-33, Table 11-19) + F (strobe length) |
| SuperSerialCard.cpp:73, :492, :746, :1419; .h:693 | "TDRE pinned high / never fires" | stale → fixed (and a warning that the W65C51N erratum is WDC-only) |

Docs:
- **DEV.md** § ImageWriter:
  - ESC ? with CR (two places)
  - Load paper 1/6 in
  - Tear off for a cut sheet
  - deselect holds the buffer (new sentence)
  - panel wording
  - the Print Quality order and the owner question
  - CTRL-X custom load C and the owner question
  - DC3 drop C
  - the self-test ripple owner question
  - hex dump A-6 C plus the separator lead
  - the printer-sound band attribution
- **docs/printer_plan.md**:
  - § 16 table row H (1/6 in) and the self-test row
  - § model band attribution
- **ImageWriter_ImGui.cpp**: the Load paper tooltip.

## Items NOT changed

**Owner's decision**
- **C2: one quality byte.** In the ROM, `ESC a/m/M` and the button share `$AA70`, so the lights follow the escapes. `ESC c` stores draft (`$39DB`, inferred path; [B] TR Table A-2 "Font: Draft").
  - POM2 keeps the button and escape state apart, and `ESC c` returns to the button.
  - Medium-high. Both readings are in `pressPrintQuality`.
  - Change if adopted: one quality variable, `ESC c` → Draft, the lights show `quality_`, and `testPrintQualityButton` ("ESC c comes back to the button") is inverted.
  - The owner's prior decision "`ESC c` moves no paper" is unaffected.
- **C3: self-test body.** Medium-high. The change if adopted, in `selfTestStream()`:
  - start each line one character later ($7F wraps to $20);
  - fill to the carriage width (80 characters at 10 cpi);
  - end with CR (LF from A-8);
  - run continuously, with Line Feed to stop and Select to resume.
- **C5: CTRL-X.** Medium. The ROM's `$275D` restores only the record pointer and the horizontal position, so settings changed inside the cancelled line would survive.
  - Change if adopted: `cancelLine()` restores only curX/curY/formTop and the ink, not the LineState settings.
  - Settled by `ESC E A B C CAN D E F CR` on a real printer.
- **C6, second half:** whether bytes still arriving after SELECT are stored (ROM receive IRQ, medium). They are refused for now.

**Needs a real-hardware measurement**
- How many lines print after SELECT (0 to 2).
- Where the dot cell sits against the 1/6-in print line.
- The ESC ? CR on a wire.
- The hex-dump separator.
- The self-test photo.
- The //c port-2 DSR strobe length.
- The printer-sound spectrum (the recorded IW II bank could settle it without iron).

**Confidence too low**
- Report row 6 (hex dump spaces): written as a lead only.

**Outside my files**
- None needed.
- `docs/printer-detection.md` needed no change.
- CHANGELOG entries are for the coordinator:
  - ESC ? + CR
  - cut sheet 1/6 in
  - deselect keeps the buffer
  - BUSY on deselect
  - the TDRE comment
  - the Backes attribution

## Tests and guards
Built (shared lock, -j2) and run (`ctest`):

| Test | Result |
|---|---|
| imagewriter_serial | pass |
| imagewriter_paper (with 2 new cases) | pass |
| imagewriter_smoke | pass |
| imagewriter_techref | pass |
| imagewriter_escape | pass |
| imagewriter_soak | pass |
| imagewriter_pdf | pass |
| printer_screen_dump | pass |
| printer_sound | pass |
| printer_paper_tray | pass |
| printer_history | pass |
| parallel_cards | pass |
| grappler_card_smoke | pass |
| grappler_printer_state | pass |
| iic_printer_port | pass |
| ssc_acia_smoke | pass |
| adt_speediboot | pass |

All 17 passed.

Guards:
- `check_file_sizes.sh`: passes. ImageWriter.cpp was +16 over its budget; I trimmed `advance()`'s header comment and my own additions until it fit.
- `check_includes.sh`: clean.
- `check_doc_refs.sh`: 0 errors.

The eighth follow-up resolved the ImageWriter II hex-dump separator and line width
from an [owner's printout](https://i.sstatic.net/IHpoE.jpg). Each line holds
20 bytes with two blank cells between pairs. The separate self-test printout
question remains open.
