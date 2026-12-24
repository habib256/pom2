# Bug hunt — 2026-12-24, rounds 2 and 3

Twenty more passes, ten and ten, on the tree of the
[first round](bug-hunt-2026-12-24.md) (`30c4ad52`), with the same aim: take a
claim the code makes about the hardware, find a better source, correct the claim
or the code. The third round also tried to refute what the second had found;
nothing it re-read was refuted, several findings were made more precise. What changed
is in the [CHANGELOG](../../CHANGELOG.md) entry of the day.

Two defects could cost a user a file: `pom2_cpm put` could write a directory
entry CP/M never reads, and a //c Plus FORMAT of a 3.5" disk failed after
wiping its first blocks.

## Passes

| Slice | What contradicted the code | Main sources |
|---|---|---|
| File systems, archives | CP/M's 48 entries; ProDOS's exchanged index halves; EOF past 128K; `nulib2 -ee` names; BinSCII | Microsoft's SoftCard II manuals, the parameter blocks of some forty CP/M disks, ProDOS 1.1.1 to 2.4.3 run as guests, NuLib2's source |
| Disk II | The phase lines a drive sees when it is enabled; what the 341-0010 dump is | Apple drawings 050-0005-01 and 050-0007-H, Sather's figures 9.10 and 9.11 |
| SmartPort, 3.5", CFFA, SCSI | Whole-turn writes; error codes, 524-byte calls; transfers past the end | The UniDisk, Liron and //c Plus ROMs run against each other, ATA-2, SanDisk's manual, Apple's SCSI card reference |
| Video | Flash on a //e; the Eve's HR switches; HGR paste of white | Sather's Table 8.3, the Eve's PLA fuse map and board photographs, Blazing Paddles' manual |
| Sound, speech | The Echo+'s chip select, speech port and filter; the Phasor's one-sided speech | A traced schematic of the Echo+, Applied Engineering's manual and disks |
| Printers, clocks | Resets, pitches and profiles of the Epson; VFU, VT, CAN; the ThunderClock's interrupt clear | Epson, C. Itoh, NEC and Apple manuals, a traced ThunderClock schematic |
| Serial, network | The //c's DCD and DSR; the Z8530; VSDrive's refusal; FujiNet's errors and redirects | Apple schematic 050-0093-A and IIc Technical Reference, Zilog's manual, ADTPro's client, the FujiNet firmware |
| Z80 cards, accelerators | IN and OUT on the SoftCard's bus; which cards Ctrl-Reset reaches | The cards' schematics and manuals, IIe Technical Reference Table 7-21 |
| //e bus, game port | A third button; nothing else | Photographs of the SWITCHES disk on a real enhanced //e, Technical Note #9 |
| Citations | See below | |

## How good are the grades

Forty [A] and [B] citations drawn at random were opened: 34 right, 3 imprecise,
1 read too far, 2 wrong. That is 3 errors in 40, 7.5 %; on a sample of that size
the true rate lies roughly between 2 and 20 %. The faults were page numbers and
editions rather than facts. Eight tests that rested on another emulator now cite
a primary document, and two that gave a false reason were corrected.

## What two more readers found in these corrections

Two passes tried to break the corrections before they were committed:

- a damaged session could make the 3.5" drive write outside its track, and a
  session saved near the end of a whole-turn write lost it;
- advice about a CP/M file that CP/M cannot see could destroy a live file of the
  same name: the two are now listed apart, `pom2_cpm --unseen` reaches the first;
- F12 left the Premium SoftCard's Z80 running over the next program's memory;
- a fresh ThunderClock wrote a session record 1.3.3 refuses.

All are fixed with a test. `uthernet2_w5100_smoke` failed 13 runs in 100 under
load, before this work too: the test did not wait for its own client.

## Left as it is, with the reason

- **TransWarp**: 20 microseconds at 1 MHz after a slot access is wrong (the
  firmware's own test needs about 50 ms). "About 1/2 second" rests on one
  article, and it would slow every program that uses the disk. Owner's choice.
- **FORMAT on POM2's own SmartPort bus drive** does not erase. A UniDisk writes
  zeros. Owner's choice, since it would wipe an image. A guest that runs the
  real ROM's FORMAT does erase.
- **80-column and double hi-res pictures start 7 dots early on a real //e**:
  documented, the picture is unchanged.
- **S.A.M.**: a read of its port latches the bus, because the board has no R/W
  contact ([A] photographs), but the latch's clock trace is not legible ([F]).
  An indexed store then adds a sample: 35.6 dB of signal over noise falls to
  about 27.5 dB. Owner's choice until a card is measured.
- **ThunderClock**: an interrupt handler that reads $C0n0 before $C0n8, as the
  manual's page 5-4 example does, gets one interrupt and no more. The traced
  schematic [B] says so; the manual disagrees with it.
- **AY-3-8910 noise after RESET**: the die's netlist and a measurement on an 8913
  disagree on the level; both are written down.

## Not verified

- No card, printer or machine was measured; no real Eve picture in `& GR 4` was
  found, and which jack of a Phasor carries the speech is unknown.
- A UniDisk's whole FORMAT ran only on a prototype: POM2 stops a program
  downloaded into the drive after 2.5 million cycles. The test formats a track.
- A 1.3.3 session saved within a few instructions of the changed SmartPort
  handler would resume wrongly. The copy loops kept their addresses.
- Two recorded corpus frames are out of date and were not recorded again:
  `service-disk-1` (the ][ flash rate, changed by the first round) and `Bandits`
  (since 2a8f5aa4, 24 November).
- About ninety tests still name an emulator and no primary source.
