# POM2 as a host for a real Apple II (ADT / VSDrive server)

POM2 can serve VSDrive volumes, transfer disk images and upload a
Monitor bootstrap over a serial cable to a real Apple II. The VSDrive
server is available from **Tools → Real hardware** or `pom2_adt serve`.
Whole-disk transfers and Monitor uploads use `pom2_adt`.

## 1. What exists

| Brick | File | What it is |
|---|---|---|
| The VSDrive block protocol | `VsDriveProtocol.h/.cpp` | A pure "bytes in, replies out" machine: 5-byte request envelope (`$C5`, command, block lo/hi, XOR), 512-byte blocks, ProDOS date/time in a read reply. Two volumes. No dependency on the emulated machine. |
| Its use inside the emulator | `VsDriveTransport.*`, `SuperSerialCard.*` | The protocol behind an emulated Super Serial Card, paced in machine cycles. |
| The host's serial ports | `SerialPort.h/.cpp` | termios / Win32 DCB, raw mode, enumeration, bounded reads and writes. Written for the FujiNet's USB link. |
| A guest driver the author owns | A2FILECMD (bundled disk) | Its `vsdrive.s` is the client the protocol was written against. |

The protocol is ADTPro's ([D] ADTPro `CommsThread.java`; the revision is not
pinned in `VsDriveProtocol.cpp` — to do with step 2).

## 2. The steps

### Step 1 — serve volumes to a real Apple II *(built)*

`pom2_adt serve --port <device> [--baud N] [--read-only] <volume> [<volume2>]`

The real machine runs a VSDrive driver (A2FILECMD's, or ADTPro's `VSDRIVE`)
on a Super Serial Card or a //c serial port, and sees the host's `.po` /
`.hdv` images as two ProDOS drives. `pom2_adt ports` lists the candidate
devices.

- `AdtServer.h/.cpp` — the loop: read the port, feed `VsDriveProtocol`,
  write the replies; counters (requests answered, requests dropped, bytes in
  and out) and a line of log per event. No thread of its own: `pom2_adt` runs
  it in `main`, the Real hardware window on a `guardedThread` (`AdtHost`).
- A request left half-sent (a cable pulled, the Apple reset) is dropped after
  one second of silence, so the next request is not swallowed as its tail.
- Writes are committed block by block, flushed and synced
  (`VsDriveProtocol::commitBlock`), unless `--read-only`.
- Pinned by `adt_server` (POSIX: a pseudo-terminal stands in for the cable).

**Not verified on real hardware.** The pty proves the plumbing, not the
cable: baud rate, the Super Serial Card's DIP switches and a USB adapter's
handshake lines are the manual checklist of § 4.

### Step 2 — the window *(built; the shared panel is not)*

Built (`RealHardware_ImGui.h`, `AdtHost.h`, `MainWindow_RealHardware.cpp`):
the port and its speed, two volumes with Browse and Read only, Start / Stop,
the state, the counters and the log. A `.po` or `.hdv` dropped on the window
fills the first free drive (`RealHardwarePanel::offerVolume`, routed by
`MainWindow::onFileDrop`); a drag from the Disk Library is not wired, as the
Library has no drag source. Closing the window stops the server.

