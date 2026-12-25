# POM2's ADTPro Server

POM2 answers the ADTPro client of an Apple II — disk transfers with a host
folder, two VSDrive volumes, and Speediboot (ADTPro from nothing, over the
cable) — for a **real Apple II** or for **the Apple II inside POM2**, over
the three links ADTPro has: a **serial** line, **Ethernet** (UDP, an Uthernet
card) and the **cassette** jacks (sound). One window,
**Tools → ADTPro Server**, drives them; `pom2_adt serve` is the same server
from the command line. Everything ADTPro-specific lives in `src/adtpro/`.

| | a real Apple II | the Apple II inside POM2 |
|---|---|---|
| Serial | `AdtServer::serve` on a host serial port | `AdtMachineTransport` on the emulated serial card |
| Ethernet | `AdtUdpLink`: a UDP socket of the host | `AdtGuestUdpBackend`: a virtual host, 10.0.2.65, on the emulated network |
| Cassette | `AdtAudioLink`: the host's sound card, both ways | `AdtCassetteLine`: the cassette jacks, edge by edge in machine cycles |

**Nothing here has touched a real Apple II** (§ 4).

## 1. What exists

| Brick | File | What it is |
|---|---|---|
| The engine | `adtpro/AdtEngine.h/.cpp` | Every request of the ADTPro 2.x client (the wide envelope: CD, DIR, size, get, put, batch, nibble, home, a stray ack, a bootstrap file), the VSDrive envelope, the Speediboot loader typed at ADTPro's pace. Bytes in (`feed`), bytes out (`take`, told how much time passed): memory only; file work on its own worker thread. A name the client sends is one path component, and CD never leaves the chosen folder. [D] ADTPro `CommsThread.java` @ 3580637b. |
| Nibble captures | `adtpro/AdtNibble.h/.cpp` | A 13 312-byte capture to a 6 656-byte `.nib` track, as ADTPro's server analyses it (three documented divergences). A track's last packet sent again, its ACK lost, is recognised by its number and bytes, answered as the first time and dropped (`AdtEngine::repeatsTrackEndLocked`, pinned by `adt_engine`). |
| The VSDrive protocol | `adtpro/VsDriveProtocol.h/.cpp` | Block reads and writes on two ProDOS volumes (`.po`, `.hdv`, a ProDOS-order `.2mg` with its header kept), served from memory, committed by the engine's worker; a file another program changed diverts to a `.guest-…` copy. |
| Speediboot files, the folder | `adtpro/AdtBootstrap.h/.cpp` | ADTPro 2.1.0's `grub2.dmp`, `PDSpeed.raw`, `adtpro.raw` (`packaging/adtpro/` → `adtpro/` in a package; a file Speediboot sends is refused above 65535 bytes, its length field being 16 bits); `<user data>/ADTPro disks`, seeded with the ADTPro disks (not "ADTPro": a case-insensitive file system would take it for `adtpro/`). |
| The real Apple II | `adtpro/AdtServer.h/.cpp`, `adtpro/AdtHost.h/.cpp` | The loop between a host serial port and the engine: DTR and RTS asserted, RTS/CTS on request, the loader at the bootstrap speed then the run speed (`SerialPort::setBaud`, `drain`, `discardInput`). `AdtHost` runs it on a guarded thread for the window. |
| The Apple II in POM2 | `adtpro/AdtMachineTransport.h/.cpp` | The engine as the emulated serial card's transport, a `SerialMachinePeer` paced in machine cycles (the host-pacing law): the card hands it each byte as it leaves the 6551, and asks it for its own bytes (`pollToGuest`) at the line's rate. The //c's ports are the same card. |
| The window | `adtpro/AdtProServer_ImGui.h/.cpp` (setup, the bar, layout), `adtpro/AdtProServer_Apple.cpp` (step 3, events), `adtpro/AdtProServer_Widgets.h` (its drawing pieces), `MainWindow_AdtPro.cpp` | For someone who does not know ADTPro's words. A bar at the top that stays in view whatever is scrolled: the state in words and colour, the one Start / Stop button, the progress of a disk or of a bootstrap being played (with Cancel), the cassette input's level, the error and what to do about it, the last event. Below it three numbered steps: 1 Connection (the cable — serial, Ethernet or cassette — the Apple II to serve, a real one or the emulated machine, on one line, and that cable's own settings: the host serial port and speed; who may connect over the network; the two sound devices and the volume, how to plug the two audio cables folded away), 2 Disks on this computer (the folder with its disk images and their sizes and an Open the folder button, the two VSDrive files; paths shown by their end, typed in on a click), 3 On the Apple II, one task at a time from a row of buttons (start ADTPro with no disk: Speediboot or the cassette bootstrap step by step with the lines to type; a disk each way; the drives — in ADTPro's own menu words; the first task until the Apple II has asked for something, then copying), then the server's recent events (each with the time it arrived, errors in red). Steps 1 and 2 carry a check when ready, a mark saying what is missing when not; the bar gives the time left of a transfer and says when a disk has been copied (and asks the system for attention, `adtpro_notify`). A disk image dropped on the window is copied into the disk folder, never over a file and never removing one, whatever the case or Unicode normalisation of its name ("NAME (2).DSK" instead; `copyDiskIntoAdtFolder`, `AdtBootstrap.h`, pinned by `adt_engine`) (a volume with nothing running becomes a drive); a click on a listed disk copies its name for the Apple II inside POM2 (to paste after RECEIVE). The lines to type are shown for a real Apple II, with nothing to copy. For the Apple II inside POM2, starting ADTPro is one button (`adtpro/AdtAutoStart.h`): the server started if needed, the keys typed through the raw key path, ProDOS and ADTPro sent or played, each line waiting for the paste queue to empty plus a margin of machine time; pinned by `adt_speediboot` and `adt_cassette`, which start ADTPro through it. While the server shown runs, steps 1 and 2 shrink to what that server uses, with "Change the settings..." that stops it after asking, and on Ethernet who called and the address to type. A window wider than 60 font sizes puts 1-2 on the left and 3 on the right, each scrolling alone. Start is refused while another server holds one of the files. The emulated machine's Ethernet and cassette servers are started and stopped in `MainWindow_AdtPro.cpp` (`stopAdtMachineLinks`, called before a profile switch, a slot rebuild and at quit; a session load stops them in `stopOutgoingHostWorkers`). Probe `adtpro_server_ui_probe`. |
| A link that is not a serial cable | `adtpro/AdtLink.h` | The contract between the server's loop and a transport (`open`, `pump`, `close`); `AdtServer::serveOn` runs the engine over one, with the same claims as `serve`. `AdtHost::startUdp` / `startAudio` put it on the window's thread. |
| Ethernet, the format | `adtpro/AdtUdpEnvelope.h` | ADTPro's bytes in UDP datagrams, port 6502: a request is the serial bytes as they are (a VSDrive write is two datagrams — a stream, not messages); a reply is one datagram that opens with a packet number, 2 first, modulo 256. [C] the client's `ethproto.asm`, [D] the server's `UDPTransport.java` @ 3580637b. |
| Ethernet, a real Apple II | `adtpro/AdtUdpLink.h/.cpp` | A UDP socket of the host. Bound to 127.0.0.1 unless told otherwise; private source addresses only; one client at a time (§ 2b). |
| Ethernet, the Apple II in POM2 | `adtpro/AdtGuestUdpBackend.h/.cpp` | A `NetworkBackend` in front of the card's own: answers ARP and UDP 6502 for a virtual host, 10.0.2.65, from an engine in this process, in machine time; every other frame goes through. No host socket; the loopback fence is not touched (§ 2b). |
| Cassette, the signal | `adtpro/AdtAudioCodec.h/.cpp` | Bytes ⇄ half-cycles ⇄ samples, pure: the Monitor's tape format (770 Hz leader, sync bit, 2 kHz '0', 1 kHz '1', checksum), a decoder that follows the leader's speed and reads a bit as the sum of its two half-cycles, WAV in and out. |
| Cassette, a real Apple II | `adtpro/AdtAudioLink.h/.cpp`, `AudioCaptureDevice.h/.cpp`, `AudioLineOutput.h/.cpp`, `SampleRing.h` | The host's sound card both ways, through miniaudio (the backend `AudioDevice` already uses): a dedicated output for the Apple's cassette IN, an input for its cassette OUT, a level meter, the bootstrap files played with ADTPro's long leader. What is heard while POM2 plays is dropped. |
| Cassette, the Apple II in POM2 | `adtpro/AdtCassetteLine.h/.cpp`, `CassetteLine.h` | A `CassetteLine` plugged into `CassetteDevice` instead of the deck: `$C020` edges decoded, answers read back at `$C060`, in the deck's machine cycles. |
| Cassette, the bootstrap files | `adtpro/AdtAudioBootstrap.h/.cpp` | ADTPro's `PD.raw` (`2000.62E7R`, `2003G`) and its three clients (`800.xxxxR`, `800G`), with the Monitor lines to type. |
| The command line | `adtpro/pom2_adt.cpp`, `adtpro/pom2_adt_audio.cpp` | `pom2_adt ports`; `pom2_adt serve --port DEVICE [--baud N] [--boot-baud N] [--handshake] [--dir FOLDER] [--read-only] [--speediboot] [--bootstrap DIR] [VOLUME [VOLUME2]]`; `serve --udp[=ADDRESS[:PORT]] [--udp-any-peer]`; `serve --audio [--audio-in NAME] [--audio-out NAME] [--volume PERCENT] [--audio-boot prodos\|audio\|serial\|ethernet]`; `audio-devices`; `wav --boot NAME --out FILE.wav` (a bootstrap file as sound, and the Monitor line that reads it); `unwav RECORDING.wav` (what a recording of the Apple's cassette OUT holds). |

Tests: `adt_engine` (the protocol, byte for byte, against a client written
from ADTPro's source), `adt_server` (VSDrive through a pseudo-terminal and
the claims), `adt_disk_transfer` (`pom2_adt serve` through a pseudo-terminal:
Speediboot's speed switch, a disk each way, the fence), `vsdrive_serial` and
`adt_machine_transport` (the emulated card: timing in machine cycles,
back-pressure, Speediboot's pauses in the guest's time, a worker-answered
request), `adt_speediboot` (a //e with a Super Serial Card and a //c on its
modem port, from Ctrl-Reset to the ADTPro client, then the ADTPro disk
received on a blank disk; skipped without the ROMs), `served_media_mount`.
Ethernet: `adt_udp` (the datagram format against vectors from ADTPro's
source; the server on a real loopback UDP socket, an ephemeral port, through
`AdtHost`'s thread — CD, DIR, a disk each way, a NAK, VSDrive, a second
client refused, stop and restart on the port; the virtual host frame by
frame) and `adt_ethernet_guest` (ADTPro's REAL Ethernet client in an
emulated //e with an Uthernet I, then an Uthernet II, and no host transport:
ARP, then a disk received and sent through 10.0.2.65, byte for byte). Cassette:
`adt_audio_codec` (the signal alone: the format value by value, 44.1 / 48 /
22.05 / 96 kHz, DC, level, polarity, noise, hum, speed ±10 %, duty cycle,
ADTPro's own rendering, WAV), `adt_audio` (`AdtAudioLink` with a simulated
sound card and a simulated Apple, in simulated time: a disk each way, a
transmission cut short, a bootstrap file, an output that stalls while it
plays, the device lost) and
`adt_cassette` (the REAL Monitor ROM and ADTPro's REAL audio client in an
emulated unenhanced //e: the Monitor's `W` decoded, its `R` reading a file
POM2 encodes, ADTPro's bare-metal audio bootstrap to the client's menu, then
a disk received and sent over the cassette line, byte for byte). `adt_ethernet_guest` and
`adt_cassette` skip without `roms/apple2e_unenh.rom` (`adt_speediboot`
without `roms/apple2e.rom` / `roms/apple2c-32Kv0.rom`). `adt_session`: the two
machine-side servers across a session load (closed with no lock held, their
VSDrive writes in the files, their claims released, no line left in the
deck), a refused load (both go on serving) and a session save (nothing of
them in the file: the Uthernet's record holds no backend, the deck's no
line). The tests that run a machine or a simulated line faster than real
time hold that time still while the engine's worker does file work
(`AdtEngine::working`), so their timelines do not depend on the host's load.

## 2. Starting the Apple's side

**Speediboot** ([B] ADTPro's own `bootstrap.apt`:69-81 @ `v_2_1_0` =
31227fe4, "Starting from bare metal"): Start the server; on the Apple, Ctrl-Reset before a disk loads (no
DOS, no ProDOS; 64 KB); `IN#2` and Return (the slot of the card; a //c's
port and a IIgs's modem port are slot 2); Ctrl-A, `14B` — Return on a Super
Serial Card, none on a //c or IIgs; then **Send the start-up program** (the
window's button for the Speediboot loader). The
loader is typed at the ] prompt (its `CALL -151` enters the Monitor) at the
bootstrap speed (9600 by default: the 14 of 14B), a pause after each line (500 ms after the first four, 250 ms
after the others); what the Apple sends meanwhile is dropped; once the last
pause is over the server goes to the run speed and serves the loader's
requests: ProDOS, then the client. The run speed must be 115200 for these:
the loader on the Apple II talks at that speed whatever the server is set to
([C] `grub2main.asm`:231-232 @ `v_2_1_0`, `PSPEED: .byte BPS1152K`; the
window says so at another speed). For the Apple II inside POM2, "nothing
loaded" means a cold boot (the toolbar's power button) with drive 1 empty,
then F11: F12 is a hard reset that keeps RAM, and the ROM's RESET then
warm-starts whatever was loaded. To keep ADTPro on a disk, format a blank
disk with the client and Receive `ADTPRO-2.1.0.DSK` (or `.PO` for 3.5")
from the folder.

**The serial port list** (the window; `SerialPort::enumerateCables`) is every
device a cable could be on — on macOS every `/dev/cu.*` but the system's own
— with a FujiNet last; on Linux the by-id names (or ttyACM*/ttyUSB*) and the
built-in `ttyS*` that sysfs says have a UART, none of them opened to find out;
a device still not listed is typed in Advanced settings > Port name.

**Kiosk** (F10, Ctrl+Alt+F): a server already running goes on — kiosk is
windowing only — with no window to show it; it writes no setting while it
runs. Closing the window stops the real Apple II's server and the emulated
machine's cassette server (which keeps the cassette recorder out of the
circuit); the emulated serial and Ethernet servers stay.

**Coming from v1.3.1:** the VSDrive files saved per serial card
(`vsdrive_path1_slotN`…) are the window's Drive 1 / Drive 2 until it has
saved a choice of its own, and a server restarted at launch from those
settings that fails says so in the status line and in the window.

**With the ADTPro disk:** boot it, choose the card's slot (or the //c's modem
port) and the run speed in its Configure; Send and Receive use the folder.
VSDrive (`VDRIVE-2.1.0.DSK`) sees the two volumes as ProDOS drives.

## 2b. Ethernet

**A real Apple II** (an Uthernet card, ADTPro's Ethernet client or its
VSDrive Ethernet drivers): start the server on UDP, bound to the address of
the network interface the Apple is on — or 0.0.0.0 for all of them — and give
that address to the client's Config screen as SERVER IP. Port 6502, both
ways ([C] `uther.asm:71-86` @ 3580637b).

*Exposure.* ADTPro's protocol has no password, so the socket's reach is the
only guard:
- the default bind is **127.0.0.1** (this computer only); a LAN address or
  0.0.0.0 is the user's explicit choice (`AdtUdpLink::Config::bindAddress`,
  `--udp=ADDRESS`). ADTPro's own server binds every interface. In the
  window NOTHING is preselected and Start waits for the choice: the safe
  bind would make a real Apple II fail in silence (it cannot reach
  127.0.0.1), the working one would open the folder to the network unasked.
  Once the server runs with "An Apple II on my local network" chosen, the window shows this computer's
  addresses to type as SERVER IP ADDR (`HostAddresses.h`: RFC 1918; and,
  when there is none, its self-assigned 169.254 address — one cable
  straight to the Apple II — with the fixed address to give the Apple);
