# POM2 as a host for a real Apple II (ADT / VSDrive server)

*Plan of 2026-12-03. Steps 1 and 2 are built (`pom2_adt serve`, `AdtServer.h`;
Tools ▸ Real hardware, `AdtHost.h`, `RealHardware_ImGui.h`); steps 3 and 4 are
not.*

POM2 already speaks to an emulated Apple II the way a PC running ADTPro
speaks to a real one. This plan turns that around: the same code, on a real
serial cable, so that POM2 can **feed a real machine** — serve it volumes,
write its diskettes, read them back — with no other program on the host.

Why it belongs in an emulator: the people who want an accurate Apple II
emulator are the people who own the machine, and the first thing they need is
a way to get a disk image onto real media. It is also how the **measurement
disk** (`docs/measurement_disk_plan.md`) reaches a volunteer who has no
working diskette.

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

### Step 3 — whole diskettes (ADT proper)

Send an image to a real 5.25" or 3.5" drive, and read a real diskette back to
an image: the ADTPro transfer protocol (run-length-packed half-tracks with a
CRC, as ADTPro's client expects), which POM2 does not have.

### Step 4 — bare-metal bootstrap

For a machine with no working software: type the client in through the
Monitor over the serial port (`IN#2`, then a stream of hex), as ADTPro's
"bootstrapping" does. Speed-limited by the Monitor's own input.

## 3. Decisions for the owner

1. **Which client runs on the Apple for steps 3 and 4.** Either POM2 speaks
   ADTPro's protocol and the user runs ADTPro's client (GPL, David Schmidt —
   to be checked before anything of it is distributed; POM2's rule is no
   third-party software in the repository), or A2FILECMD grows a transfer
   mode and a bootstrap stub, and POM2 ships only the author's own code.
   The second fits the repository's rule; the first works with what people
   already have. They are not exclusive: speak ADTPro's protocol, ship
   A2FILECMD.
2. **Whether the measurement disk travels this way** (a volunteer with a
   serial card and no diskette).
3. **Audio bootstrap** (ADTPro's cassette-port path, for a ][ / ][+ with no
   serial card): POM2 can already write a cassette WAV. Out of this plan
   unless asked.

## 4. Manual checklist for step 1 (real hardware)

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
