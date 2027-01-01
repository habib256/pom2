# ImageWriter: pacing, backlog and BUSY

How fast does the printer print, in whose time, and when does it hold the guest?

Files: `src/PrinterMechanism.*`, `ImageWriter.h/.cpp`, `PrinterCoordinator.cpp`, `MainWindow_Printer.cpp`

## Machine time

Cards hand bytes over at bus speed (a `PRINT` loop spools a page in a millisecond of
emulated time), so `queueBytes()` parks them in the printer's input buffer and
`advance(cycles)` releases them at the rate the head can lay them down, in the
MACHINE's time (docs/dev/clock-threading.md § Clock, worker thread and clock sources, the host-pacing law): at x2 a page prints
twice as fast, in slow motion it crawls, paused the head and the paper stop. An
accelerator changes nothing: the printer is a peripheral, not the 6502. A head paced in
host time would let a program tell x2 from x1 through the BUSY / ACK handshake.

- **Who advances it.** The CPU thread, after every slice
  (`EmulationController::runCpuSlice`), by BEAM cycles (`Memory::videoNow`, the
  crystal: 1 022 727 or 1 015 625 Hz), with `stateMutex` held, then the mechanism's own
  lock. **The UI never takes the machine's lock while holding the printer's** (the
  Grappler's printer-type switch is applied after the panel).
- **`advance` is associative**: integer credit, no cap, no per-call budget. Cutting the
  machine's time differently (the host's pacing, a slice end that found the UI holding
  the lock and skipped) changes nothing in what is printed by a given emulated cycle.
- **Every printer card's strobe hands its byte over inside the access that made it**
  (`SlotBus::syncPrinter`, with the count it spooled: a new source's first drain adopts
  only what came BEFORE, wherever that first drain falls). With the handshake on, every
  status read brings the mechanism to that instruction first: the Grappler+, the 1981
  Grappler and the PIC.
- **While BUSY is held** the mechanism names the beam cycle where the head can take its
  next unit (`cyclesUntilNextUnit`): the slice ends there and BUSY drops on the first
  instruction boundary at or after it, the Grappler+'s /ACK interrupt included.

Pinned by `pacing_invisible` (the handshake at x1, x2, x0.5, 10 %, x4, and nothing
moving while paused) and `host_pacing_law` (associativity).

## Speeds

