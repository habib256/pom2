# Debugger: the replay witness, card by card

Before a Step Back or Run Back lands, what is compared with the present, what is left out and why, and what may a replay not do to the host?

Files: `src/EmulationController_TimeTravel.cpp` (`ReplayWitness`, `standsOn`), `src/SlotPeripheral.h` (`appendReplayWitness`, `appendReplayInput`, `hostMouseStandsAt`), `src/HostIoEpoch.h`, `src/Block512Backing.h`, `tests/card_replay_witness_cases.h`

The verbs themselves: [debugger-step-back.md](debugger-step-back.md).

## Why a check

A rewind frame does not hold everything that steers the machine: the host's time read by the No-Slot Clock, the phase of
the AppleWin mouse card's 60 Hz timer on a PAL machine, a 6522's "flag just set" bit, the sub-tick of an accelerated bus
clock. No list of barriers can promise to have fenced them all. So the present is witnessed first, and the replay, run
from the frame to the present, must stand on it exactly; otherwise the verb is given up, the machine put back from the
frame captured on the way in, and the way back closed until the machine has run on. Run Back checks every frame's replay:
the newest on the present, an older one on the next frame's recorded state, taken as that frame is restored.

## What is witnessed

Processor, cycle, the 64 KiB the CPU sees, and the RAM behind that view by physical address: main and, on a //e, the
selected aux bank, each with its language card (so a byte stored under RAMWRT or into a write-enabled bank under the ROM
counts, and the aux RAM the Premium SoftCard's Z80 runs in). A RamWorks card's other banks are one digest of their
backing store.

**Rule for a card**: compare only the part of its blob that machine time and the guest's accesses move and a restore puts
back exactly. A false refusal of an exact replay is worse than a missed difference.

| Card | Compared | Left out, and why |
|---|---|---|
| A card with a processor and a replay pacing | its pacing and its whole blob: a Z80 can stray in registers or memory the 6502 never sees | |
| Saturn 128K | switches, a digest of its banks | |
| Slinky | registers, a digest of its megabyte | |
| Videoterm, UltraTerm | window, control registers, 6845 file, a digest of the VRAM (stored into through `$CC00`, read back a quarter at a time) | |
| E-Z Color | VDP registers and latches, a digest of its 16 KB | `lastScanlineRendered` (a load re-seats it from the beam: a replay catching up in the lower border holds 191 where the run held 192); JP2, a setting the blob does not carry |
| Mockingboard (every variant), Phasor | 6522s whole, AY registers and bus latch, SSI263 registers and phoneme timer; the Phasor's mode latch | the 6522s' PB7 and port-A latch (not in the blob), the AYs' strobe counters, the audio thread |
| SSI263 card | its SSI263, the same way | |
| Echo+ (TMS5220) | speech chip, 6522 (PB7 and latch included, its blob carries them), AYs, the two machine-cycle phases | PSG synthesis, host-sample phase, DC blockers |
| Porte Parole | MEA8000, quartz remainder | |
| Passport MIDI | 6840 and 6850 | |
| A.L.F., four-DAC S.A.M. | registers (no read-back, but what they play) | |
| VidHD | its four latched IIgs registers | |
| Chat Mauve | FIFO, Eve switches, CPREG, RVB Graph colour registers (no read-back, but the picture) | |
| Uthernet I | registers, a digest of its PacketPage | RxMISS and BufEvent's RxMiss bit (a frame dropped for want of room writes them with no access and no exchange); its frame counters |
| Uthernet II | guest-written common and socket registers, a digest of its TX buffer; PTIMER counts with virtual DNS off (with the extension on, a fixed marker) | the RX ring, Sn_RX_RSR, Sn_IR / IR, Sn_SR, the TX pointers, UIPR / UPORT (host-fed, and zeroed for a socket a restore demotes to CLOSED) |
| Super Serial Card | 6551 command and control registers | what follows the peer |
| Grappler+, Grappler, Apple Parallel Interface | their whole blobs (a byte taken is printed, and printing empties the ring) | |
| MAME mouse card | 68705 (RAM included) and PIA | |
| AppleWin mouse card | protocol, position, clamps | |
| //c IOU mouse | lines and latches | the queued edge counts, into which `setHostMouse` banks motion while the machine stands still |

An SSI263's rate anchors (where the last RATEINF re-timing left the phoneme period) are not in its blob, and session
records keep their layout (v1.3.0's reader re-captures a loaded card and compares it with the record, so a tail would
refuse every session). The three cards that carry one put them beside the rewind frame as their replay pacing (`PACEn`,
never a file). A card with a pacing AND a witness is checked on both, not on its whole blob.

**Not witnessed, and why**

| Card | Reason |
|---|---|
| ThunderClock | it shifts the host's calendar |
| CCS 7710 | its control register is write-only; status and data come from the host side |
| DAN ][ | its answers are read from the SD image files at command time |
| 4play, SNES MAX | the host pads, which no device reports |
| TransWarp | every speed change is already a barrier |
| FujiNet | every call is an exchange |
| Disk and block cards | the media path; the Disk II gives where its two heads stand, and its pacing when it has one |
| Original S.A.M. | its blob is empty: a restore keeps the live DAC |

**Digests, not copies**: Run Back takes two witnesses per frame under the state lock, and copying the 10.5 MB of an 8 MB
RamWorks twice a frame is not affordable. `pom2::replayWitnessHash` runs at about memcpy speed (0.5 ms on an M1), beside
a frame restore that copies them anyway.

## Host input beside each frame

- The mouse cards' machine side is in the snapshot; their host side (pointer, button, motion banked and not yet polled:
  `SlotPeripheral::appendReplayInput`), the keyboard's (latch, strobe, held keys) and the game port's (paddles, buttons,
  Apple keys) are not. They are kept beside the ring (`keyboardAtFrame_`) and every frame restores the input it was
  captured with: a replay polls what the original run polled, not a pointer moved since the stop, and the MAME card's
  banked motion drains into the next frame as it did.
