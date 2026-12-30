// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// SmartPortBusDevice — an intelligent SmartPort drive, answered at the byte
// level of the bus.
//
// The Liron card's firmware and the //c's bank-1 firmware (the same
// routines, relocated: the Liron's $CA8A retry, $CCCF count check, $CDED
// scan and $CD5C error are the 32 KB //c rev 0's $CB00, $CE3F, $CF90 and
// $CECC) do not talk to a 3.5" mechanism. They talk to a UniDisk 3.5,
// which carries its own 65C02 and speaks a packet protocol over the disk
// port: PH1 + PH3 select the bus, PH0 is REQ, the IWM's data register carries
// the bytes, and the SENSE line is the device's ACK. This responder handles
// packets and block services. Liron delegates downloaded drive programs to
// the UniDisk's own CPU and ROM through the unit interface.
//
// [C] Everything here was read out of `roms/liron.rom` with POM2's own
// disassembler — the addresses in the comments are that dump's.
// [B] The host's half is confirmed by Apple's own commented listing of the
// //c's version (Protocol Converter Code for A//c, 04-JUN-85, page images):
// constants PAGES 7-8, REQ and /BSY steps PAGES 14 and 21, nine polls and
// sync table PAGE 19, INIT scan PAGE 46. The drive's half stays [C]:
//
//   $C800  send      PH1+PH3 up, mode $07, SEL, motor; poll SENSE HIGH 50x
//                    (timeout: carry set, no code — $C81B SEC / JMP $C949);
//                    REQ up; sync `3F CF F3 FC FF C3`; seven header bytes;
//                    odd section; groups; two checksum bytes; $C8. Then wait
//                    for SENSE LOW (the ack) within nine polls (else carry
//                    set: the $01 loaded at $C93B dies at $C949), and drop
//                    REQ ($C949). A failed send is retried by $CA8A, 3000
//                    times; what a call returns when they all fail is in
//                    `SmartPortCard::spExecute` (a unit that left the chain).
//   $C960  receive   PH1+PH3 up; wait SENSE HIGH (reply ready); REQ up; hunt
//                    for $C3 in thirty reads; header into $0051 down to $004B
//                    (dest, src, type, aux, status, odd count, group count,
//                    each AND #$7F); odd bytes; groups via the slot page's
//                    reader at $Cn21; checksum; $C8; then wait SENSE LOW
//                    ($C5E8) and drop REQ ($C5ED).
//   $CDED  INIT      bus reset ($C9E5), then one INIT per device from
//                    $CE19, dest = $81, $82…; the reply's
//                    status byte ($004D) zero means "more devices follow",
//                    anything else ends the scan; the count lands in $07F8,n.
//   $CBE6  calls     command packet contents = $42..$4A: command, parameter
//                    count, buffer, block (24-bit) — nine bytes (the unit
//                    is the packet's DESTINATION, $CD02 swaps it into $5A); a WRITE follows it with a $82 data packet of 512;
//                    the reply's status byte is the ProDOS result ($00 = OK,
//                    and for STATUS the four status bytes land at $45).
//
// The ACK line, which is where the first responder got stuck: it is HIGH
// whenever REQ is low (device ready), and goes LOW when a packet has been
// taken or a reply fully read — the host waits for that edge before it
// releases REQ, and the release is what makes the device ready again. It is
// a REQ/ACK handshake, not a "presence" flag, and modelling it as one meant
// the second transaction of every session found a device that had gone away.
//
// Wire encoding: every byte carries bit 7 (that is "byte ready" to the IWM
// shifter). Contents travel as an odd section — a high-bits byte then up to
// six bytes — and groups of seven behind their own high-bits byte, most
// significant first (bit 6 of the marker is bit 7 of the first byte). The
// checksum is the XOR of the header WIRE bytes and the decoded contents,
// sent as two 4-and-4 bytes; the receiver recovers ((chk2 << 1) | 1) & chk1.

#ifndef POM2_SMARTPORT_BUS_DEVICE_H
#define POM2_SMARTPORT_BUS_DEVICE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace pom2 {

