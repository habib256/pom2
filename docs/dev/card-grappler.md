# Grappler+ (Orange Micro)

ROM, printer-type switches, bank switching and the deliberate differences from MAME.

Files: `src/GrapplerCard.h/.cpp`

Catalog key `grappler`, default slot 1. Status register bits, schematic readings and what firmware 3.1 does in each
printer state: [printer-detection § 7](../printer-detection.md#7-grappler).

## ROM

- 4 KB dump, `roms/grappler_plus.bin` (also accepted: `roms/grappler+.bin`, `roms/grappler.bin`). Source:
  markadev/AppleII-RevEng/Orange-Micro-Grappler+.
- The first 256 bytes map at `$CnXX`; the 4 KB appear 2 KB at a time in the shared window `$C800-$CFFF`, where
  Grappler-aware software (AppleWorks "Printer = Grappler+") looks for the fingerprint.
- A wrong-size or missing dump is rejected with a log warning; a synthetic stub of `PrinterCard`'s shape keeps `PR#n`
  working.

**Bank select.** A `$C0nX` write with A0 set (`low4 & 0x01`; the data port is `!(low4 & 3)`) raises `romBankHigh_`
and the window serves the upper 2 KB (`rom_[(offset & 0x7FF) | 0x800]`). Any `$CnXX` **read or write** drops the bank
low. The flag round-trips through a snapshot. **Reset does not clear it**: the U2D flip-flop is not wired to bus RESET.

## Spool

The data port at `$C0(8+s)0` enqueues bytes, masked to 7 bits when the S1:1 MSB switch is ON ([B] Grappler+ manual
p. 1), otherwise verbatim. The UI saves the spool as `.txt`; the ImageWriter renders it as paper.

## The S1 printer type decides the dialect

The most confusing failure mode of this card. S1 bits 2-0 read back at status bits 6-4 and the firmware branches on
them. Captured from the real 4 KB dump, `^I G` (HGR screen dump) on the same picture:

| S1 2-0 | Printer type | Bytes the firmware emits |
|---|---|---|
| 000 | Epson series (MAME's default) | `ESC A <07>` … `ESC K <18><01>` + **binary** graphics |
| 001 | NEC 8023 / C. Itoh 8510 / DMP 85 | `ESC T14` … `ESC S0280` + graphics |
| 101 | Apple Dot Matrix | `ESC T14` … `ESC G0280` + graphics |

POM2's printer is an ImageWriter II, which speaks the C. Itoh dialect: `ESC G nnnn` with **ASCII digit** counts. Fed
the Epson stream it reads `ESC A` as "1/6 in line spacing" (no parameter), `ESC K <18>` as a ribbon colour change,
then prints every graphics byte as a character: 32 sheets of double-width noise, as a real desk with the wrong
switches would. So POM2 **defaults S1 to Apple Dot Matrix (101)**, not MAME's Epson. The switch is *Card emulates* in
the ImageWriter panel's *Printer settings* (setting `grappler_printer_type`), with a warning for a dialect this
printer does not speak.

[B] The Grappler+ manual (scan of an original, p. 1, page image) prints types 0, 1, 3 and 4 as above and in
`GrapplerCard.h`; it calls type 2 "Centronics 739-1" and lists no type 5-7. The Rev. 12/83 manual (p. 2, page image)
has types 0-6 as POM2 does: 2 is Star Gemini, 5 Apple Dot Matrix, 6 Okidata 84 without Step II graphics.

## The printer's side of the cable

- **BUSY/ACK**: the firmware's per-byte loop spins on the ACK bit, so the host printer's input-buffer state throttles
  a printing guest (docs/dev/printer-imagewriter.md § ImageWriter printer: where it sits and who feeds it).
- **SELECT, PAPER EMPTY, "no printer at all"**: `setOnline` / `setPaperOut` / `setPrinterConnected` (status bits
  1/2/3), from `--printer-port N:online=…,paper=…,printer=…` or `POST /printer-port`. A byte strobed while the printer
  cannot take it is held and delivered, with its ACK, when it can.

## Checked against MAME

[D] MAME `bus/a2bus/grappler.cpp` @ mame0289; line ranges are cited at every ported block in the .cpp.

| Behaviour | MAME lines |
|---|---|
| status byte layout | `read_c0nx:699-708` |
| register decode, A1 before A2 for the IRQ | base `write_c0nx:547-575`, overlay `:711-744` |
| `$CnXX` read: bank drop + ACK-gated A6 mask | `read_cnxx:578-583` |
| `$CnXX` write, a bus conflict, also drops the bank (`slotRomWrite`) | `write_cnxx:586-591` |
| `$C800` banking | `read_c800:123-126`, `set_rom_bank:160-165` |
| S1 DIPs | `INPUT_PORTS:498-512` |
| reset touches only the ACK latch and the IRQ flip-flop | `reset_from_bus:536-539`, `device_reset:777-787` |

Deliberate divergences:

- The 7-clock /STROBE pulse timer (`:795-808`, `:839-849`) collapses to instant: the synthetic printer consumes at
  latch time and nothing observes it.
- MAME's edge-driven IRQ flip-flop is the equivalent level `ack && !disable`.
- `ackEffective()` (ACK gated by host BUSY) is POM2's back-pressure model; MAME reads a live centronics /ACK line POM2
  has no equivalent of.

## Tests

- `grappler_card_smoke`: stub fingerprint, data-port spool, ROM size gate, both banks distinguishable, reset keeps the
  bank, `$CnXX` write drops it, S1 type/MSB switches, BUSY→ACK handshake.
- `grappler_printer_state`: the cable states.
