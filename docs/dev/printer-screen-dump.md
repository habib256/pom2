# Screen dump (`PrinterScreenDump`)

How "print what is on screen" becomes a period driver's dot-matrix byte stream, per printer family.

Files: `src/PrinterScreenDump.h/.cpp`

Ported from the design in mikedaley/web-a2e's `src/js/printer/screen-dump.js` (MIT). The dump only queues printer
commands through `ImageWriter::queueBytes`; the parser prints eight vertical dots per column byte, with the same ribbon,
pacing, paper and PDF output as a guest print job.

| | ImageWriter / DMP | 8510A / NEC | Epson FX-80 |
|---|---|---|---|
| Graphics command | `ESC G` | `ESC S` | `ESC *` |
| Column count | 4 ASCII digits | 4 ASCII digits | 2 binary bytes |
| Top-dot bit | bit 0 | bit 0 | bit 7 |
| Band feed | `ESC T 16` | `ESC T 16` | `ESC 3 24` |
| Pitch commands | n/E/p/P | N/E/Q/P | |
| Their dpi | 72/96/144/160 | 80/96/136/160 | |

- The `ESC K` (MX-class) heads feed a band with `ESC A 8`.
- The C. Itoh bands end with `US '1'`, not CR LF.
- Both the aspect calculation and the command stream use the first pitch that fits eight inches.
- [B] 8510A / NEC pitches: the [8510A manual, §§7-10–11](https://archive.org/details/bitsavers_citohprint45HCItoh8510UserManualFeb1982_12825996)
  and the [NEC Apple supplement, §§2.2, 2.6](https://archive.org/details/pc-8023-a-c-printer-users-manual-for-apple-users).
  Their one-time proportional gaps use ASCII digits 1–6 on the 8510A and binary bytes 01–06 on NEC.

**Guest state is given back:**

- The guest's pitch and spacing are restored. Zero is a valid spacing on the 8510A and NEC; the DMP ignores `ESC T00`
  ([B] its 1983 manual p. 45, page image; its 1982 card gives 00-99 without a word on 00). Only an unspecified spacing
  (−1) requests the default in normal use.
- Under a guest's `ESC r` the dump sends `ESC f` and gives `ESC r` back.
- With a guest left margin it sends `ESC L000` and a CR, and gives the margin back after the pitch.

**Auto-invert** picks polarity from lit density: the screen is light-on-dark and paper the reverse, so a text screen
dumped without inverting floods the sheet.

Test: `printer_screen_dump`. Its central assertion is a **round trip**: build the stream from a known framebuffer, run
it back through `ImageWriter`, check the picture comes out. Scanner and parser are pinned against each other.