- only loopback, RFC 1918 and link-local sources are answered unless
  `privatePeersOnly` is turned off (`--udp-any-peer`);
- one client at a time: another address is heard after 5 s of silence from
  the first;
- a client reads and writes one path component under the served folder and
  the two VSDrive volumes, nothing else — the engine's fence (`safeLeaf`,
  and `CD` through `weakly_canonical` + `isInside`), verified again for this
  work and pinned over UDP by `adt_udp`. One thing it does not stop: a
  symbolic link the user put INSIDE the folder is followed.

**The Apple II inside POM2.** Its Uthernet does NOT reach the host's UDP
server by default, and that is the loopback fence doing its job (CLAUDE.md,
"The guest is inside the loopback perimeter"): the built-in NAT refuses 127/8
and does not alias 10.0.2.2 to the host, slirp is opened the same way, the
W5100's sockets refuse 127/8. The two ways around it are both bad defaults —
`uthernet_allow_loopback` opens every loopback service to the guest, and a
server bound to the LAN is offered to the whole network. So the emulated
machine has a path of its own that touches neither: `AdtGuestUdpBackend`
wraps the card's transport and answers, in this process, for a virtual host
at **10.0.2.65** (UDP 6502 and ARP; nothing else). In the client's Config:
SERVER IP 10.0.2.65; with the NAT behind, DHCP as usual; with no transport
behind, DHCP off and LOCAL IP 10.0.2.15, NETMASK 255.255.255.0. The fence is
unchanged and no host socket is opened.

