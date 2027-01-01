# ImageWriter on a serial cable

What does the printer answer over an SSC or the //c printer port, and how do its bytes reach the paper?

Files: `src/ImageWriterSerialLink.h`, `PrinterMechanism.*`, `PrinterCoordinator.cpp` (`serialLinkLocked`), `SuperSerialCard.*`

## The cable talks back

The ImageWriter II is a SERIAL printer. `ImageWriterSerialLink.h` is its side of the
cable, driven by `PrinterMechanism` in the machine's time and delivered by
`PrinterCoordinator::serialLinkLocked`.

- **DTR** ([B] TR p. 193, page image): busy when the 2 KB input buffer has "room left for
  less than 30 characters", ready again "when there is room for at least 100", false
  while deselected. It lands where Apple's cable puts it, the printer's DTR
  (mini-circular pin 1) to the computer's DSR and DCD, "Connect together at DB25" (TR
  Table E-3 p. 189): `SuperSerialCard::setPrinterDtr` drops DCD + DSR on a card and DCD
  on a //c port (only DCD is on its connector), under `Cable::Auto` with the tap armed
  and under `Cable::PrinterReady`. The Apple firmware's `$CAF5` wait then holds the
  guest. The card syncs the mechanism on every status read, so the line changes at the
  instruction that reads it.
- **XON / XOFF** when DIP SW2-3 selects it (`ImageWriter::setSerialProtocol`): DTR stays
  true, XOFF below 266 free (once), XON at 337 free, at power-on and on selection, XOFF
  on deselection (p. 193). They arrive in the 6551's receiver one character time apart at
  the programmed rate, in machine cycles (`SuperSerialCard::queuePrinterReply`).
- **`ESC ?`** answers "IW10", plus "C" with the four-colour ribbon (p. 89; never "F": no
  SheetFeeder), then a CR: the ROM builds the string with a `$0D` before the NUL that
  stops its sender (IW II ROM `$2198`, iw2analysis @ d05862c0). Always, whatever the
  handshake setting. A parallel card has no return path: the answer is dropped.

The buffer thresholds and XON / XOFF follow the same opt-in as
[BUSY](printer-imagewriter-pacing.md#busy-holds-the-guest-opt-in)
(`imagewriter_backpressure`); off, the line idles ready and nothing a program reads
changes. "The excess data is lost" (p. 193) is NOT modelled: a program that ignores the
handshake loses nothing. Pinned by `imagewriter_serial`.

**The handshake checkbox follows the card.** The mechanism publishes what it sees at the
cable (`ImageWriter::CableView`: fed, honours the handshake, serial, on, the Apple II held
now), and the panel offers "Make the Apple II wait for the printer" for every card that
honours it (the Grappler+, the parallel cards, an SSC printer, the //c printer port)
through `ImageWriter_ImGui::setHandshakeControl` (`MainWindow_Printer.cpp`). "The Apple II
is waiting" comes from `CableView::held`, not from the queue's length: the DTR drops at
2019 bytes queued, so "more than 2048" would never fire.

**After POM2's ADTPro server ran on a printer port**, `SuperSerialCard::setTransport`
hands the printer side back. The server's start turns the tap off, cables a null modem
and (on a card) selects communications mode, so the card saves tap, cable and mode when a
server transport (`isVsDrive`) arrives and restores them when an ordinary one replaces
it; restoring only the transport would leave PR#1 cut off from the ImageWriter. Pinned by
`imagewriter_serial`.

## Super Serial Card feed

`SuperSerialCard::setPrinterTap(true)` mirrors every byte the ACIA accepts for transmit
(past the DTR gate: a byte the transmitter drops never reaches the paper) into a spool
with the `drainSpoolFrom` shape of the parallel cards. It is the lowest-ranked
[source](printer-imagewriter.md#six-possible-feeds-one-printer): a IIe with both keeps
parallel routing.

- The tap defaults ON for a card in printer mode (on a //c, for slot 1, the port it
  hard-wires to the printer: a stock //c prints via `PR#1` with zero configuration).
  Persisted per slot as `ssc_printer_tap_slotN`.
- POM2's synthetic SSC ROM programs cmd=$0B first in its PR#n/IN#n entries, like the real
  firmware's DIP-switch init. Without it a plain `PR#n : PRINT` writes the TDR with DTR
  de-asserted and the 6551 (correctly, MAME `mos6551.cpp:384-388, 701 @ mame0289`)
  drops every byte.
- The spool is capped at 1 MiB and trims its oldest half when the host falls behind. The
  drain cursor speaks absolute offsets (`printerSpoolBase_ + index`), so trimming never
  desynchronises the consumer. It **warns once per session** when it fires: half a
  megabyte out of the middle of a printout is otherwise silent data loss.

## An armed tap is a device on the pins

On a //c, `$C100` is *internal* ROM: `PR#1` runs the machine's own printer-port firmware,
not the card's synthetic ROM, and it spins until `status & (DCD|TDRE)` reads "carrier
present, transmitter empty". DCD/DSR are active-low *device-present* pins, **inactive when
nothing is attached** (MAME `mos6551.cpp:37-39 @ mame0289` inits `m_dsr(1),
m_dcd(1)`; AppleWin `SerialComms.cpp:818-819, 862-863` @ d3c98bae returns
`ST_DSR|ST_DCD`). An ImageWriter cabled to the port *is* a DCE sitting there, with no
carrier to acquire, so the pins answer to `deviceAttached()` (= telnet peer **or** armed
printer tap). Answering from the telnet connection alone wedges `PR#1` inside the firmware
on all three //c profiles, with no workaround (nothing else is pluggable on a machine with
no slots).

Pinned by `iic_printer_port`: the DCD/DSR device-present contract, the firmware's status
wait-loop shape, and a real DOS 3.3 boot where `PR#1` + `PRINT` land bytes in the spool on
all three //c ROMs (ROM/disk gated: skips when the user-provided media is absent).
`ssc_acia_smoke` alone cannot catch a //c hang: it drives the tap through the *card's*
synthetic `PR#n` ROM, which only checks TDRE and is blind to DCD.
