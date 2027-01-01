# ImageWriter: line feed after CR, and switch A-8

Who feeds the paper on a carriage return, and when does the guest's own switch count?

Files: `src/ImageWriter.h/.cpp`

## Auto-detection (`AutoFeed::Auto`, the default)

Switch A-8 has three right answers and no user should have to guess which:

| Sender | Sends | Printer must |
|---|---|---|
| `PR#n : PRINT` from BASIC | CR only | feed, else the listing overprints one line |
| Any real driver, and the Grappler+ firmware | CR **+** LF | not feed, else everything double-spaces |
| A colour driver (Print Shop) | bare CR **between passes** | not feed: the yellow/cyan/magenta passes must overprint the same line |

`Auto` feeds on CR until it sees the guest send its own LF immediately after
one; that LF is swallowed (one advance, not two) and CR stops feeding for the
rest of the job. An always-feeding printer turns Print Shop's colour passes into
a coloured staircase.

- `On` / `Off` pin the switch (`imagewriter_autolf_mode`; it stands for DIP SW1-8).
- **What re-arms the detector**: a power cycle, and the guest's `ESC c`
  ("initialize printer"), the **only** thing a guest can send that does. Without
  it, one CR+LF driver would latch the whole host session and every later
  `PR#n : LIST` would overprint onto one line. `ESC c` is safe there because
  Print Shop separates its passes with a bare CR and never sends it.
- A bare CR feeds exactly once when A-8 is closed: A-8 and the detector are the
  same switch modelled twice and must not stack (reachable: B-6 opened by
  `ESC Z`, then `ESC D $80`).

Pinned by `imagewriter_smoke` (`testAutoLineFeedDetection`, cases 7 and 8).

## The guest's A-8

`ESC D` / `ESC Z` read their two pattern bytes **8-bit**. [B] TR p. 36: the
printer "automatically changes to 8-bit mode when the escape-sequence command
sent to it uses 8-bit data; for example, the software switch commands".
Table 5-15's `ESC D $80 NUL` (LF after CR) only exists through bit 7, and p. 32
warns that an Applesoft `ESC D` / `ESC Z` (bit 7 on every byte) closes / opens A-8.

**Who obeys it** (owner's decision, 2026-12-09):

| Setting | The guest's A-8 |
|---|---|
| **Auto** | Recorded (`guestA8()`) and shown, **not obeyed**: the host keeps deciding the feed, and a guest LF after a host-fed CR is still swallowed |
| **On / Off** | Acts exactly as on the real printer (a guest LF after a CR the switch fed is a second feed). The panel shows "A-8 changed by the Apple II (ESC D / ESC Z)" beside the setting; choosing a value there takes the switch back |

Why: Auto is POM2's guess standing in for a cable / card / DIP SW1-8 combination
the user never set. Obeying there, Applesoft's documented
`PRINT CHR$(27);"Z";CHR$(7);CHR$(0);` (bit 7 on every byte, so the pattern $87
also opens A-8) would make every later line on an SSC overprint, and `ESC D` on
the //c port would double-space everything until a reset: the failure TR p. 32
warns of, but caused by a guess. With On / Off the user has taken the DIP
switch's place. A Grappler+ that strips bit 7 never carries A-8.

Pinned with byte streams through the SSC, the //c port and the Grappler+ by
`imagewriter_serial` (`testGuestA8Decision`).

## Neighbouring switches

Defaults are Table A-5's: A-5 and A-7 come up closed. A-7 open ("Only CR causes
printing") makes LF and FF act only right after a CR (TR p. 35). A-5 is
soft-select response ([commands](printer-imagewriter-commands.md#dc1-and-dc3)).
B-8 is unused.