/// One drive behind the responder. The bus does not care what backs the
/// blocks; it does care what the Device Information Block names, and that
/// name is a property of the drive, not of the disk in it.
class SmartPortBusUnit {
public:
    virtual ~SmartPortBusUnit() = default;
    virtual bool     hasMedia()       const = 0;
    virtual uint32_t blockCount()     const = 0;
    virtual bool     writeProtected() const = 0;
    virtual bool     readBlock (uint32_t block, uint8_t out[512]) = 0;
    virtual bool     writeBlock(uint32_t block, const uint8_t in[512]) = 0;
    /// UniDisk 3.5 (DIB type `$01`, subtype `$00`) vs hard disk (`$02`,
    /// `$20`). Independent of `hasMedia()`: an empty UniDisk is still a
    /// UniDisk, an ejected HDV is still a hard disk.
    virtual bool     isUnidisk35()    const = 0;
    /// The mounted medium's process-unique identity (`Disk35Image::mountId`,
    /// `Block512Backing::mountId`); 0 = unknown, which skips the check. A
    /// pending WRITE remembers it, so its data packet cannot land on a disk
    /// swapped in since — including from a snapshot FILE, whose identity
    /// belongs to another process and never matches.
    virtual uint64_t mediaIdentity()  const { return 0; }
    /// CONTROL code 4 (EJECT, TN SmartPort #2) reached this unit with a
    /// medium in it. The drive's owner takes the disk out on a thread that
    /// may do file I/O (`MountableMediaCard::requestGuestEject`); the bus
    /// only acknowledges. A fixed disk never gets the call.
    virtual void     requestEject() {}
    virtual uint8_t driveControl(uint8_t, size_t, const std::vector<uint8_t>&, uint8_t) { return 0x21; }
    virtual void driveStatus(uint8_t*) const {}
    /// A UniDisk took a call other than STATUS: the bytes STATUS $05 reports
    /// are cleared ([C] UniDisk ROM $E837-$E842, RAM $56-$5C).
    virtual void callAccepted() {}
    /// CONTROL $00 reached a UniDisk ([C] UniDisk ROM $ECF1).
    virtual void driveReset() {}
    /// False once the drive itself has left the cable. An empty
    /// mechanism still answers STATUS. On a numbered UniDisk chain
    /// an unknown destination gets no ACK ([C] UniDisk 3.5 ROM
    /// $EA46-$EA69), and the host firmware then retries, re-scans and
    /// re-sends the call to the LAST drive left — or returns $06 BUSERR when
    /// none is ([C] Liron ROM $CA76 / $CDED / $CD5C; run on the real EPROM in
    /// smartport_liron_parity). [F] The synthetic HDV path answers an
    /// unknown destination with a BADUNIT ($11) reply instead: no drive
    /// answers a packet addressed to another (UniDisk ROM, above), so this is
    /// POM2's, kept because `smartport_bus_device` and
    /// `smartport_bus_blob_compat` pin it. A Liron call to an HDV unit that
    /// left the chain therefore returns $11 at once where silence would give
    /// the firmware's path. Settled by: the ROM of a real SmartPort hard
    /// disk, or a capture of one on a chain.
    virtual bool     present() const { return true; }
    /// Is this unit a drive on the cable when the host's INIT scan comes?
    /// A unit that is not takes no chain number: the scan numbers the
    /// drives that ARE there 1, 2, 3… in cable order, with no hole for a
    /// missing one ([B] Apple IIc Technical Reference, SmartPort; [C] Liron
    /// INIT scan `$CDED`). Asked only at INIT: once numbered, a unit keeps
    /// its number until the next bus reset whatever happens to its bay —
    /// that is `present()`'s business. True by default, so an owner whose
    /// list is already the chain (`SmartPortCard`, which drops a bay with no
    /// drive before handing the list over) is numbered exactly as before.
    virtual bool     joinsChainAtInit() const { return true; }
};

class SmartPortBusDevice {
public:
    /// Fourteen since 2026-09-11 (eight from 2026-09-08, four before). The
    /// //c's rear port carries the slot-5 card's units (eight by default, up to fourteen); the
    /// Liron's chain goes to fourteen — the most ProDOS 8 can list, measured:
    /// the firmware's INIT scan numbers sixteen without complaint, ProDOS
    /// 8 2.4 stops at a full 14-entry device table (`liron_chain`).
    static constexpr int kMaxUnits = 14;

    /// Units are non-owning and 0-based; the bus numbers them 1-based, in
    /// chain order. `count` is how many the INIT scan will find.
    void setUnit(int index, SmartPortBusUnit* unit);
    void setUnitCount(int count);
    int  unitCount() const { return unitCount_; }

    bool bayAssigned(int index) const {
        return index >= 0 && index < unitCount_ && ids_[index] != 0;
    }
    bool unitHasMedia(int index) const;

