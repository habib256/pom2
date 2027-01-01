# CCS 7710 serial card

What the card's 6850 reports, and what its firmware page (CCS's PROMs or POM2's own) must do.

Files: `src/Ccs7710Card.h`, `src/Ccs7710Card.cpp`, `src/PrinterCoordinator.h`

Catalog `ccs7710`, any slot. California Computer Systems' Model 7710: a Motorola 6850 ACIA
decoded on A0 alone across $C0n0-$C0nF ([D] MAME `ccs7710.cpp:88-96` @ mame0289): even =
control/status, odd = data, the $C0nE/$C0nF the [SoftCard II](card-softcard2.md) CP/M BIOS uses.

## ACIA

| Bit | Behaviour |
|---|---|
| RDRF, OVRN | per the MC6850 sheet |
| TDRE | always set outside master reset (the line is infinitely fast), clear in it (the sheet's "clears the status register", and MAME's `6850acia` `status_r`, `6850acia.cpp:156-174` @ mame0289) |
| /DCD, /CTS | low: a peripheral on the cable. Not modelled: with nothing on the DB-25 the fail-safe 75154 receivers read both high and the card does not send ([B] CCS 7710A manual pp. 3-14 and 4-2) |
| IRQ | from CR7 (receive) and CR6:5 = 01 (transmit) |
| CR1:0 = 11 | master reset, the power-up state |

- [B] [Motorola MC6850 pp. 6–8](../audits/sources-research-2026-12-28/decisions.md#ccs-7710-receive-word-length)
  specifies D7 clear in all four seven-bit receive formats. The card applies CR4 when each queued
  character enters the receive register.
- What it sends goes to a spool the ImageWriter takes
  (`PrinterCoordinator::SourceKind::Serial6850`).

## Firmware

**Reference (LLE, L2, `ccs7710`).** CCS's two 256×4 PROMs (`7710-03h.u5`/`l.u6`, MAME `ROM_NIBBLE`:
each holds one nibble of every byte) load from `roms/ccs7710_03h.u5` + `roms/ccs7710_03l.u6` and
execute. RetroBIOS has no `ccs7710` set; they are catalogued from POM2's own ROM archive ("CCS 7710-03
(POM2 archive only)", `RomMissingEffect::Degraded`).

**POM2's page (H1, `ccs7710_pom2`)** serves a tree without them, or `ccs7710_firmware` = "pom2" (the
panel's switch, a restart). Written from the 7710-03's disassembly (its comment block is the
behavioural spec):

- **ID** kept byte for byte: `BIT $FF58 / BVS / CLC / BCS / [SEC] / CLV`. `$Cn05` is the output entry,
  the `$38` at `$Cn07` is a SEC and the input entry.
- **First call** master-resets the 6850 (`$A3`), keeps its mode `$51` in `$07F8+n`, the case mask `$20`
  in `$06F8+n`, and moves CSW to `$Cn05` or KSW to `$Cn07`.
- **Output** sends the byte as it is (8 bits) and echoes it through COUT1 unless `$06F8` bit 7.
- **Input** shows the character under the cursor flashing and steps RNDL while it waits, drops typed keys
  except Ctrl-A, raises RTS on a byte, sets bit 7, restarts on Ctrl-R, drops line feeds.
- **Commands**: Ctrl-T from the line, or Ctrl-A + a key. Ctrl-X ends terminal mode and calls SETKBD; Ctrl-S
  sends a break (control `$70`); Ctrl-F / Ctrl-H full / half duplex; anything else terminal mode, where
  received text is displayed (lower case through the mask) and typed keys go out.
- The PROM's quirk is kept: `$06F8` is shifted right on every entry and back only after an output call.
- Its loop timing, and so the number of RNDL steps while input waits, is not the PROM's.

## Tests

`ccs7710_card` runs the same ][+ sessions on both pages (PR#1 / PRINT / PR#0, then IN#1 taking Applesoft
lines off the line; and a terminal session: cursor, Ctrl-R, Ctrl-T, typed keys, Ctrl-A Ctrl-F / S / H / X,
keyboard back) and requires the same bytes sent, screens and 6850 control at every checkpoint (negative
controls: echo off, case mask off). `softcard2_card` pins the CP/M side (type 3 in the slot scan; ^P sends
DIR to the 6850).
