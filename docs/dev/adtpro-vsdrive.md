# VSDrive in the emulated machine: pacing, back-pressure, diverted volumes

How does POM2's ADTPro server answer the emulated serial card, and what happens when another program changes a served image?

Files: `src/adtpro/AdtMachineTransport.cpp`, `src/adtpro/AdtEngine.h/.cpp`, `src/adtpro/VsDriveProtocol.h/.cpp`, `src/adtpro/AdtServer.cpp`, `src/adtpro/AdtUdpLink.cpp`, `src/SuperSerialCard.h/.cpp`

The whole server, its links and its window: [adt_server_plan.md](../adt_server_plan.md).

## Part of the machine

POM2's own server is a `SerialMachinePeer`: the SSC hands it each byte as it leaves the 6551, and it answers at the line's
rate in **machine cycles**, so it obeys [the host-pacing law](clock-host-pacing.md). What the engine sends on its own (the
Speediboot loader with its pauses in the guest's time, an answer its worker finished) the card asks for with `pollToGuest`, once
a character time and right after each byte it hands over. Images are served from memory; writes are committed off the lock by
the engine's worker.

**The line back-pressures.** The SSC feeds the peer nothing while more than `kPeerRxBackPressure` (1024) answer bytes wait to go
down, the engine's queued answers counted (`pendingToGuest`). Otherwise a guest that sends read requests (5 bytes, 522 back)
and never takes the answers grows that queue without bound, ~1.2 MB per emulated second at 115 200 baud. [F] How much a real
ADTPro host buffers before its serial write blocks is the host's; the bound is POM2's.

The block range a client sees is the memory copy's, whatever the size of a file that replaced the image: with a
larger replacement file's range, a client could read and write past the copy.

## A block reaches the file only while the file is recognised

Recognised = what `open` read, or what this process last wrote there: `MediaAutosave.h`'s `mediaFileIsOurs` and the shared `own`
stamp (each commit records itself, time and size). A file POM2 itself replaced (an HDV card's autosave of the same image) is
followed. One another program changed or removed is never written: the drive is **diverted**, the rule of floppies and hard
disks ([storage-external-change.md](storage-external-change.md); `VsDriveProtocol::commitBlock` / `divert`).

- The commit that finds the stranger saves the memory copy whole (every write the guest was told succeeded, committed or still
  queued) to `<name>.guest-<timestamp><ext>` beside the image, or in the host's rescue folder (`MediaRescue.h`) when that folder
  cannot take it. Exclusively: `writeFileAtomic`, never over a file.
- That block and every later one go to the copy for the rest of the open; reads go on from memory. The log names the copy
  (WARN), and the transport reports it as the drive's path, so the settings saved at quit reopen the guest's volume.
- The copy is held by the open (`holdMediaSideFile`) and checked like an HDV's (`mediaFileIsOurOwnWrite`): rewritten or removed by
  another program, it is left alone and the volume goes whole to a fresh one.
- A copy that cannot be written is an ERROR in the log, once per failing streak; the writes stay in memory and the commit is
  retried every second. A transport stopped while commits still fail saves the volume a last time (`rescueUnsaved` →
  `rescueMediumBytes`), that drive's alone: the other's queued writes still go to its image. Pinned by `adt_volumes`.
- **Lock**: the whole-volume copy is taken under `imageMtx_`, which the CPU thread holds only while it lays a written block into
  the memory copy. Memory only, never file I/O.

The real serial port's server (`adtpro/AdtServer.cpp`) runs the same engine under the same contract: answered from the memory copy,
committed by the worker, diverted the same way.

## Silence and stalls

A half-received request is dropped after `kStaleEnvelopeSeconds` of silence, and an interval in which bytes arrived is not silence
(`AdtEngine::take`). **Trap**: a host that stood still for longer would charge its stall to the bytes it had only then read, and
drop them. So a host transport reads its clock between `feed` and `take`; the UDP link times its own call (`AdtUdpLink::pump`).
Pinned by `adt_engine` and `adt_udp` (`stalledPump`).