One image, one writer (`AdtServer::claim`, `ServedMediaFiles.h`). At Start,
on the UI thread and before the server's thread exists, each volume is
claimed: refused if a drive of this POM2 holds it or saves into it beside
its image, if another POM2 on this computer has it in a drive or serves it
(its lock file, `MediaFileLock.h`), or if one file is named for both of the
Apple's drives. While served, every mount in this POM2 that obeys "one image,
one drive" (`pom2::imageMountedElsewhere`: the drive pickers, a drop, the
Disk Library, `--mount`, the AI control server, a session's reopened disks)
refuses the file with an error naming the Real hardware server — read-only
volumes too, as that rule refuses any second mount whatever its protection.
The claim ends when the server stops. The settings restore of a slot
rebuild or a launch, and the remount after a rebuild, load each remembered
file inline and then run `dropDuplicateMounts`, which now also empties a
slot drive that took a served file back, with a warning. The //c+'s
on-board 3.5" drives are not on the slot bus: they refuse a served file in
`EmulationController::mount35` itself, whatever the caller. A Disk II mount
on the AI control server's thread asks twice, before the read and again once
its image holds its claim, so a Start that lands between the two is seen by
one side or the other. Across processes: `pom2_adt` and another POM2's
window refuse a file a POM2 drive holds (the media file lock), and a POM2
window refuses to mount a file `pom2_adt` or another window serves — the
server holds a second lock that says "served"
(`mediaFileServedElsewhere`), since two windows may still share a mounted
image. The locks are advisory (no lock folder, another user's session):
where one is missed, the two sides' own checks keep the data — the drive's
commit and the server each divert to a `.guest-…` copy, nothing lost
silently, the writes in two files. Pinned by `adt_server` (the claim) and
`served_media_mount` (the refused mounts, both processes' and the 3.5"
drives').

Not built: the same "served volumes" panel driving the emulated Super Serial
Card's VSDrive too (today buried in the Super Serial panel) — one panel, two
targets, the card in a slot or a real port.

### Step 3 — whole-disk transfers

Use the ADTPro **serial** client on the Apple II and set the same baud
rate on both ends. The default here is 19200 baud. Type the host
image's filename in the client's **Receive** command.

```sh
pom2_adt transfer --port DEVICE --send game.po
pom2_adt transfer --port DEVICE --receive backup.po
pom2_adt transfer --port DEVICE --batch /path/to/existing/folder
pom2_adt transfer --port DEVICE --capture protected.adtnib
pom2_adt transfer --port DEVICE --capture-batch /path/to/existing/folder
```

- **Send** on the host accepts `.po`, `.hdv`, standard 140 KiB
  `.dsk` and `.do`, and sector-based `.2mg`/`.2img`. The client
  writes the image to the selected Apple II disk.
- **Receive** on the host accepts a single transfer started with
  **Send** on the Apple. **Batch** accepts repeated copies from the
  client's batch command and writes `disk-1.po`, `disk-2.po`, and so on,
  skipping existing names. Ctrl-C ends the batch. Images use ProDOS
  block order, including sector copies of DOS 3.3 disks.
- **Capture** accepts the client's nibble send. **Capture batch**
  chooses numbered filenames for repeated captures. Each `.adtnib`
  contains 35 whole tracks, in head order,
  with 13,312 bytes per track. It preserves the bytes captured by the
  client across roughly two revolutions. It is an archival format;
  flux timing, extended sync bits and rotational alignment across
  tracks are unavailable through the serial client.

The host checks each packet's CRC and creates the output only after
a successful client report. A failed transfer leaves previously
saved images intact. This path has automated pseudo-terminal tests.
Use the hardware checklist below to validate it with a real drive.

Protocol reference [ADTPro wide serial protocol](https://github.com/ADTPro/adtpro/blob/main/doc/src/site/apt/protocol.apt).

### Step 4 — Monitor bootstrap

With the serial card configured for 8N1, redirect Monitor input to it.
For example, enter the Monitor with `CALL -151` and select slot 2 with
typing `2`, then Ctrl-K and Return. Use the slot
appropriate to your card. Set the same baud rate on each end
(default 9600 for bootstrap).

```sh
pom2_adt bootstrap --port DEVICE --load 0800 bootstrap.bin
pom2_adt bootstrap --port DEVICE --load 0800 --run bootstrap.bin
```

Supply a raw binary assembled for the given hexadecimal address. The
host writes paced Monitor hex commands and adds the go command with
`--run`. Check the Monitor display for completion. An ADTPro client
binary or any other bootstrap program comes from the operator.

## 3. Manual checklist on real hardware

Nothing below has been done yet.

- A //e with a Super Serial Card in slot 2 (SW1: 9600 or 19200 baud, 8N1;
  the card's jumper block on MODEM for a straight cable, TERMINAL for a null
  modem) or a //c's modem port, a USB-serial adapter.
- `pom2_adt ports`, then `pom2_adt serve --port … --baud … volume.po`.
- On the Apple: A2FILECMD, its VSDrive driver installed; `CAT` of the served
  volume; copy a file each way; pull the cable during a copy and plug it
  back (the next request must succeed).
- Record: adapter chipset, baud rates that work, whether DTR/RTS must be
  asserted (the port is opened with both de-asserted, `SerialPort.h` trap 1).

- Repeat with ADTPro serial: transfer a sector image in each direction and
  compare the hashes in ProDOS block order. Then receive a two-disk batch
  and capture a nibble disk. Start with an expendable destination floppy.
- Boot the Monitor and upload a small program at a known address.
  Verify the bytes in the Monitor before repeating with `--run`.