[B] *ImageWriter II Owner's Manual* Table C-1 p. 84, page image: **250 cps draft**, 180
correspondence, **45 cps NLQ**, each "@ 10 cpi", so the carriage crosses `cps/10` inches
per second. **The rate is the face that fires** (`effectiveQuality()`, after the
[substitutions](printer-imagewriter-fonts-dots.md#character-roms)), halved in bold ("The
printer runs at half speed during boldface printing", TR p. 52; p. 107 for graphics).

| `byteCost()` of | Is |
|---|---|
| A character | `1/cps` |
| A bit-image byte | One dot column at the active density on a unidirectional (half-rate, [F]) pass at the draft carriage |
| `CR` | A direction change ([F] 0.02 s); the full return slew when NLQ fires ([F] that NLQ is unidirectional is not in the manual) or after `ESC >` ("Unidirectional printing", [B] TR pp. 63-64, Table 5-5; `ESC <` and a reset go back to bidirectional, pinned by `imagewriter_paper`) |
| `LF` | `lineSpacing / 4 ips` of paper transport ("Max. 24 lps @ 6 lpi", the same table and TR p. 184); 10/6 ips on the ImageWriter I, the DMP, the 8510A and the NEC ([B] their manuals: 10 lines a second) |
| `FF` | The paper to the next top of form |
| Escape bytes, other control codes | One cycle of the timebase: they land in a register, not on paper, and the cycle keeps a flood of them (`ESC V 9999` past the margin) from being unbounded work at one instant |

The NLQ return slew runs at the draft carriage (the head returns without printing);
charged at 45 cps it would double an NLQ page.

Host setting `imagewriter_speed`: 0 "Instant" (prints as bytes arrive; sheets still take
an eject's time), 1 "Real speed" (default, the font sets it), 2 "Slow motion (x 0.18)".
Up to v1.3.1, 2 meant a flat 45 cps, so a stored 2 is **migrated once to 1** at load
(`imagewriter_speed_by_font` marks a file already written by the new meaning,
`MainWindow_Printer.cpp`). The panel's "Printing — line n, about t s left" is
`estimatedSecondsLeft` ([F] at the face in use).

## No byte may ever be unaffordable

A unit that can never be paid for stalls the queue forever, keeps BUSY asserted and hangs
the guest in its firmware ACK loop. So there is no credit cap (a paused machine banks
nothing) and no watchdog, and every unit's price is bounded by `kMaxUnitSeconds` (60 s;
`ESC H 9999` + FF is 69.4 in of paper, ~17 s of honest transport). A Letter form feed
is seconds of transport, more than a flat 1 s cap would ever bank. Pinned by
`imagewriter_smoke` (`testNoUnaffordableByte`, `testCommandBoundsAndTabs` case 6).

## Backlog

| Threshold | Effect |
|---|---|
| `kMaxBacklog` (1 MiB) | `catchUp_` arms: the mechanism runs flat out at a bounded RATE, `kCatchUpBytes` (16 KiB) **and** `kCatchUpSheets` (4) per 60th of a second of machine time |
| `kHardBacklog` (4 MiB) | The oldest input is dropped and counted in `droppedInputBytes()`, as the page stack and the SSC tap spool do: truncating a printout is bad, freezing the emulator is worse |

- **Catch-up must run over time, never inside `queueBytes()`.** Printing the whole
  backlog synchronously measured 852 ms for plain text and **301 s for a form-feed
  storm, in one frame**.
- Bytes and sheets are priced separately because an eject copies a whole page raster
  (~1.9 MB at Letter/144). They are prices, not per-tick caps, which keeps advancing
  associative. Worst 60th of a second: ~14 ms of work; a 1 MiB backlog clears in about a
  second at x1.
- It stays armed until the queue is *empty*, not merely back under the threshold:
  stopping there would hand ~512 KiB back to the 250 cps model, half an hour of wall clock.

Pinned by `testBoundedCatchUp`.

## BUSY holds the guest (opt-in)

A stock ImageWriter II buffers `kInputBufferBytes` (2 KB) and then stops acknowledging.
`PrinterCoordinator` pushes that state to the card with
`GrapplerCard::setPrinterBusy()`, and `ackEffective()` folds it into the status byte's
bit 0. That is the bit the genuine Grappler+ firmware spins on, **not** BUSY (bit 3):

```
$CD89  JSR $CDE1      ; read $C08n status
$CD8C  AND #$02       ; SELECT? no → give up
$CD93  AND #$01       ; ACK latch
$CD95  BEQ $CD89      ; spin until the printer acknowledges
```

`MainWindow::printerBackPressure` gates it, **default off** (`imagewriter_backpressure`).
It is faithful (5.2 s for Print Shop's 5 KB test page, minutes for a full card), but an
emulator that stops answering for minutes is indistinguishable from a hang, and the
printout paces itself identically either way. The status bar shows any print in progress,
and `(Apple II waiting)` when the handshake is holding the guest.

- The parallel cards keep BUSY = "the 2 KB buffer is full" with no hysteresis: the
  ImageWriter II has no parallel interface, so no Apple document gives one ([F]: POM2's
  own stand-in for a Centronics printer behind a Grappler+ or PIC).
- The synthetic `PrinterCard`'s ROM never polls (its handler is `STA`/`RTS`), so it is
  not throttled; its queue drains at printer speed.
- Serial printers: [serial](printer-imagewriter-serial.md).
