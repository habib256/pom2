# FujiNet card: the guest side

How the FujiNet card takes a SmartPort or ProDOS call from the guest, which calls it answers itself, and what reset, rewind and sessions do.

Files: `src/FujiNetCard.h`, `src/FujiNetCard.cpp`, `src/FujiNetCardFactory.*`, `src/FujiNetLink.h`, `src/MainWindow_FujiNet.cpp`, `src/FujiNet_ImGui.*` · Link, transports, threads, helper: [network-fujinet-link.md](network-fujinet-link.md) · Built-in `N:` and the loopback fence: [network-fujinet-n-device.md](network-fujinet-n-device.md) · Real-peer notes: [network-fujinet-peer-notes.md](network-fujinet-peer-notes.md) · [TNFS media](network-tnfs.md)

[FujiNet](https://fujinet.online/) is an ESP32 peripheral whose headline feature
is the `N:` network device: a TCP/IP stack the guest drives with simple commands
(HTTP(S), TNFS, FTP, SSH, Telnet, a JSON parser). On the Apple II **every**
FujiNet function is a SmartPort unit (disks, `N:`, clock, printer, modem, CP/M),
so POM2 relays one protocol and gets them all.

`FujiNetCard` presents a SmartPort controller and relays device calls to a real
FujiNet, except the optional built-in `N:` (plain HTTP, on by default on the
desktop) and the calls below. Disks, CONFIG and the clock stay peer-backed.

CLI: `--fujinet[=PORT]`, `--fujinet-serial[=DEVICE]`, `--fujinet-slot N`.
Panel: Devices ▸ Network ▸ FujiNet. Design notes: [fujinet_plan.md](../archive/fujinet_plan.md).

## Sources

MAME has no FujiNet device, so there is no [D] MAME port to follow (`FujiNetCard.h` says so).

- FujiNet wiki, *"Apple II SP over SLIP"*, revision of 2025-01-25 = wiki commit
  `21268d5`: normative for framing and the request/response tables.
- The peer: fujinet-firmware `lib/devrelay/`, `lib/bus/iwm/`, `lib/device/iwm/`
  @ tag v1.5.2 = `a42569f` (the build POM2 bundles) and HEAD `3e27b25` of 2026-12-03.
- The FujiNet fork of AppleWin @ `67a5056` (`source/SmartPortOverSlip.cpp`,
  `source/devrelay/**`, `firmware/SPoverSLIP/spoverslip.s`; GPL-2.0-**or-later**,
  so GPLv3-compatible; consulted, not copied).
- Apple IIc Technical Reference ch. 6 and IIgs Firmware Reference ch. 7, for the
  call convention the spec supplements.

## The trap

Both entry points of the synthesised slot ROM reach the same tail: `LDA #$65` (or
`#$66` for ProDOS) / `STA $C0n2` / `CMP #$01` / `RTS`; a `SEC`/`BCS` preamble picks
the magic byte. `deviceSelectWrite` sees the store and does everything on the host:
decode the parameter list out of emulated RAM, **rewrite the return address on the
stack** past the three inline bytes of a SmartPort call, do the round trip, write
the response into RAM, set A/X/Y. `CMP #$01` turns the status byte into the carry
both conventions expect.

- **Trap: the stack index must wrap inside page 1.** The AppleWin fork's `regs.sp`
  is a full `$01xx` address (`mem[regs.sp + 1]`); POM2's `getStackPointer()` is the
  8-bit register, so `0x0100 + ((sp + 1) & 0xFF)` is mandatory. Without the mask a
  call with SP near the bottom of the page writes the fixed-up address to `$0200`
  and leaves the stale one on the stack. Pinned with `SP = $01`.
- **Trap: a buffer inside `$C0xx` is refused.** Marshalling goes through
  `Memory::memRead/memWrite` (mandatory: only the real dispatcher knows whether a
  ProDOS buffer resolves to main or aux RAM), and reading the I/O page toggles soft
  switches: a malformed parameter list would flip video mode or bank state.

## Boot and slot

The ROM reads block 0 of unit 1 to `$0800` and runs it. When that fails during the
autostart slot scan it **continues the scan** (`JMP $FABA`): otherwise a FujiNet in
slot 7 would break booting the Disk II in slot 6 whenever the FujiNet is off.

Slot 7 is the CLI's preferred slot because the //e scans it first: a machine with a
FujiNet attached boots straight into CONFIG. On a fresh install slot 7 holds Le Chat
Mauve; `--fujinet` then takes the highest free slot, never slot 3 on a //e (its
`$C300` is the motherboard's). With none left it is refused:
`--slot 7=empty --fujinet` is the way.

**Not supported: //c-class.** Forced INTCXROM masks all slot ROM. On a real //c the
FujiNet *is* the SmartPort on the disk port, so the right integration hangs the
relay off the on-board `$C500` hole: separate work.

## What the card answers itself

The peer sends NO reply for a bus ID it holds no device for ([C] fujinet-firmware
`lib/bus/iwm/iwm.cpp` :514-540 @ v1.5.2 a42569f; `remapDeviceAddress` @ 3e27b25,
:624-641 @ master 8fde0c2c; FujiNet-PC is that firmware built for a PC), and none to
an INIT once every device has its ID (`handle_init`). Relaying such a call costs a
whole budget under `stateMutex`, and three in a row drop a healthy peer. So:

| Call | Answer | Evidence |
|---|---|---|
| Unit not in a known chain | `$28` NODRIVE, locally | [C] Liron ROM, BMOW `fpga-disk-controller` `disasm.asm` @ 3148876, `.LCCCF`; [B] Apple IIGS Firmware Reference ch. 7 p. 156, OCR. [D] The FujiNet AppleWin fork answers `$01`, `SmartPortOverSlip.cpp:118-125` @ 67a5056 |
| INIT to a known unit | As the walk saw it: `$00`, `$FF` for the last | as above |
| **Unit 0** (the SmartPort itself), always local, as `SmartPortCard` | INIT `$00`; STATUS code `$00` the device count, other codes `$21`; CONTROL codes `$00`/`$01` `$1F`, others `$21`; every other call `$11`; a command past `$09` `$01` | [C] same `disasm.asm`, `.LCC62`-`.LCCCB`; [B] IIgs Firmware Reference ch. 7 p. 117, OCR: "Only Status, Init, and Control calls may be made to unit zero" |
| Standard unit-0 command, wrong caller's count | `$04` BADPCNT, against the Liron table at `$CDE3` (`FujiNetCard` and `SmartPortCard`) | cc65's discovery uses ordinary STATUS(0,0) with count 3: [C] fujinet-lib 7a54ad3, `sp_find_device.s` and `sp_status_control_dispatch.s` |
| CONTROL list or WRITE over 767 bytes | `$27`; a READ asks the peer for at most 767 | FujiNet-PC copies the payload into a 767-byte buffer with no bound, so a guest could write past it inside a host process: [C] `iwm.h` `MAX_DATA_LEN 767`, :148,250 @ v1.5.2, :100 @ 3e27b25 and 8fde0c2c. 767 is also the SmartPort bus packet's limit: [B] IIgs Firmware Reference ch. 7 pp. 133, 135, 136, 162 and 164, OCR |
| STATUS reply over `kSpMaxPayload` (767) | I/O error, never a write over guest RAM: a STATUS list has no count in its parameter list. 512 would be below what HEAD's directory block mode can send | as above |

`READ_BLOCK` returns exactly 512; `READ` is clamped to the guest's count.
Modem calls refused by default: [the peer's modem](network-fujinet-n-device.md#the-peer-dials-from-this-host-too).

**The guest's parameter count travels.** fujinet-lib names a NETWORK unit (N1:-N8:)
with STATUS/CONTROL count 4 (unit at cmdList+5 → request byte 7) and READ/WRITE
count 5 (unit = the first address byte): [C] fujinet-lib
`bus/apple2/sp_status_control_dispatch.s`, `sp_read_nw.s`, `sp_write_nw.s` @ 7c2d960;
[C] the firmware reads it in `lib/device/iwm/network.cpp`
:530-535/683-689/734-740/775-780 @ v1.5.2. Sending 3/4 with byte 7 zero collapses
every unit onto N1:. POM2's built-in N: has one channel and ignores the unit.

**ProDOS entry.** STATUS wants the online bit (b4) before it reports a size:
otherwise an empty FujiNet slot is a 0-block online volume. [D] The AppleWin fork @
67a5056, `handle_prodos_status`, wants `$70`; POM2 asks for b4 alone, so a device
that refuses writes still mounts. This entry does NOT apply the unit-not-in-chain
rule: units 3/4 are its mirrors and a FujiNet chain always holds them.

## `FN ERROR` and `NO PEER`

These are POM2's messages, not BASIC's. The ROM prints them at `$Cn42` when the boot
read fails outside the slot scan (`buildRom`, text stored reversed at `$CnF0`,
served live): `NO PEER` while nobody is on the other end, `FN ERROR` when a peer is
connected and the `JSR $Cn60` came back with carry set, or block 0 is no boot block. Neither means the guest mistyped `PR#n`.

## Reset, rewind, sessions

- **Reset.** `onReset()` bumps the sequence number (a response in flight for the
  pre-reset request cannot pass for the next answer), closes the built-in N:'s
  channel, and sends `Control` code `$00` (the spec's courtesy, so a modem drops its
  connection and a printer ejects its page) to every device except the **printer** (the go-desktop peer aborted
  on it, [peer notes](network-fujinet-peer-notes.md#the-printer-unit-and-control-00))
  and the **Fuji control device** (its `$00` is REBOOT, which disconnects the CONFIG
  boot disk). The sweep is capped at 400 ms in all and skipped entirely, sequence
  bump included, when the worker holds the call lock
  (`SpOverSlipLink::notifyGuestReset`, which never waits). A guest-issued reset to
  the printer is answered locally.
- **Rewind does not roll the peer back.** It is a live external device: rewinding
  past a `WriteBlock` does not un-write its SD card, past an HTTP POST does not
  un-post it. `loadSnapshotState` only resynchronises the link, deliberately *not*
  `notifyGuestReset()`: the machine did not reset, and hanging up a modem because
  the user scrubbed the timeline would be wrong.
- **Sessions (kind 44).** The card keeps nothing the guest can read between two
  calls, and every call is a whole round trip inside one bus write under the state
  lock, so no packet is in flight at a capture: the record is `FNS` + version 1. The
  relay, its device list and the built-in N:'s open channel are the far end's. A
  load closes the channel and resynchronises as a rewind does; until a transport
  answers, every call gets the `$28` a dropped link gives ([F] POM2's own
  dropped-link answer, reused; a real FujiNet's was not measured). Transport,
  timeout, built-in N: and its fence are the loading host's settings
  (`NetworkCardSettings.h`); the link starts after the load with no lock held. A
  load that REPLACES a machine with a running link stops it first, unlocked
  (`stopOutgoingHostWorkers`, SessionMachine.cpp): `sessionReplacementReady` means
  "the link is stopped".

## Printer tap

Bytes the guest WRITEs to the peer's printer unit are also spooled to POM2's
`ImageWriter` through the `bytesWritten()`/`drainSpoolFrom()` contract of
`PrinterCard` and `GrapplerCard`, so `PrinterCoordinator`'s handover rules
(`prepareDrain`) apply. Rank: below the parallel cards, above the SSC tap. The peer
still prints its own copy.

**Trap: the unit is identified by its DIB name, not its type byte.** The firmware's
`iwmPrinter::create_dib_reply_packet` ([D] lib/device/iwm/printer.cpp:41 @ HEAD
3e27b25; v1.5.2 a42569f sends the printer type, printer.cpp:51) sets
`dib.type = SP_TYPE_BYTE_FUJINET_MODEM`: **the printer advertises itself as a
modem**, an upstream copy-paste bug; the name ("PRINTER") is right. The correct type
byte (`$14`) is accepted too. `fujinet_card_smoke_test` reproduces the bug so the
workaround is not tidied away.

## Tests

`fujinet_card` (unit 0: `testUnitZeroAnswersAsTheFirmware`; modem fence:
`testModemIsFencedByDefault`; built-in N: answers), `fujinet_link_seam`,
`fujinet_config_host_click`, `session_cards_net`.
