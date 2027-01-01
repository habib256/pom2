# Apple II SCSI Card: targets, 5380 and card logic

What the SCSI disks answer, how the 5380 handshakes, and what the card's own logic does on the slot bus.

Files: `src/scsi/` (`ScsiBus` runs the phases and the messages, `AppleScsiCard::DiskTarget` the commands, `Ncr5380` the chip). Media write-back: docs/dev/storage-mount.md § Eject and flush: three phases, plus phase 0

[B] X3.131-1986 (SCSI-1) and X3.131-1994 (SCSI-2); pages in the code.

## Targets

- **Messages.** ATN is answered with MESSAGE OUT after the selection and after any byte of a later
  phase, which then goes on where it was. IDENTIFY, ABORT, BUS DEVICE RESET, NO OPERATION and
  MESSAGE REJECT are taken; the rest, extended messages included, gets MESSAGE REJECT. ABORT and
  BUS DEVICE RESET free the bus with no status. A WRITE reaches the image only once its last byte
  is in, so an aborted one changes nothing. Apple's ROM never raises ATN.
- **Selection.** A target stays silent when more than two ID bits are on the bus ([B] X3.131-1986
  § 5.1.3.3, page image).
- **Units.** One disk per target, unit 0. The unit is IDENTIFY's, else the CDB's. Another unit
  answers INQUIRY with `$7F`, REQUEST SENSE with key 5, ASC `$25`, and refuses the rest. An empty
  bay stays off the bus.
- **Snapshot record.** Version 1, plus 1 with the pending UNIT ATTENTIONs, plus 2 with the state of
  the messages (unit, phase to go back to, partial message).

| Command | Behaviour |
|---|---|
| FORMAT UNIT `$04` | keeps the blocks: the standard does not say whether they change. Nothing is written, so the rewind epoch does not move. A list of defects is refused |
| MODE SENSE `$1A` | one block descriptor, which the ROM's Set Block Size sends back |
| MODE SELECT `$15` | accepts what is already in force |
| VERIFY `$2F` | reads, or compares with BytChk; writes nothing |

**Trap**: [C] a ProDOS FORMAT call to 341-0437-A sends FORMAT UNIT, then writes a partition map in
blocks 0-2 and starts the volume at block `$40`: a flat `.hdv` becomes a partitioned disk.

## NCR 5380 (`Ncr5380`)

[B] NCR SP-1051:

- **Pseudo-DMA send**: the 5380 holds ACK, and raises DRQ, until DACK cycles again or DMA MODE is
  reset, the last byte included (pp. 25 and 28, page images; `SendByte`). A send needs ASSERT DATA
  BUS (p. 14), or the target reads zeros.
- **Receive**: ACK answers REQ without waiting for DACK (p. 30, T9, page image; `WatchReq`): the
  byte is in the Input Data Register when DRQ rises, and a transfer stopped there has spent it.
- **MONITOR BUSY** set: a loss of BSY resets ICR bits 0-5 and DMA MODE (pp. 13 and 16,
  `CheckBusy`). DMA MODE cannot be set on a free bus (p. 14).

## The card's own logic

[B] Two schematics traced from real Rev C cards, Jerzy Sobola's (2005) and GG Labs' A2SCSI-A01
(images read):

- `$C0nE` drives D7 alone (DRQ); pull-ups make D0-D6 read 1: `$7F` or `$FF`.
- The decoder has no R/W input: a read of `$C0nA` clocks the bank latch (it takes `$FF`, derived
  from the pull-ups) and one of `$C0nB` resets the 5380.
- EOP is tied high and the 5380's IRQ and READY go nowhere: END OF DMA reads 0 and no interrupt
  reaches the slot.
- **Not modelled: the DMA window.** [C] The two PALs' fuse maps: a write to `$C0nC`, or RESET, lets
  a start register turn `$C800-$CBFF` into the 5380's DMA port, with RDY held until DRQ; a write to
  `$C0nD` forbids it. Apple's ROM 341-0437-A writes `$C0nD` first, each time, and never `$C0nC`.

Pinned by `apple_scsi_firmware` (`messagesAndUnits` needs no ROM).