    // ── Bus-side events, from whoever owns the IWM registers ─────────────
    /// The bus reset below plus the diagnostics counters: a power cycle, and
    /// the //c port's RESET (its //c+ ROM INITs again after one —
    /// `iic_external_smartport` G). Not a Liron's RESET, whose firmware sends
    /// no INIT after it, so the chain keeps its numbers (LironCard::onReset).
    void reset();
    /// The bus reset alone (PH0 + PH2 raised together, $C9E5): protocol
    /// state AND the host-assigned chain numbers go, the diagnostics
    /// counters stay. Only the host's own reset line may call this.
    void busReset();
    /// Drop whatever exchange is in flight — a half-received frame, a reply
    /// nobody read, a WRITE waiting for its data packet — WITHOUT forgetting
    /// the chain numbers. This is what a media change under a transaction
    /// needs: the frame must not be spliced with the next one, but the host
    /// has not re-run its INIT scan, so its numbering still stands.
    void abortTransaction();
    /// A byte the host wrote to the data register in write mode while the
    /// device was addressed.
    void hostWrote(uint8_t wire);
    /// The host read the data register in read mode. Returns true and the
    /// byte when the device is driving one.
    bool hostReads(uint8_t& out);
    /// What the host's read of the data register (read mode) returns: the
    /// device's next byte; $00 ("nothing yet") while a reply is on the wire
    /// but already consumed; and $FF when there is NO reply at all.
    ///
    /// That last case is not a corner. [C] The firmware's receive loop
    /// (`$CA02: LDA $C08C,X / BPL / DEY / BMI error` in the //c rev 0's bank 1,
    /// `$C987` in the Liron) waits for a byte with bit 7 set and only then counts it
    /// against its 30-byte timeout — a register stuck at $00 never reaches
    /// the counter, and the call never returns. Every path where the
    /// responder deliberately sends nothing (an aborted transaction after a
    /// media change, a bad checksum, an unexpected or empty packet) froze
    /// the guest for good (bug hunt 2026-09-16). An idle bus reads as $FF on
    /// the wire, which the loop counts, and after 30 of them it takes its own
    /// error path and retries.
    /// ([B] IWM spec rev 19 page 3 reads an idle line as zeros: $FF is POM2's way
    /// out of those cases. A UniDisk's CONTROL $00 is $00: serveWriteData.)
    uint8_t readDataRegister();
    /// The ACK line — bit 7 of the status register while addressed.
    bool sense();
    /// REQ (PH0) changed level.
    void reqChanged(bool high);
    /// True while a transaction is in flight, so the owner keeps routing the
    /// data register here even after the phase lines have moved.
    bool active() const;
    /// True when the transaction in flight names one of the units in
    /// `unitMask` (bit i = unit slot i): a pending WRITE's target, or the
    /// destination of a frame whose header has arrived. A frame that has not
    /// named its target yet, and a reply already built, involve nobody —
    /// the former is served against the units as they are when it completes,
    /// the latter was read before the change.
    bool transactionInvolves(unsigned unitMask) const;
    /// The units in `unitMask` gained or lost their medium. The protocol is
    /// NOT interrupted: a drive whose disk is ejected is still on the chain,
    /// still acknowledges, and answers "offline" — which `serveCommand` and
    /// `serveWriteData` already do against the units as they are. The one
    /// thing a change can corrupt is a WRITE whose command was taken before
    /// it and whose data packet arrives after: that data must not land on a
    /// disk mounted in between, so the write is refused with an error reply.
    ///
    /// This used to abort the transaction outright, on ANY change. That broke
    /// the handshake — the host waited for an ACK or a reply that never came,
    /// and the //c hung for good — and a mount in bay 2 failed a write on
    /// bay 1, which a real two-drive chain never does (bug hunt 2026-09-16).
    void mediaChanged(unsigned unitMask);

    /// How far the last exchange got, for tests and diagnostics.
    struct Progress {
        bool     probeAnswered  = false;  // SENSE was read high while idle
        bool     commandTaken   = false;  // a command packet completed
        bool     packetParsed   = false;  // …and decoded
        bool     replyDelivered = false;  // a reply was read to its last byte
        std::size_t commandBytes = 0;     // wire bytes of the last packet
        std::size_t bodyBytes    = 0;     // decoded contents of the last one
        uint8_t     commandByte  = 0xFF;  // last command number
        int         transactions = 0;     // replies armed
        int         blocksRead   = 0;
        int         blocksWritten = 0;
        int         badChecksums = 0;    // frames refused for their checksum
    };
    const Progress& progress() const { return progress_; }
    /// The chain bay a packet addressed to `chainNumber` reaches, or -1 —
    /// the INIT numbering as it stands, for tests and diagnostics.
    int bayForChainNumber(uint8_t chainNumber) const {
        const SmartPortBusUnit* u = unitFor(chainNumber);
        for (int i = 0; u && i < unitCount_; ++i)
            if (units_[static_cast<std::size_t>(i)] == u) return i;
        return -1;
    }

