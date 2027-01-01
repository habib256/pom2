# Microsoft Z-80 SoftCard II

How the SoftCard II's mailbox and boot mode work, and how its 6502 BIOS calls appear in the OS-call trace.

Files: `src/SoftCardIICard.h`, `src/SoftCardIICard.cpp`, `src/SoftCard2Protocol.h`, `src/SoftCard2Protocol.cpp` · Z80 core: [cpu-z80.md](cpu-z80.md)

Catalog key `softcard2`: a 6 MHz Z80 on 64 KB of its own, the Applicard's design
rather than the SoftCard's. **Not a bus master**: both CPUs run all the time and
meet only at an AMD Am2950 bidirectional latch, so it is paced by
`advanceCycles` like the [Workstation Card](card-workstation.md), not by `dmaRun`. No MAME model; ported from izapple2's
`cardZ80Softcard2.go` (GPL-3.0) and checked against Microsoft's CP/M 2.28B for
the card, which boots to `A>` on a //e with the card in slot 4.

## Registers

| 6502 (DEVSEL, A0-A1) | | Z80 (any port, A0) | |
|---|---|---|---|
| read `$C0n0` | byte from the Z80, empties it | `IN` even | byte from the 6502, empties it |
| read `$C0n1` | status: b7 Z80 byte waiting, b0 own byte not taken | `IN` odd | the same, mirrored |
| write `$C0n0` | byte for the Z80 | `OUT` even | byte for the 6502 |
| write `$C0n3` | resets the Z80 and the latches | | |

## Boot mode (reset → first `OUT`)

- The card's RAM is empty, so every Z80 read below `$8000`, opcode fetches
  included, takes the 6502's latch: CP/M's 6502 loader feeds the Z80 its first
  code that way. A write below `$8000` goes back to the 6502 only (A15 low is the
  mailbox: sbabcoc's SoftCard2 HARDWARE-REFERENCE.md; izapple2 also stores it in
  RAM, and no known code tells them apart).
- A read on an empty latch holds the Z80 (its WAIT line): the instruction is
  undone and re-run, with the bytes it already took replayed (`fetched_`, in the
  snapshot). A held Z80 loses its time.
- The first `OUT` ends boot mode and is not delivered.

## 6502 BIOS calls in the trace

Under CP/M the Z80 asks the 6502 for every sector, character and screen operation
through the mailbox: 17 commands, names from Microsoft's manual, byte counts from
sbabcoc's SoftCard2 HARDWARE-REFERENCE.md. `SoftCard2Protocol` reads the byte
stream into the OS-call trace (command, Z80 parameters, 6502 reply; READSEC adds the sector only on
status 0, WRITESLOT's character follows the reply) and writes one line per call
(`SC2  READSEC S6,D1 T17 sector 0 -> ok`), fed only while the trace's observer is
on the Z80. The boot's own transfers are 6502 → Z80 only; an idle decoder ignores
them.

**The mailbox has no framing**, and a parameter read as a command can make a whole
call that never happened, so the decoder can be *lost*:

- The decoder is host-side, not in the blob: every restore (rewind, Step Back's
  replays, an abandoned one, a session) leaves it lost (`loseStep`). A stray byte,
  or one more than a call takes, is said once and loses the step the same way
  (silently dropping it would leave a console poll, STATSLOT, out of step for as
  long as it polls).
- A lost decoder prints nothing. It drops a call the moment the bytes contradict
  it (a 6502 byte before the parameters are in, a Z80 byte while the reply is owed,
  read in turn as a possible command).
- It is back in step after a call read whole that ended on the 6502's reply. That
  call is not printed (a line feed and the next WRITESLOT fit a FORMAT); the next
  one is.

## Tests

`softcard2_card`: the boot half needs `disks_5.4/dsk/softcard2_cpm228b.dsk` (in
the test-media archive) and also boots it on a ][+ whose console is a Videx
Videoterm in slot 3. It pins the loader's slot table at Z80 `$F3B9-$F3BF` (CCS
7710 = 3, Super Serial = 6, Disk II = 2), the BIOS extension words at
`$F38E-$F395` (`$0D54 $0D44 $1600 $DB00`, as sbabcoc measured), and the
[CCS 7710](card-ccs7710.md) CP/M side: ^P sends DIR to the 6850.
