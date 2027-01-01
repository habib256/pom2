# The SmartPort bus (`SmartPortBusDevice`)

The wire protocol between a Liron-class controller and an intelligent drive, what POM2's
responder answers to each call, and how units are numbered.

Files: `src/SmartPortBusDevice.{h,cpp}`, `src/UniDiskProcessor.{h,cpp}`,
`src/SmartPortCard.{h,cpp}`, `src/SmartPortUnit.{h,cpp}`. Its owners:
[card-liron.md](card-liron.md), [storage-iic-external-port.md](storage-iic-external-port.md).

The exchange is a byte stream through the IWM's data register, so POM2 answers it at the byte
level rather than emulating the drive's processor (only CONTROL $05-$07 reach one,
`UniDiskProcessor`): the same seam `SmartPortCard` uses one layer up
(`docs/lle_vs_hle.md`).

## The host's side

Read out of `roms/liron.rom` with POM2's `disassemble6502`. The //c's bank 1 holds the same
routines relocated (Liron `$C800`/`$C960`/`$CA8A`/`$CDED`/`$CDE3` = //c rev 0
`$C886`/`$C9E6`/`$CB00`/`$CF90`/`$CF86`); addresses below are the Liron's. [B] Apple's
commented listing of the //c version (Protocol Converter Code for A//c, 04-JUN-85,
github.com/btb/ProtocolConverter @ b4d87867, PAGES 7-8, 14, 19, 21, 45-46, page images)
confirms the host's constants, handshake, retry counts, parameter table and INIT scan.

| Address | Step |
| ------- | ---- |
| `$C800` | send: PH1 + LSTRB up, mode `$07`, drive 2 select (`$C08B,X`, unwired on a Liron), motor; poll status 50× for SENSE HIGH (timeout: carry set, no code: `$C81B` SEC / JMP `$C949`); REQ (PH0) up; sync `3F CF F3 FC FF C3`; seven header bytes; odd section; groups; two checksum bytes; `$C8`. Then wait for SENSE LOW within nine polls (`$C943`, else carry set; the `$01` loaded at `$C93B` dies at `$C949`) and drop REQ (`$C949`). A failed send is retried by `$CA8A` 3000 times, a failed data packet five times by `$CA67`, which then resets the bus and rescans (`$CDED`). |
| `$C960` | receive: PH1 + LSTRB up; wait SENSE HIGH; REQ up; hunt `$C3` in thirty reads; header into `$0051`..`$004B` (dest, src, type, aux, **status**, odd count, group count, each `AND #$7F`); odd bytes; groups via the slot page's reader at `$Cn21`; checksum; `$C8`; wait SENSE LOW (`$C5E8`); drop REQ (`$C5ED`). |
| `$CDED` | INIT scan: bus reset (`$C9E5`), then one INIT per device from `$CE19`, dest `$81`, `$82`…; reply status zero = "more devices follow", non-zero ends the scan; the count lands in `$07F8,n` and every later unit number is checked against it (`$CCD1`). |
| `$CBE6` | calls: command contents = `$42..$4A`: command, **parameter count** (the table at `$CDE3`), buffer, 24-bit block; the **unit is the packet's destination** (`$CD02` swaps the chain number into `$5A`, `$C837` puts it on the wire). WRITE is followed by a `$82` data packet of 512. The reply's status byte is the ProDOS result: `$00` for a good READ, and for STATUS the four status bytes land at `$45` (bit 4 of the first must be set or the firmware returns `$2F`). |

Frame: `FF… $C3 | 7 header | odd section | groups | chk1 chk2 | $C8`, every byte carrying
bit 7. Contents travel as an odd section (marker + up to six bytes) and seven-byte groups
behind their own marker, most significant first; the ROM's tables at `$CA27/$CA37/$CA47/$CA57`
are `$80`/`$00` masks keyed on the marker's bits. Checksum = XOR of the header WIRE bytes and
the decoded contents, sent 4-and-4, recovered as `((chk2 << 1) | 1) & chk1`.

## Protocol rules

