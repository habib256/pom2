# Super Serial Card: ACIA, firmware, switches, line interrupts

How do the 6551 registers, the slot ROM, the DIP switches and the DCD/DSR/CTS lines of the Super Serial Card (and of the //c's built-in ports) behave?

Files: `src/SuperSerialCard.h`, `src/SuperSerialCard.cpp`, `src/SuperSerialCard_Lines.cpp`, `src/SlotCardFactory.cpp` (`loadSuperSerialFirmware`)

Telnet, keyboard bridge, sessions, modem: [card-super-serial-transport.md](card-super-serial-transport.md). The cable at
the far end (`setCable`, `ssc_cable_slotN`), the raw DIP banks and what a detection routine may read without side effects:
[printer-detection.md](../printer-detection.md) §§ 4-6.
`$C800` release: [slot-c800-release.md](slot-c800-release.md). Addresses below are for slot 2. Audits:
[a2ssc](../archive/parite-a2ssc-2026-11-01.md), [mos6551](../archive/parite-mos6551-2026-11-01.md).

The Apple manual cited below is on archive.org: `a2_Super_Serial_Card_installation_and_operating_Manual` (text layer;
pp. 46-47, Table A-7 p. 54).

## Registers (`$C0A8-$C0AB` in slot 2: data / status / command / control)

| Item | Behaviour |
|---|---|
| `$C0A8` read | the RDR, a latch: the last byte received, `$00` after a hardware reset (the only thing that zeroes `rdrLatch_`). MAME's `read_rdr` returns `m_rdr` unconditionally too |
| Status bit 3 | RDRF (RX queue) |
| Status bit 4 | TDRE: set unless CTS is inactive and a byte is held in TDR, or a connected peer paced at the programmed rate has filled the 4 KB transmit ring |
| Status bits 5/6 | DCD/DSR, active-low (set when the line is inactive); `deviceAttached()` = telnet peer or armed printer tap |
| IRQ release | an RDR read does not release the IRQ, only a status read does (MEMORY-004; MAME's `read_rdr` does not call `update_irq()`) |
| `$C0n2` bit 0 | CTS, the pin: [B] "Clear To Send (CTS) is true (−) when 0", through the 74LS365 at 3B (Tables 4-5, A-7). Not a stored DSW2 bit |
| Buffers | two **74LS365** (2B, 3B) [B] |
| Control code 0 | [B] "`$0` = 16 times external clock": on this card the 1.8432 MHz crystal, so **115,200** |

115,200 is [B] for the arithmetic and [C] for the use: ADTPro @ 3580637b53fa programs `$10` for it
(`src/client/prodos/serial/ssc.asm:130`, `BPSCTRL: .byte $1F,$10`). The manual lists fifteen rates and calls the
external clock "not supported": it is what the silicon does, not what Apple documented.

**Transmit interrupt** (`IRQ_TDRE`). Command `$05` (bits 3-2 = 01) arms it; a driver may sleep on it. With nothing to send, TDRE re-interrupts once per
character time ([B] R6551 fig. 7), but not while TDRE reads 0 behind a paced peer's full ring. The frame is as
programmed: start, data, parity and stop bits. The stop-bit bit gives 2 stop bits, except 1 at 8 data bits with parity
and 1½ at 5 data bits without: [B] MOS 6551 Fig. 6 p. 7, [B] Rockwell R6551 p. 2 (the W65C51N has no parity and cannot
decide those cases).

**Clock.** Character times count CPU cycles at the MACHINE clock (`setMachineCpuClock`), never the paced clock, or a
9600-baud line would tick at 4800 in the guest's own time at x2 (docs/dev/clock-threading.md § Clock, worker thread and clock sources; `host_pacing_law`). Bytes
leaving over the socket keep their wall-clock credit (`drainTransportTx`): the far end is the real world.

**Receive framing.** `receiveDataMask()` masks the RDR to `wordLength_`; `evaluateRxFraming()` checks odd and even
parity (mark and space disable the receive check) and raises `SR_PARITY_ERROR`.

**Echo needs DTR**: `echoLoopback = echoMode_ && dtrAsserted_` (`deliverRxBytesLocked`); upstream gates the echo path
on `!m_dtr`, and the TDR path honours DTR too.

**Reset.** Ctrl-Reset clears the receive ring; the transmit ring survives it (each byte in it has left the 6551 as far
as the guest can tell) and only a power cycle clears it.

### Three departures kept, all in the receiver

`SuperSerialCard.h` has the reasons and what would settle them.

1. It receives with DTR off; [B] SSC manual p. 54 (page image): on the card DTR off disables the receiver.
   `testEchoRequiresDtr` pins it deliberately for the `IN#2` console.
2. It receives with DCD off.
3. Its depth. The 6551 "single-buffers data transfers" (p. 47) and a byte arriving before the last was read sets
   OVERRUN and is lost (glossary). POM2 queues 4 KB on the host side and raises overrun only when that overflows,
   losing the bytes that arrive then and keeping the queued ones ([B] SSC manual 1981 p. 116, page image: "subsequent
   characters are lost"). A TCP peer delivers a screenful in one segment, and RTS/DTR, the wires a real card uses to
   hold a sender off, are not modelled toward the peer.

**Declined**: BREAK and the RTS line-condition modes. Both are conditions of a physical line; a TCP stream cannot carry
a break or a modem-control transition, and inventing one would be a POM2 protocol, not a 6551.

## Firmware

**Apple's EPROM 341-0065-A** (`roms/ssc_341-0065-a.bin`, 2 KB, CRC `b7539d4c`: MAME `a2ssc.cpp:88-91 @ mame0289`,
byte-identical to AppleWin's `SSC.rom`; RetroBIOS serves it inside MAME's `a2ssc.zip`). Map as MAME's: `$Cn00` is the
dump's last page, `$C800-$CFFF` the whole 2 KB (`read_cnxx` / `read_c800`, `a2ssc.cpp:354-379 @ mame0289`).
`SlotCardFactory::loadSuperSerialFirmware` finds it. A **//c never gets it**: its two ports are this card with no card
around it (`setBuiltInPort`), driven by the system ROM.

**In communications mode it waits** for `status & $70 == $10` (`$CAF5-$CAFE`: `LDA STREG,Y` at `$CAF7`), transmitter
empty **and** DSR and DCD active, before every byte. With no telnet peer on the `auto` cable (and the modem lines not
tied) `PR#2` therefore waits: the model of a cabled device that is switched off. It is **not** what a card with nothing
plugged in does: [B] the SSC's 15 kΩ pull-ups (manual p. 48, schematic R6/R2/R5) hold those lines active, so
`cable=none` prints into the void and returns. Printer mode is unaffected while the tap is on.

**Hand-assembled ROM** (used when the EPROM is absent; it checks TDRE alone), `$C200-$C2FF`:

| Offset | Content |
|---|---|
| `$Cn05=$38`, `$Cn07=$18`, `$Cn0B=$01`, `$Cn0C=$31` | autodetect bytes |
| `$Cn00` | jumps over them to the dispatcher at `$Cn11`, which tells PR# from IN# by CSW |
| `$Cn0D-$Cn10` | **Pascal 1.1 ID block** (NOT `$CnFB-$CnFF`): offsets of PINIT/PREAD/PWRITE/PSTATUS. Layout and calling convention per the real SSC ROM (6502disassembly.com/a2-rom/SSC). `ssc_acia_smoke::testPascalIdBlock` |
| `$Cn28` | PR# bind: hooks CSWL/CSWH (`$36/$37`) → `$C2B0` |
| `$Cn50` | IN# bind: hooks KSWL/KSWH (`$38/$39`) → `$C2E0` (load + ORA #$80) |

Both binds program cmd=`$0B` first.

## Switches

**SW1:5-6, the mode**, read at `$C0n1` (DSW1 bits `$03`; `a2ssc.cpp:118-122 @ mame0289`): `$00` communications, `$01`
SIC P8, `$02` printer, `$03` SIC P8A. `setMode` sets them and rewrites DSW2 with them, because printer mode re-purposes
three of its switches (`a2ssc.cpp:128-144 @ mame0289`: SW2:2 becomes "delay after CR", SW2:3-4 the line width): 8N1 in
communications mode, 80 columns and no CR delay in printer mode.

- The mode (Super Serial panel, "Mode"; `--printer-port N:mode=…`) defaults to printer in slot 1, communications
  elsewhere. Both banks are saved whole as `ssc_dsw1_slotN` / `ssc_dsw2_slotN`.
- **Printer mode arms the printer tap by default**, in any slot, and changing the mode in the panel sets the tap to
  match. The tap stays its own tick (`ssc_printer_tap_slotN` still wins at restore).
- **DSW1 defaults to `$FC`** (`lastDip1`; communications mode, printer mode sets bits 0-1): the 19200 the panel claims.
  `$A8` would decode as 2400.
- **SW2-6, the interrupt switch, is its own port** (`irqSwitchOn_`, `setIrqDipEnabled`), not a bit of the memory-mapped
  DSW2: bit `$20` there is **Data Bits** (SW2:2) upstream (MAME `bus/a2bus/a2ssc.cpp`). POM2 ships it **on**, where
  MAME's DIP default is off and [B] Apple's SSC manual p. 24 (page image) says "set SW2-6 OFF": a shipped-default
  policy, documented at `irqSwitchOn_`.

## DCD/DSR interrupts: the rule depends on the part

| Source | A DCD/DSR edge interrupts when |
|---|---|
| [B] WDC W65C51N datasheet p. 10; Rockwell R65C51 (1987 databook p. 1-99, page image), both CMOS | "unless bit 1 of the Command Register (IRD) is set to a 1 to disable IRQB" |
| [B] Synertek SY6551, **the part on the SSC** (1981-1982 Data Catalog p. 3-174, page image); GTE G65SC51 (1987 p. 1-59, page image) | only "Command Register Bit 0 = 1" |
| [B] NMOS Rockwell R6551 (1987 databook p. 2-114, page image) | any change; does not mention IRD |
| [B] Apple IIc Technical Reference Manual App. E pp. 338-345 (OCR) | enables them with command `$0F`, IRD set |
| [C] //c ROM 0 | the same: `LDA #$0F / TSB $C09A`, bank 1 `$C5BA`, `$CE30` |
| [D] MAME `mos6551.cpp:534-555 @ mame0289` | `m_dtr` alone |
| [D] CMD's SwiftLink application notes (a card maker on its own 6551) | "will always generate an interrupt when a change of state occurs on either the DCD or DSR line" |

POM2 (`lineEdgeInterruptsLocked`; owner ruling 2026-12-23):

- **A //c's built-in port follows DTR alone**, so Apple's recipe works there. Under ProDOS BASIC on a //c PAL a peer
  that hangs up at `$0B` leaves the machine running, the firmware taking the interrupt.
- **The slot card keeps the masked rule** (DTR asserted **and** IRD clear, `rxIrqEnable_`), **which is not its
  chip's**: with SW2-6 shipped on, DTR alone brings back `RESTART SYSTEM - $01` for a driver with no handler (the
  VDrive driver programs `$0B`, which sets IRD).
- [F] Neither machine's 6551 was measured: a scope on /IRQ while DCD moves, command `$0B`, would settle it.
- A line interrupt already pending survives a programmed reset ([B] SY6551, 1983 Data Book p. 3-184; MAME drops it)
  until the status read.
- The VDrive driver's own IRQ handler is a sound precaution on real hardware.

**DCD and DSR at STATUS.** [B] Rockwell R6551 p. 2-114 and W65C51N p. 10 agree: the first interrupt holds both levels.
STATUS returns that pair, then raises another interrupt if the current pair differs and line interrupts are still
enabled. CTS continues to gate TDRE live. `ssc_acia_smoke` covers a connection that ends before the guest polls, a
changed pair across rewind and a return to the same levels. The
[keyboard tests](../audits/sources-research-2026-12-28/decisions.md#serial-status-and-keyboard) acknowledge the IOU and
ACIA in either order.

## A //c port's lines and its keyboard interrupt

[B] Schematic 050-0093-A sheet 4/5 and the Technical Reference, Second Edition, pp. 410 and 415 (page images):

| Line | On a //c |
|---|---|
| CTS* | grounded |
| DCD* | connector pin 5 behind a 15K pull-up to +12V: **active with nothing plugged** |
| DSR* | not on the connector: EXTINT* (port 1, idle inactive), KSTRB (port 2, idle active) |
| connector's DTR | the 6551's **RTS***, so command bits 3-2 going to 00 is what hangs up |

Idle status: `$50` on port 1, `$10` on port 2 (`inputLinesLocked`). A host line that waits for a caller is the
exception, a modem without carrier: DCD inactive.

A key press (`Keyboard::strobeCount`, no auto-repeat) while port 2's command bit 0 is 1 holds DSR inactive until the
status is read and interrupts, and the read interrupts once more, the strobe's end (`keyStrobe`): Apple's type-ahead
(1986 manual, App. E) runs on it. With DTR off nothing shows.

## Tests

| Test | Covers |
|---|---|
| `ssc_acia_smoke` | registers, framing, echo, line interrupts, `testDipSwitch2CarriesCts`, `testC800LatchFollowsTheManual`, `testControlRegBaud`, `testPascalIdBlock` |
| `ssc_firmware` | EPROM map, size gate, switches, factory, a //e running `PR#2` through the EPROM in both modes |
| `serial_panel_boundary` | the Super Serial panel: the mode switches, and a command carries its slot and is dropped when that card is gone |
| `iic_printer_port` | //c lines and keyboard interrupt with the 16K, 32K and //c Plus ROMs |
| `host_pacing_law` | character times under host pacing |
