# Bug hunt of 2026-12-30, seventh round

Ten passes before the 1.3.5 release: one on the day's own corrections, the others on the areas the
[sixth round](bug-hunt-2026-12-30-round6.md) had not read. Every defect was checked in the code before it was changed.

## Defects corrected

| Where | What was wrong | Source | Pinned by |
|---|---|---|---|
| WOZ, flux images | One whose INFO points beside its FLUX map, or that has lost it, mounted blank **and writable**: a format would have been saved over the capture | [B] WOZ 2.1 reference, FLUX; reproduced | `woz_writeback_smoke` |
| `pom2_disk recover` | It dropped a readable last track when only its padding was missing, called an image healthy that mounted read-only, and wrote a blank one when the FLUX map was lost | Reproduced | `woz_recover` |
| DOS 3.3 to ProDOS | An Applesoft program saved from `$4001` was given the address `$0801`: `LIST` stopped at its first line under ProDOS | [C] DOS 3.3 and BASIC.SYSTEM run | `host_file_import` |
| Disk Commander | Editing a sparse ProDOS file wrote its holes out | [B] ProDOS 8 Technical Note #30 | By reading |
| A2R | An absurd loop point took hundreds of megabytes | Reproduced | By reading |
| ImageWriter I | **A defect of the sixth round**: on paper narrower than its 8-inch line a full-width picture was cut in two | Reproduced | `imagewriter_residue` |
| ImageWriter I | A bad digit did not end a count, `ESC s` before `ESC p` was lost, two backspaces overprinted twice, a second BOF refused a format | [C] its ROM; [B] manual Part I pp. 44-45 | `imagewriter_residue` |
| Hayes modem | **A defect the sixth round uncovered**: `AT&C1` printed by Applesoft answered OK and left carrier on | Reproduced | `ssc_keyboard_bridge` |
| Built-in network | A name the hosts file blocks was still asked of the server for IPv6 | Reproduced | `builtin_nat` |
| Epson heads, Diablo 630 | One line lost per form by rounding: `ESC N 12` left 53 lines, not 54 | [B] Graftrax-Plus manual ch. 8 (OCR) | `imagewriter_escape` |
| Epson heads | With the skip off, a line that did not fit jumped to the next form: a gap in continuous graphics | [B] FX vol. 1 p. 111, vol. 2 p. 276; no printout seen | `imagewriter_escape` |
| WOZ | Tracks far apart that share one record: a write to one changed the others. Such an image is now read-only; the [eighth round](bug-hunt-2026-12-30-round8.md) kept wide tracks out of the rule | Reproduced | `woz_writeback_smoke` |
| Sound II | A phoneme was charged for the store that starts it, 4 or 5 cycles, unlike on the Phasor | [E] the two cards disagreed | `mockingboard_sync_smoke` |
| MX-80 Type II | It took 32 tab stops, and tabs in enlarged text; the head has 12, and none | [B] its manual p. 58 | `imagewriter_escape` |
| Drive sounds | Up to 78 ms of silence between the motor's start and its whirr; a muted drive played its old sounds when unmuted | Measured | `floppy_sound_smoke` |
| ThunderClock | A session or a rewind lost the clock chip's TEST mode | [B] NEC data book pp. 797-798 | `clock_card_smoke` |
| Videoterm, UltraTerm | With R1 above R0 the 6845 repeats its first row; POM2 went on | [A] by report, a photo of an HD6845 | `videx_videoterm_render` |

## Grades raised

- [B] The mouse card's 68705P3, on its own manual (cycle table, ports, mask options, timer) instead of its sister's.
- [B] The 6845's register widths; the Videoterm's blanking on access, from the schematic; the //c without `$C040` strobe;
  the RamWorks III's text page in its selected bank, and the video always from bank 0; the TMS5220's level at rest.
- [B] The Grappler+'s printer types 2, 5 and 6, on the manual of December 1983.
- [D] The SSI 263A's parameter table: its author says it was read from photos of the die.

## Corrected downwards

- The 5.25" drive sounds are a Chinon FZ502's, not a Disk II's ([D] MAME).
- That RESET clears the cassette output flip-flop is [F]; the [eighth round](bug-hunt-2026-12-30-round8.md) found that it does not.
- `$C015` on a //c is the mouse's interrupt, not the ROM switch: two comments said otherwise.

## Not changed

- **A `.dsk` in ProDOS order, reformatted as CP/M**, is read in DOS order at the next mount. The bytes are all there, and the
  "Sector order" switch recovers them. Pascal had the same defect: corrected after the eighth round, its volume header now
  gives the order (`SectorOrderSniff.h`), and the user's file is never rewritten in another one.
- The MX-80's backspaces: the Type II deletes a character, the Graftrax-Plus moves one double width a run. Both documented only.

## Unknown

- What a real ImageWriter I does with a full-width picture on narrow paper.
- How long the Videoterm blanks; what one shows with R6 = 0.
- What an empty RamWorks bank reads; `$C071/5/7` on a RamWorks III (still [E]).
- Whether `$70` brings the TMS5220C back to its slowest frame.

## Not covered

Nothing was measured on a machine, and no sound was listened to. Not read: the archive readers under a fuzzer, the CFFA and UniDisk
bodies, the Rockwell 6522 sheets, the UltraTerm, Eve and RVB Graph manuals.