- A landing, and an abandon, then hands every mouse the LIVE pointer and button back (`reseatHostMice`,
  `SlotPeripheral::hostMouseStandsAt`) through `seedHostMouse`: the live counters become the baseline with no motion.
  Routing them would bank the whole distance and the absolute cursor sync would overshoot by it. A release made while
  stopped is seen at once; without it a drag goes on until the pointer next moves.
- A change counts as input arriving while the machine stands still: it closes nothing until the machine executes with it.
- The AppleWin card's input record carries the seed's pending button resync, which its SDK form leaves out; without it a
  step from the landing and a Step Back after it replay the button held. The //c IOU mouse's record carries its queued
  edge counts: it banks host motion into them (machine state, in the blob), and the blob alone drops motion made while
  stopped.
- A card processor's pacing rides in the frame itself (`PACEn`, [state-card-blobs.md](state-card-blobs.md)).

## A replay does not touch the host

`pom2::HostReplayMute` (`HostIoEpoch.h`), thread-local, held for the whole verb. What a card would exchange it still
counts (that is what abandons a replay that reached the outside), but nothing leaves or enters:

- Uthernet I and II neither poll nor pump their backend nor receive in raw mode (a restore drops what a replay pulled in,
  for good); the CS8900A sends no frame; the W5100 runs no socket command.
- Passport MIDI queues no byte for the port. The Super Serial Card hands its peer and printer tap nothing, takes nothing
  off the host's ring and does not service a VSDrive peer. FujiNet calls no device.
- The printer cards spool nothing (the media epoch still moves) and the ImageWriter's mechanism is not synced.

Bytes the ORIGINAL run exchanged are never owed: each is a replay barrier, so an exact replay exchanges nothing and a
diverging one is abandoned.

Left as they are: sound queues (a replay's AY and speaker events belong to a timeline the restore invalidates), the
cassette (refused while it plays; its recording is cut to the frame), the clock cards (they read the host's time; a
replay that reads another value is refused by the witness).

**Media writes.** A write to a medium the ring does not hold (a block image: HDV, CFFA, SmartPort, Liron, DAN ][, the
ProDOS host folder; a 3.5" image; a writable WOZ) is counted and NOT made (`pom2::replayWithholdsMediaWrite`,
`Block512Backing.h`, at each leaf before it changes a byte). An exact replay never makes one (the original's emptied the
ring), so the replay is abandoned and the medium is as it was. Made, the bytes would survive the abandon, which restores
the machine, never the medium, and the autosave would file a timeline the machine never ran. Disk II nibble images are
not withheld: the ring captures them, and an exact replay rewrites them.

## Tests

`card_snapshot_contract`:

- its out-of-sight cases, one per card a 6502 program can store into: a changing answer must refuse the Step Back, the
  same answer must land;
- its busy cases (`tests/card_replay_witness_cases.h`, NTSC and PAL): a 6522 T1 free-running interrupt on the
  Mockingboard, the Phasor and the Echo+ across every frame replayed; an SSI263 re-timed twice in a phoneme (SSI263 card,
  Sound II); the three mice with the pointer moved and the button released while stopped.