- **ACK is a handshake, not a presence flag.** SENSE is HIGH whenever REQ is low (device
  ready); it goes LOW when a packet has been taken or a reply fully read. The host waits for
  that edge before it releases REQ, and the release makes the device ready again and puts a
  prepared reply on the wire. Modelled as "high while no command is pending", the second probe
  of every session finds no device.
- **An unknown destination gets no ACK** from a numbered UniDisk chain ([C] UniDisk
  $EA46-$EA74 and $ED05). A UniDisk awaiting data refuses a command or data for another unit
  and keeps waiting until valid data or a bus reset; the //c port stays claimed during that
  wait. Synthetic HDVs keep their BADUNIT reply and let a fresh command replace an abandoned
  transfer.
- **Completion comes from the header's counts**, not from hunting `$C8`: a data byte `$48` is
  `$C8` on the wire.
- The write handshake's bit 6 is an underrun flag the firmware waits to see **clear**: answer
  `$80`, not `$C0`, or it parks in the drain loop at `$C92C`.
- The byte the sender stores after the terminator (`$C933`) is not part of the packet and must
  not kill the reply just armed for it.
- The enumeration's reply buffer is a few bytes of ZERO PAGE: answering an INIT with 512 bytes
  walks over `$004B/$004C`, the packet's own length fields, and reads like a checksum failure.
- **Chain numbers are the host's.** Each INIT names the next device with whatever number the
  scan reached: 1 on a Liron or a //c, 2 on a //c+ whose internal drive is device 1. Assuming 1
  makes every //c+ READ fail with `$2F`. The responder assigns on INIT and forgets on bus reset.
- **A frame whose checksum fails gets no reply.** A change in which units hold media is
  reported to the bus (`live()` compares a media mask → `mediaChanged`), which keeps the
  exchange going and refuses only a WRITE whose data would land on another disk.
- **An oversized odd count is refused.** The odd section is the remainder of a 7-byte grouping
  (0..6) and its marker carries six bits; a guest can write a header claiming up to 127, a
  shift past the `int` width (undefined behaviour). `decodeContents` refuses
  such a frame: not parsed, not acknowledged ([C] UniDisk 3.5 ROM `$EAFD`), not answered, so the
  sender times out and its retry loop sends the packet again. Pinned in `smartport_bus_device`.

`POM2_TRACE_SMARTPORT_BUS=1` prints every byte in both directions. `IWMDevice::setBusCapture`
keeps the bytes out of the IWM's shifter, so the traffic raises no "write underrun".

## What the responder answers

From the Apple IIc Technical Reference's UniDisk 3.5 notes unless graded otherwise.

| Call | Answer |
|---|---|
| STATUS $00, $03 | supported |
| STATUS $05 | on a UniDisk: soft error and retries zero, then A/X/Y/P of the last EXECUTE on a Liron bay; elsewhere seven zeros then $FF, the idle reply measured on a real UniDisk ([A] below) |
| STATUS, any other code ($01 DCB, $02 newline…) | $21 |
| Any call but STATUS | clears A/X/Y/P ([C] ROM `$E837-$E842`) |
| CONTROL $00 (reset) | puts back the hook and mark tables of a running drive processor ([C] `$E7D9`). A UniDisk gives no answer: it "does not respond to the Reset call" ([B] Apple IIc Technical Reference, 2nd ed., p. 228, page image), and the Liron and //c ROMs then wait for ever ([C]; [F] not seen on the iron); Ctrl-Reset gets out. A list of 22 bytes or more is answered $00 ([C] both ROMs run together). A hard disk, and `SmartPortCard`, answer $00 |
| CONTROL $01-$03 (set DCB, newline, interrupt) | $21 |
| CONTROL $04 (eject) | succeeds |
| CONTROL $05-$07 (EXECUTE, set address, download) | run on the drive's own 65C02 and ROM (`UniDiskProcessor`) on a Liron 3.5" bay when `roms/unidisk.bin` is there; $21 everywhere else |
| READ $08, WRITE $09 | move 524 bytes on a UniDisk, as on `SmartPortCard`; $01 on a hard disk (the WRITE after its data packet, which the firmware sends regardless) |