    // ── Snapshot / rewind ────────────────────────────────────────────────
    /// Everything a transaction in flight needs to resume after a restore:
    /// the frame being received, the reply being read and where in it, the
    /// REQ/ACK state, the pending WRITE, the host-assigned chain numbers.
    /// The rewind ring snapshots every frame and a block transfer spans
    /// several, so "start clean on restore" meant a rewind landing inside
    /// one handed the firmware an empty reply and an I/O error.
    void   appendSnapshotState(std::vector<uint8_t>& out) const;
    /// Returns the bytes consumed, 0 when the blob is absent or malformed
    /// (state is left reset in that case).
    std::size_t loadSnapshotState(const uint8_t* data, std::size_t n);
    /// The medium a pending WRITE was addressed to — the LAST eight bytes of
    /// the blob above. A session rebases it onto its own copy of that disk
    /// (LironCard::appendSessionRuntime), whose mount id is new.
    uint64_t pendingMediaIdentity() const { return pendingMedia_; }
    void     setPendingMediaIdentity(uint64_t id) { pendingMedia_ = id; }

    static bool trace();

private:
    std::array<SmartPortBusUnit*, kMaxUnits> units_{};
    int unitCount_ = 0;
    // One bit per physical UniDisk, independent of chain numbering.
    uint16_t singleSided_ = 0;
    static_assert(kMaxUnits <= 16);
    // Chain numbers are ASSIGNED by the host: each INIT it sends names the
    // next device down the chain, and the number it carries is whatever the
    // host's own scan reached — 1 on a Liron or a //c, 2 on a //c+ whose
    // internal MIG drive is device 1. A device does not know its number
    // until told, so neither does this one.
    std::array<uint8_t, kMaxUnits> ids_{};   // 0 = not yet assigned
    // One past the last slot that took a number — the INIT scan's cursor.
    // On a chain where every slot joins (the //c's, and every chain before
    // 2026-12-02) it is also the count, so the snapshot's byte is what it
    // always was; on a Liron whose empty bays sit out (`joinsChainAtInit`)
    // the table is sparse and this still names the last numbered slot,
    // which is what `loadSnapshotState`'s truncation check reads.
    int assigned_ = 0;
    /// A null slot joins, as every slot did before the rule existed.
    bool joins(int index) const;
    /// The `n`-th joining slot (1-based), or -1 — "count from 1" for a
    /// host that never sent INIT.
    int nthJoining(int n) const;

    // Receive side: raw wire bytes since the last packet boundary. The frame
    // is delimited by its own counts — $C8 can also be a data byte ($48 with
    // bit 7) — so completion is decided from the header, not by hunting.
    std::vector<uint8_t> rx_;
    // A WRITE arrives as two packets: the command, then the data. Between
    // them the device acks, the host drops REQ, and sends the second with a
    // fresh probe — which needs ACK high again with no reply to offer.
    bool    pendingWrite_ = false;
    uint8_t pendingUnit_  = 0;
    /// The pending WRITE's unit changed medium after the command was taken:
    /// refuse its data packet (see mediaChanged). Bit 0x20 of the snapshot's
    /// flags byte — older blobs carry 0 there.
    bool    staleWrite_   = false;
    /// A refused frame (including a UniDisk phase or destination mismatch): the drive
    /// gives no ACK and ignores the wire until REQ falls ([C] UniDisk 3.5
    /// ROM $EAFD -> $EA69). Snapshot flag bit 0x40.
    bool    discardUntilReqLow_ = false;
    /// The pending call's command. Bit 7 set: its parameter count was wrong,
    /// and the data packet is answered $04. No command number reaches $80.
    uint8_t pendingCmd_   = 0;
    uint32_t pendingBlock_ = 0;
    /// `mediaIdentity()` of the pending WRITE's unit when it was taken.
    uint64_t pendingMedia_ = 0;

    // Reply side.
    std::vector<uint8_t> reply_;
    std::size_t          replyPos_    = 0;
    bool                 replyArmed_  = false;   // built, waiting for REQ low
    bool                 replyExposed_ = false;  // readable
    bool                 sense_ = true;
    bool                 req_   = false;

    Progress progress_;

    void onPacketComplete();
    void buildReply(uint8_t status, const uint8_t* contents, std::size_t n,
                    bool dataPacket);
    void serveCommand(const std::array<uint8_t, 7>& header,
                      const std::vector<uint8_t>& body);
    void serveWriteData(const std::vector<uint8_t>& body);
    SmartPortBusUnit* unitFor(uint8_t chainNumber) const;
};

}  // namespace pom2

#endif  // POM2_SMARTPORT_BUS_DEVICE_H