Reached by a client that builds Ethernet frames: ADTPro's client does on an
Uthernet I and on an Uthernet II alike (it drives the W5100 in MACRAW mode —
observed, `adt_ethernet_guest` runs both cards; its IP stack is a binary
library in ADTPro's tree, so this was not read from source). **Not** by
ADTPro's VSDrive driver for the Uthernet II, which uses the W5100's own UDP
socket (`drive2/w5100init.asm`): POM2 maps that to a host socket, so that
driver reaches `AdtUdpLink` on a LAN address or nothing.

No bootstrap over Ethernet: ADTPro has none (`UDPTransport.supportsBootstrap`
is false). The Ethernet client arrives by Speediboot's serial sibling, by
the cassette (below), or from the ADTPro disk.

## 2c. Cassette

ADTPro's "audio" transport uses the Apple's cassette jacks as a modem, with
the Monitor's own tape format. A II, II+ or //e (a //c and a IIgs have no
cassette port); 64 KB for ProDOS.

**Bootstrap, bare metal** ([B] ADTPro's `bootstrapaudio.apt`:129-215 @
3580637b; `2003G` is also the 2.1.0 server's own dialog — the 2.1.0 tag's
page still says `2000G`, stale: `PD.raw` has three entry points, and 2000
is not 2003):
Ctrl-Reset before a disk loads, `CALL -151`, then for each file type the
Monitor line, press Return, and send the file: `2000.62E7R` for ProDOS, then
`2003G`; `800.4A6FR` for the cassette client (`800.3F7CR` the serial one,
`800.5304R` the Ethernet one), then `800G`. The lines come from
`AdtAudioBootFile::readCommand()`; a file is about 100 s of sound (a 9 s
leader, as ADTPro's). A beep and the `*` prompt mean the checksum agreed;
`ERR` means it did not. An unenhanced //e or a ][+ reads this with the
Autostart Monitor's `R`; the ENHANCED //e's Monitor keeps the tape routines
elsewhere in its ROM ($FEFD jumps into $C5xx) and was not tried.

While POM2 plays a transmission to the real Apple II, the sound of the
Apple II inside POM2 is muted (`AdtAudioLink::Config::onPlaying`): both use
the system's default output unless told otherwise, and a beep in the middle
of a tape is an `ERR`. The mute is put back as it was when the playing ends.

**A real Apple II:** the host's audio output to the Apple's cassette IN, the
Apple's cassette OUT to a host audio input (a line-in; a microphone jack
works if it is not mono-with-bias-only). `pom2_adt audio-devices` lists both
sides. The window shows the input's level: the Apple's leader tone should
light the carrier. macOS asks for microphone access the first time (the
bundle's `NSMicrophoneUsageDescription`); refused, the system delivers pure
silence, which the server reports as such. Without a usable input the two
file forms remain: `pom2_adt wav` writes what to play, `pom2_adt unwav` reads
a recording — enough for the bootstrap, not for transfers, which need both
directions live.

**The Apple II inside POM2:** `AdtCassetteLine` on the deck
(`CassetteDevice::setLine`); the deck is out of the circuit while it is
plugged. Same commands, no sound, machine time.

What ADTPro does on this transport and POM2 does not: DOS 3.3 ("EsDOS") and
the DOS ADT client by audio (POM2 serves the ADTPro 2.x client only).

## 3. One image, one writer

At Start, on the UI thread and before the server's thread exists, each
VSDrive volume of the real Apple II's server is claimed (`AdtServer::claim`,
`ServedMediaFiles.h`): refused if a drive of this POM2 holds it or saves into
it beside its image, if another POM2 on this computer has it in a drive or
serves it (its lock file, `MediaFileLock.h`), or if one file is named for
both of the Apple's drives. While served, every mount in this POM2 that
obeys "one image, one drive" (`pom2::imageMountedElsewhere`: the drive
pickers, a drop, the Disk Library, `--mount`, the AI control server, a
session's reopened disks) refuses the file with an error naming the ADTPro
Server — read-only volumes too. The claim ends when the server stops. The
settings restore of a slot rebuild or a launch, and the remount after a
rebuild, run `dropDuplicateMounts`, which empties a slot drive that took a
served file back, with a warning. The //c+'s on-board 3.5" drives refuse a
served file in `EmulationController::mount35`. Across processes, `pom2_adt`
and another POM2's window refuse a file a POM2 drive holds, and a POM2
window refuses a file `pom2_adt` or another window serves (the "served"
lock, `mediaFileServedElsewhere`). The locks are advisory: where one is
missed, the drive's commit and the server each divert to a `.guest-…` copy.
Pinned by `adt_server` and `served_media_mount`.

The emulated machine's server claims its volumes the same way since
2026-12-08 (`AdtVolumeClaim.h`, shared by both servers; pinned by
`adt_machine_transport`). Until then it claimed nothing, and inside ONE
process no safety net caught it: each writer records its commits as the
process's own, so neither diverts — the window made "the same volume served
to both Apples" two clicks away.

A disk the client sends under the name of a file something of this POM2
writes into — a VSDrive volume being served (by this server or another of
this POM2), a file in a drive — is refused at the request (`0x02`, with a log
line): it used to replace the file, and the volume then diverted to a copy
and blamed "another program". Across processes this is not seen (another
POM2's drive): its commit diverts, as before. A name that is a FOLDER in the
disk folder is refused at the request too (since 2026-12-22: before, every
block was ACKed and the final rename failed; pinned by `adt_engine`).

**The notch and a served volume.** POM2's own Write-protected tick (a drive
panel, the Disk Library) refuses a file a server is serving, naming the
server: the server writes through a handle opened at Start, and the tick
would have shown a protection that did not hold. Set from outside POM2
(Finder, `chmod`), the notch is honoured at the next write: the file is not
written into again; the Apple was already told its block was written, so
the volume goes to a `.guest-<timestamp>` copy, as for any file that is no
longer the server's to write.

**A diversion is said.** Whatever the Apple II and the cable, the engine
puts one line in its status (`AdtEngine::Status::notice`, counted in
`notices`) and in its log — "Drive 1: X was changed, write-protected or
removed by another program … saved in Y" — which the window lists in Recent
events; step 2 then shows the copy as the file served, with a sentence under
it. Pinned by `adt_volumes`.

**Stop with writes still queued.** `AdtEngine::close` writes them to the
images. A volume that still cannot be written is kept whole in one
`.guest-<timestamp>` copy, its image untouched; the other drive's writes still
go to its own image (since 2026-12-24). Pinned by `adt_volumes`.

**What can be a volume.** 1 to 65536 ProDOS blocks in block order: a plain
image (`.po`, `.hdv`) or a 2IMG whose header says ProDOS order (`.2mg`: its
header and whatever follows its blocks are kept, a diverted copy is a 2IMG
too, its "locked" flag serves it read-only). A DOS-order image (`.dsk`,
`.do`, a DOS-order 2IMG), a nibble or flux image is refused by name
(`VsDriveProtocol::volumeLayout`) — at the window's Start, by `pom2_adt
serve`, and by the engine. A disk folder that does not exist is refused the
same way.

## 4. Still to do

- **Real hardware — nothing here has been tried on a real Apple II.** Serial:
  a //e with a Super Serial Card in slot 2 and a //c's modem port, a
  USB-serial adapter and a null-modem cable; Speediboot, then a disk each
  way compared by hash, VSDrive reads and writes, a cable pulled mid-copy.
  Record the adapter, the speeds that work, and whether RTS/CTS was needed.
  Ethernet: an Uthernet I and an Uthernet II on the LAN, the server bound to
  the LAN address; a disk each way; VSDrive over Ethernet (both drivers).
  Cassette: two audio cables; the bootstrap, then a disk each way; the
  volume that works, whether a laptop's microphone jack is usable, the
  turnaround.
- **The sound card.** `AudioCaptureDevice` and `AudioLineOutput` open and
  list devices (`pom2_adt audio-devices`), but no automatic test plays or
  records: everything above them is tested from sample buffers. Either
  device counts as lost when it stops by itself or calls back nothing for
  2 s; and while POM2 plays, an output queue that does not go down for 2 s
  ends the link with an error (`AdtAudioLink::kOutputStallSeconds`, pinned
  in `adt_audio`) — before 2026-12-22 a stalled output left it "playing"
  for ever, deaf to the Apple.
- **Constants that are POM2's own guesses** (grade F, each with what would
  settle it, in the code): the cassette tail (2.5 ms), the silence that ends
  a transmission (3 ms), the leader half-cycles before a sync bit counts
  (32), the edge hysteresis (0.3 of the envelope) and noise floor (-40 dB),
  the DC filter (30 Hz), the playback volume (0.8), the turnaround before
  listening again (0.15 s), the output stall that ends the link (2 s), the
  second-client hold on UDP (5 s), the virtual
  host's address (10.0.2.65).
- **No NAK to the serial and cassette clients** (2026-12-25). [C] The shipped
  2.1.0 clients do not set their page count again before they resend: they
  send all 64 KB of the Apple's memory, and the cassette one overwrites
  itself. A damaged packet of a Send gets no answer: the serial client sends
  it again after 2 s; the cassette copy ends, and the window says so. The
  Ethernet client resends properly and is told.
- **The packet leader's margin.** The client waits out the ROM's HEADR
  (A=2, X=$22, carry from a free-running count) before it looks for the
  sync bit: 0.18 s or 0.35 s, longer for a client whose buffer sits higher.
  POM2's leader is 400 cycles (0.52 s, ADTPro's server sends 300): with the
  carry set ~0.17 s of it is left, and it outlasts the wait whatever the
  buffer address. Whether the first edges after silence hold on a real line
  is not known (`kPacketLeaderCycles`).
- **ADTPro's VSDrive drivers over Ethernet** in the emulated machine: the
  Uthernet I one was not run against the virtual host, and the Uthernet II
  one cannot reach it (§ 2b).
- **The enhanced //e's Monitor** reading a cassette bootstrap (§ 2c).
- The emulated machine's Ethernet and cassette servers are stopped, with a
  line in the window's events, by a slot rebuild, a profile switch or a
  session load; they are not restarted (the serial one is, from its
  settings).
- (Settled.) A tape playing to a real Apple II at quit no longer leaves the next launch silent: the tape holds the audio output (`AudioDevice::setOutputHeld`, an atomic that is never saved), not the `master_muted` setting.