The drive's parameter counts, `$04` and the order of a WRITE's checks are those of
`SmartPortCard` too. What resets the hooks of the real one is an EXECUTE at `$E7D9` (the manual,
p. 240, prints `$E7A9`, which never returns in this ROM).

### The UniDisk's own processor

- [A] [UniDisk captures and ROM addresses](../audits/bug-hunt-2026-12-20.md#hardware-follow-up)
  give STATUS $05 ending in $FF at idle. A running drive supplies RAM $56-$5D instead,
  including A/X/Y/P at offsets 3–6 after EXECUTE. [C] Its replies carry the assigned source ID
  and type $81 even for READ.
- It has the UniDisk's own clock: 7.8336 MHz for its IWM ([B] Apple memo of 2 May 1988, page
  image) and a quarter of it for the 65C02 (inferred from [B] TN #5, "slightly under 2 MHz").
  The host IWM still follows the Apple II.
- A bus reset restarts the 65C02 and keeps the drive's 2 KB of RAM ([C] ROM `$E761-$E799`): a
  routine downloaded before an INIT call is still there, only `$62`/`$63` go back to their
  defaults ([B] TN #4). A power cycle clears it.
- The chip is a GTE G65SC02 ([A] board photo): `$x3`/`$x7`/`$xB`/`$xF` are one-byte NOPs. A real
  one also writes PC and P to its stack at a reset ([B] GTE 1987 p. 1-11); POM2 does not.
- Its motor: [storage-sony35-drive.md](storage-sony35-drive.md#a-disable-presets-the-drive).

Pinned in `unidisk_control` and `smartport_liron_parity`.

## Units and blob

Backing is a `SmartPortBusUnit` (media / block count / write-protect / read / write /
UniDisk-or-HD DIB kind): `LironCard` adapts its `Disk35Image`s and `Block512Backing`s,
`SmartPortCard` its `SmartPortUnit`s. The DIB kind is independent of media: an ejected HDV stays
type `$02` subtype `$20`, an empty UniDisk stays `$01`/`$00`. The chain length is the owner's
(`setUnitCount`: 14 on a `LironCard`, 8 by default on a `SmartPortCard`).

The last UniDisk answers INIT with $40 ($C0 on the wire, [C] ROM $E95E-$E96B). STATUS and the
DIB report the last accessed capacity, initially 1,600 blocks: changing disks updates presence
at once, but only READ or WRITE changes the reported size between 800 and 1,600 blocks ([B]
Apple UniDisk TN #4, [C] ROM $EDBE-$EDD2).

| Blob | Adds |
|---|---|
| `SPB1` | read as exactly four ids |
| `SPB2` | carries the writer's `kMaxUnits` before the ids; a table longer than this build's renumbers at the next INIT rather than answering for half a chain |
| `SPB3` | ends with the pending medium identity |
| `SPB4` | inserts a 16-bit single-sided bay mask immediately before that identity; written only when a bay remembers 400K |

Both owners hand the section the whole remainder of *their* blob, so it must never read past
its own table. Pinned by `smartport_bus_blob_compat` and `smartport_bus_device`.

## Chain numbering in `SmartPortCard`

It supports fourteen logical units (default eight). ProDOS has fourteen device-table entries in
all, shared with /RAM and other controllers: the configured chain size is not a promise that
every volume is visible.

| Snapshot | Records |
|---|---|
| v1/v2, v3, v4 | two, eight, fourteen |
| v5 | adds the CHAIN numbering (`kChainTail`): which bay each unit number names, so a rewind or a session across a drive added or removed keeps the numbers the guest's device table was built on; or `kChainNotNumbered` ($FF) when no guest access has numbered it since the last bus reset, and the next one numbers the bays as they are then |

Only the guest numbers it: `chainLength` / `bayForChainNumber` and the debugger's peek
(`IIcExternalSmartPort::peekLive`) answer with the would-be chain and cache nothing, so a host's
question never shows in a blob. An early v5 blob that wrote a not-numbered chain as its would-be
numbering still loads, as numbered. [C] When a drive takes its number: the UniDisk 3.5 drive
ROM's INIT ($E947-$E96D), `SmartPortCard.cpp` `ensureChain`.
