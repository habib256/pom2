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

#include "SmartPortBusDevice.h"

#include "LironCommand.h"

#include <algorithm>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pom2 {

namespace {

constexpr std::size_t kBlockBytes = 512;

// SmartPort call numbers ([B] Apple IIc Technical Reference, 2nd ed., pp. 221-227), and which of
// them the firmware follows with a data packet ([C] roms/liron.rom $CDE3, bit 7).
constexpr uint8_t kCmdStatus  = 0x00;
constexpr uint8_t kCmdRead    = 0x01;
constexpr uint8_t kCmdWrite   = 0x02;
constexpr uint8_t kCmdFormat  = 0x03;
constexpr uint8_t kCmdControl = 0x04;
constexpr uint8_t kCmdInit    = 0x05;
constexpr uint8_t kCmdReadCh  = 0x08;
constexpr uint8_t kCmdWriteCh = 0x09;
/// In pendingCmd_: the count was wrong (see the header).
constexpr uint8_t kBadCountFlag = 0x80;

// [B] Apple's Protocol Converter listing for the //c (04-JUN-85, PAGE 45, page
// image): bit 7 of parmctab, "data send", is set for Write, Control and
// CharWrite only. [C] Liron ROM $CDE3 holds the same table.
bool dataFollows(uint8_t cmd)
{
    return cmd == kCmdWrite || cmd == kCmdControl || cmd == kCmdWriteCh;
}

// SmartPort result codes.
constexpr uint8_t kErrBadCmd    = 0x01;
constexpr uint8_t kErrBadPCnt   = 0x04;
constexpr uint8_t kErrBadUnit   = 0x11;
constexpr uint8_t kErrBadCtl    = 0x21;
constexpr uint8_t kErrIo        = 0x27;
constexpr uint8_t kErrWriteProt = 0x2B;
constexpr uint8_t kErrBadBlock  = 0x2D;
constexpr uint8_t kErrOffline   = 0x2F;

// Packet types, as they appear in the header before the wire's bit 7.
constexpr uint8_t kTypeCommand = 0x00;
constexpr uint8_t kTypeStatus  = 0x01;
constexpr uint8_t kTypeData    = 0x02;

constexpr uint8_t kPacketBegin = 0xC3;
constexpr uint8_t kPacketEnd   = 0xC8;

/// Decode one packet's contents from its wire bytes (header already known).
/// `p` points just past the seven header bytes.
bool decodeContents(const uint8_t* p, std::size_t avail, uint8_t oddCount,
                    uint8_t groupCount, std::vector<uint8_t>& body,
                    uint8_t& checksum)
{
    body.clear();
    // The odd section is the remainder of a 7-byte grouping, so 0..6 — and
    // the high-bits marker only carries six of them (bit 6 down to bit 1).
    // A header claiming more is not a packet this bus can carry, and taking
    // it at its word shifted `high` by up to 127 places: undefined behaviour
    // on the int promotion, reachable from any guest that writes a header
    // byte of its own to $C0nD. Refuse the frame (no ACK: onPacketComplete);
    // the sender's retry loop handles a rejected packet, which is the right
    // recovery for a garbled one anyway (bug hunt #9).
    if (oddCount > 6) return false;
    std::size_t i = 0;
    if (oddCount) {
        if (i >= avail) return false;
        const uint8_t high = p[i++];
        for (int k = 0; k < oddCount; ++k) {
            if (i >= avail) return false;
            const uint8_t bit = static_cast<uint8_t>((high << (k + 1)) & 0x80);
            const uint8_t b   = static_cast<uint8_t>((p[i++] & 0x7F) | bit);
            body.push_back(b);
            checksum ^= b;
        }
    }
    for (int g = 0; g < groupCount; ++g) {
        if (i >= avail) return false;
        const uint8_t high = p[i++];
        for (int k = 0; k < 7; ++k) {
            if (i >= avail) return false;
            const uint8_t bit = static_cast<uint8_t>((high << (k + 1)) & 0x80);
            const uint8_t b   = static_cast<uint8_t>((p[i++] & 0x7F) | bit);
            body.push_back(b);
            checksum ^= b;
        }
    }
    return true;
}

/// Append `n` (1..7) bytes as one section: the high-bits marker, then the
/// bytes with bit 7 forced. The firmware's own tables at $CA27/$CA37/$CA47/
/// $CA57 hold nothing but $80/$00 masks keyed on the marker's bits ([C] roms/liron.rom).
void appendSection(std::vector<uint8_t>& out, const uint8_t* data, int n)
{
    uint8_t high = 0x80;
    for (int k = 0; k < n; ++k)
        if (data[k] & 0x80) high |= static_cast<uint8_t>(0x40 >> k);
    out.push_back(high);
    for (int k = 0; k < n; ++k)
        out.push_back(static_cast<uint8_t>(data[k] | 0x80));
}

}  // namespace

bool SmartPortBusDevice::trace()
{
    static const bool on = std::getenv("POM2_TRACE_SMARTPORT_BUS") != nullptr;
    return on;
}

void SmartPortBusDevice::setUnit(int index, SmartPortBusUnit* unit)
{
    if (index < 0 || index >= kMaxUnits) return;
    units_[static_cast<std::size_t>(index)] = unit;
}

void SmartPortBusDevice::setUnitCount(int count)
{
    if (count < 0) count = 0;
    if (count > kMaxUnits) count = kMaxUnits;
    unitCount_ = count;
}

bool SmartPortBusDevice::unitHasMedia(int index) const
{
    if (index < 0 || index >= unitCount_) return false;
    const SmartPortBusUnit* u = units_[static_cast<std::size_t>(index)];
    return u && u->hasMedia();
}

SmartPortBusUnit* SmartPortBusDevice::unitFor(uint8_t chainNumber) const
{
    // `ids_[i] == 0` means "this slot was never assigned a number". A packet
    // addressed to device 0 is not a thing on the wire (0 is the host's own
    // number — see buildReply's header) but a match on it would hand out a
    // unit nobody named.
    SmartPortBusUnit* u = nullptr;
    for (int i = 0; i < unitCount_ && !u; ++i)
        if (ids_[static_cast<std::size_t>(i)] != 0 &&
            ids_[static_cast<std::size_t>(i)] == chainNumber)
            u = units_[static_cast<std::size_t>(i)];
    // No INIT seen (a host that skips the scan): count from 1 over the drives
    // on the cable, as a chain freshly powered next to a Liron would be
    // numbered.
    if (!u && assigned_ == 0) {
        const int i = nthJoining(chainNumber);
        if (i >= 0) u = units_[static_cast<std::size_t>(i)];
    }
    return (u && u->present()) ? u : nullptr;
}

bool SmartPortBusDevice::joins(int index) const
{
    const SmartPortBusUnit* u = units_[static_cast<std::size_t>(index)];
    return !u || u->joinsChainAtInit();
}

int SmartPortBusDevice::nthJoining(int n) const
{
    if (n < 1) return -1;
    for (int i = 0; i < unitCount_; ++i)
        if (joins(i) && --n == 0) return i;
    return -1;
}

void SmartPortBusDevice::reset()
{
    busReset();
    singleSided_ = 0;
    progress_ = Progress{};
}

void SmartPortBusDevice::busReset()
{
    // The wire's own reset (PH0 + PH2 high, PH1 + PH3 low; $C9E5 in the Liron
    // dump): the
    // chain forgets its numbers because the host is about to re-run the INIT
    // scan that assigns them.
    ids_.fill(0);
    assigned_ = 0;
    abortTransaction();
}

void SmartPortBusDevice::abortTransaction()
{
    // Protocol state only — the chain NUMBERS survive. They are the host's
    // assignment and only a real bus reset followed by a fresh INIT scan can
    // change them. Dropping them here made `unitFor` fall through to its
    // "count from 1" guess, which is right for a Liron or a //c and wrong for
    // a //c+, whose external chain starts at 2 (its MIG drive is device 1):
    // a media change in the OTHER bay silently re-pointed device 2 at the
    // second unit, so the next WRITE landed on the wrong disk.
    rx_.clear();
    discardUntilReqLow_ = false;
    reply_.clear();
    replyPos_     = 0;
    replyArmed_   = false;
    replyExposed_ = false;
    pendingWrite_ = false;
    staleWrite_   = false;
    pendingMedia_ = 0;
    pendingCmd_   = 0;
    pendingUnit_  = 0;
    pendingBlock_ = 0;
    sense_        = true;
    req_          = false;
}

bool SmartPortBusDevice::active() const
{
    // A partial frame counts only while REQ carries it. The drive that keeps
    // one (reqChanged) is stuck in its own receive loop; it does not hold
    // the host's bus. Counted whatever REQ said, a frame cut short left the
    // //c's rear port claiming every $C0E0-$C0EF access: the Disk II read
    // $FF and its data writes fed this buffer instead of the 5.25" disk,
    // until a later frame completed it or a RESET came (bug hunt 2026-12-03).
    return (!rx_.empty() && req_) || replyArmed_ || replyExposed_ || pendingWrite_ ||
           !sense_;
}

bool SmartPortBusDevice::transactionInvolves(unsigned unitMask) const
{
    if (!active() || unitMask == 0) return false;
    int target = -1;                              // chain number
    if (pendingWrite_) {
        target = pendingUnit_;
    } else {
        std::size_t k = 0;
        while (k < rx_.size() && rx_[k] != kPacketBegin) ++k;
        if (k + 1 < rx_.size()) target = rx_[k + 1] & 0x7F;
    }
    if (target < 0) return false;                 // not named yet
    // The same mapping `unitFor` uses, as a slot index.
    for (int i = 0; i < unitCount_; ++i)
        if (ids_[static_cast<std::size_t>(i)] != 0 &&
            ids_[static_cast<std::size_t>(i)] == target)
            return (unitMask >> i) & 1u;
    if (assigned_ == 0) {
        const int i = nthJoining(target);
        if (i >= 0) return (unitMask >> i) & 1u;
    }
    // A number no slot answers to: nothing of ours can be corrupted, but the
    // frame is going nowhere anyway — let it go.
    return true;
}

void SmartPortBusDevice::mediaChanged(unsigned unitMask)
{
    if (pendingWrite_ && transactionInvolves(unitMask)) staleWrite_ = true;
}

bool SmartPortBusDevice::sense()
{
    if (sense_ && !active()) progress_.probeAnswered = true;
    return sense_;
}

void SmartPortBusDevice::reqChanged(bool high)
{
    if (high == req_) return;
    req_ = high;
    if (high) return;
    discardUntilReqLow_ = false;
    // REQ released. Whatever the host was doing is over: a packet it sent
    // has been acknowledged, or a reply it read is consumed. Either way the
    // device is ready again, and if it has an answer waiting, this is when
    // it goes on the wire — the receive routine's first act is to wait for
    // SENSE HIGH ($C97D), then raise REQ and start reading.
    if (replyExposed_ && replyPos_ >= reply_.size()) {
        reply_.clear();
        replyPos_     = 0;
        replyExposed_ = false;
    }
    if (replyArmed_) {
        replyArmed_   = false;
        replyExposed_ = true;
        replyPos_     = 0;
    }
    // A frame the host did not FINISH is NOT dropped when REQ falls: the
    // drive keeps it, and the bytes of the host's next attempt complete it.
    // [C] UniDisk 3.5 drive ROM (A2M2053, 8 KB, 65C02; sha256 9f9f9160…3cce,
    //     mirrors.apple2.org.za › Apple UniDisk 3.5 › ROM Images; read
    //     2026-12-03 through a da65 disassembly based at $E000). Its receive
    //     routine waits for REQ at $EC08 (`lda $0A0E / bpl`), then looks for
    //     $C3 with a TIMED read ($EAF0, 20 polls; on a timeout it waits for
    //     REQ low at $EA69 and starts over) — but once $C3 is in, the header
    //     and the data are read by $EAE4 / $EA96 / $EA9E, `lda $0A0C / bpl`
    //     with NO timeout and NO look at REQ. A host that stops there leaves
    //     the drive inside that loop; the retry's sync bytes and packet are
    //     swallowed as the rest of the old one, the checksum fails ($EAFD),
    //     no ACK is given ($88 to the port is the success path only, $EAD5),
    //     and the attempt after that is clean. That is this responder's
    //     behaviour (the missing ACK since 2026-12-19: onPacketComplete). (Grade C: the device's own firmware, read,
    //     not a capture — but the UniDisk IS that firmware. A "fix" of
    //     2026-12-03 cleared the frame here, on an [F]; it was taken back the
    //     same day once the ROM was read.)
    // What must NOT follow from a kept frame is the BUS: see active().
    sense_ = true;
    if (trace()) std::fprintf(stderr, "[SPBUS] REQ low -> ready%s\n",
                              replyExposed_ ? ", reply on the wire" : "");
}

void SmartPortBusDevice::hostWrote(uint8_t wire)
{
    // Between the end marker and REQ dropping the sender writes one more
    // byte ($C933 stores the drained handshake). Nothing after a completed
    // frame belongs to it — and that includes the reply just armed for it,
    // which an earlier draft threw away here.
    if (!sense_ && rx_.empty()) return;
    // A refused frame: the drive looks at nothing until REQ falls ($EA69).
    if (discardUntilReqLow_) return;
    // A reply the host abandoned part-way dies with the next packet: [C] Liron
    // ROM $CABD-$CAD8 gives up after five receives, and the next call sends one.
    if (replyExposed_) {
        reply_.clear();
        replyPos_ = 0;
        replyArmed_ = replyExposed_ = false;
    }

    rx_.push_back(wire);
    if (trace()) std::fprintf(stderr, "[SPBUS] host -> %02X\n", wire);

    // Frame complete? Find the begin marker, then let the header say how
    // long the rest is.
    std::size_t start = 0;
    while (start < rx_.size() && rx_[start] != kPacketBegin) ++start;
    if (start >= rx_.size()) {
        // Only sync bytes so far. Keep the buffer from growing on a host
        // that streams $FF for ever.
        if (rx_.size() > 16) rx_.erase(rx_.begin(), rx_.end() - 8);
        return;
    }
    const std::size_t have = rx_.size() - start - 1;
    if (have < 7) return;
    const uint8_t oddCount   = static_cast<uint8_t>(rx_[start + 6] & 0x7F);
    const uint8_t groupCount = static_cast<uint8_t>(rx_[start + 7] & 0x7F);
    const std::size_t expected =
        7 + (oddCount ? 1 + oddCount : 0) + static_cast<std::size_t>(groupCount) * 8
        + 2 + 1;
    if (have < expected) return;
    if (start) rx_.erase(rx_.begin(), rx_.begin() + static_cast<long>(start));
    onPacketComplete();
}

void SmartPortBusDevice::onPacketComplete()
{
    // rx_[0] == $C3, then the header.
    std::array<uint8_t, 7> header{};
    uint8_t checksum = 0;
    for (std::size_t h = 0; h < 7; ++h) {
        header[h] = static_cast<uint8_t>(rx_[1 + h] & 0x7F);
        checksum ^= rx_[1 + h];                  // header folds in as WIRE bytes
    }
    std::vector<uint8_t> body;
    const std::size_t contentsAt = 8;
    const bool ok = decodeContents(rx_.data() + contentsAt,
                                   rx_.size() - contentsAt, header[5],
                                   header[6], body, checksum);
    const std::size_t tail = rx_.size() - 3;     // chk1 chk2 $C8
    const uint8_t chk1 = rx_[tail], chk2 = rx_[tail + 1];
    const uint8_t got  = static_cast<uint8_t>(((chk2 << 1) | 1) & chk1);
    const bool endOk   = rx_[tail + 2] == kPacketEnd;

    progress_.commandTaken = true;
    progress_.commandBytes = rx_.size();
    progress_.packetParsed = progress_.packetParsed || (ok && endOk);
    progress_.bodyBytes    = body.size();

    if (trace())
        std::fprintf(stderr,
                     "[SPBUS] packet dest=%02X src=%02X type=%02X aux=%02X "
                     "stat=%02X odd=%u grp=%u body=%zu chk=%s end=%s\n",
                     header[0], header[1], header[2], header[3], header[4],
                     header[5], header[6], body.size(),
                     (got == checksum) ? "ok" : "BAD", endOk ? "ok" : "BAD");

    // A frame that failed to decode — or whose checksum or end mark does not
    // match — gets NO ack and no reply, and the wire is ignored until REQ
    // falls. [C] UniDisk 3.5 drive ROM (the dump cited in reqChanged), read
    // by disassembly: $EAC9 (checksum) and $EAD0 (end mark) branch to $EAFD
    // -> $EA69, which waits for REQ low and restarts the receiver; the ACK
    // ($EAD5, $88 to the port) is on the success path only. The host's
    // sender then times out ([C] Liron ROM $C936-$C946) and $CA8A sends the
    // same packet again. Until the bug hunt of 2026-12-19 the ack was given
    // before this test: the host believed the send, read no reply five
    // times and failed the call with $06 where the real drive recovers.
    // Serving the frame instead would let one spliced from two transactions
    // write a block of garbage.
    if (got != checksum) ++progress_.badChecksums;
    // [C] UniDisk ROM $EA46-$EA74 and $ED05: only the addressed
    // receiver acknowledges, and only in the expected phase. A drive
    // awaiting data keeps the transaction until a retry or bus reset.
    // The synthetic HDV retains its own command-abandonment policy.
    auto acceptsHeader = [&] {
        const auto* receiver = unitFor(pendingWrite_ ? pendingUnit_ : header[0]);
        if (receiver && receiver->isUnidisk35())
            return pendingWrite_ ? header[2] == kTypeData && header[0] == pendingUnit_
                                 : header[2] == kTypeCommand;
        if (receiver || pendingWrite_ || assigned_ == 0) return true;
        // An unnumbered mechanism accepts any ID during enumeration.
        for (int i = assigned_; i < unitCount_; ++i)
            if (joins(i)) return true;
        // A chain with synthetic HDVs still returns BADUNIT.
        for (int i = 0; i < unitCount_; ++i)
            if (ids_[i] && units_[i] && !units_[i]->isUnidisk35()) return true;
        return false;
    };
    if (!ok || !endOk || got != checksum || !acceptsHeader()) {
        rx_.clear();
        // $EA69 tests the LEVEL: with REQ already low the drive goes straight
        // back to waiting for REQ high, and the next packet is taken.
        discardUntilReqLow_ = req_;
        return;
    }
    // The ack: the host is polling for SENSE LOW at $C943 before it drops REQ.
    sense_ = false;

    const uint8_t type = header[2];
    if (type == kTypeCommand) {
        serveCommand(header, body);
    } else if (type == kTypeData && pendingWrite_) {
        serveWriteData(body);
    } else if (trace()) {
        std::fprintf(stderr, "[SPBUS] unexpected packet type %02X ignored\n",
                     type);
    }
    rx_.clear();
}

void SmartPortBusDevice::serveCommand(const std::array<uint8_t, 7>& header,
                                      const std::vector<uint8_t>& body)
{
    // An accepted command ends what came before it. The HDV is holding
    // one transaction, not two: the packet in its hands wins, and any data
    // packet it was still expecting is gone. Only the data packet and a bus
    // reset used to clear `pendingWrite_`, so a WRITE whose data packet never
    // arrived (a guest driving the bus by hand; the Liron firmware itself, [C]
    // $CA67-$CA72, sends a data packet five times and then resets the bus and
    // rescans ($CDED), which ends the WRITE that way) latched `active()` for ever, and
    // the //c external port then claimed every $C0E0-$C0EF access with the
    // Disk II dead behind it until the next machine reset. The stale unit,
    // command and block go with it, so a later stray data packet cannot land
    // on the block a long-abandoned WRITE named.
    pendingWrite_ = false;
    staleWrite_   = false;
    pendingMedia_ = 0;
    pendingCmd_   = 0;
    pendingUnit_  = 0;
    pendingBlock_ = 0;

    if (body.empty()) return;
    // [C] Liron ROM $CCDA-$CD11. Contents are $42..$4A as it sends them: command, parameter
    // count (the $CDE3 table on a ProDOS-entry call, the caller's own on a SmartPort call — not the unit), buffer, 24-bit block. The
    // unit is the packet's DESTINATION: $CD02 swaps the chain number into
    // $5A, and $C837 puts $5A on the wire as dest.
    const uint8_t cmd  = body[0];
    const uint8_t dev  = header[0];
    // READ $08 and WRITE $09 have a byte count ahead of the block number.
    const std::size_t at = (cmd == kCmdReadCh || cmd == kCmdWriteCh) ? 6 : 4;
    const uint32_t block = body.size() >= at + 3
        ? (static_cast<uint32_t>(body[at]) |
           (static_cast<uint32_t>(body[at + 1]) << 8) |
           (static_cast<uint32_t>(body[at + 2]) << 16))
        : 0;
    // The drive checks the count, whatever the call ([C] kUniDiskParameterCounts).
    // Not a synthetic hard disk: [F] what a real one does. Settled by its ROM.
    SmartPortBusUnit* const called = unitFor(dev);
    const bool uniDisk  = called && called->isUnidisk35();
    const bool badCount = uniDisk && !uniDiskCountOk(cmd, body.size() > 1 ? body[1] : 0);
    if (uniDisk && cmd != kCmdStatus) called->callAccepted();
    // [B] UniDisk TN #4: a swap leaves the previous geometry visible
    // until READ or WRITE. STATUS itself never samples the new disk.
    if (!badCount && (cmd == kCmdRead || cmd == kCmdWrite ||
                      cmd == kCmdReadCh || cmd == kCmdWriteCh)) {
        const int bay = bayForChainNumber(dev);
        if (bay >= 0 && units_[bay]->hasMedia() && units_[bay]->isUnidisk35()) {
            if (units_[bay]->blockCount() == 800) singleSided_ |= 1u << bay;
            else singleSided_ &= ~(1u << bay);
        }
    }
    progress_.commandByte = cmd;
    if (trace())
        std::fprintf(stderr, "[SPBUS] cmd=$%02X unit=%u params=%u block=%u\n",
                     cmd, dev, body.size() > 1 ? body[1] : 0, block);

    // A command that carries data is answered after the data packet: [C] Liron
    // ROM $CD11-$CD57 sends that next without reading anything in between.
    if (dataFollows(cmd)) {
        pendingWrite_ = true;
        pendingUnit_  = dev;
        pendingBlock_ = block;
        pendingMedia_ = called ? called->mediaIdentity() : 0;
        // Dispatch the data frame using the command and medium that requested it.
        progress_.commandByte = cmd;
        pendingCmd_ = badCount ? static_cast<uint8_t>(cmd | kBadCountFlag) : cmd;
        return;
    }
    if (badCount && cmd != kCmdInit) { buildReply(kErrBadPCnt, nullptr, 0, false); return; }

    switch (cmd) {
    case kCmdInit: {
        // The scan names the devices in chain order: each INIT's destination
        // is the number the next unit takes. Status zero says "more behind
        // me"; the last unit answers non-zero and the scan stops ($CE30-
        // $CE34 on a Liron). The count the host keeps is what it later
        // checks every unit number against ($CCD1). The number itself is
        // the host's: a //c+ starts at 2, its MIG drive being device 1.
        // Never take chain number 0. Zero is the HOST's own number on this
        // wire (see `buildReply`'s header and `unitFor`, which documents
        // that `ids_[i] == 0` means "never assigned" and refuses to match
        // it), so recording it burns a chain slot on a number no packet can
        // ever address — the unit is unreachable until the next bus reset.
        // It is also the one live state this card's snapshot cannot carry:
        // `loadSnapshotState` reads `ids_[assigned_ - 1] == 0` as a
        // truncated id table and renumbers from scratch, so a rewind across
        // such an INIT came back with `assigned_ == 0` and answered the
        // host's next scan differently from the chain that was captured
        // (bug hunt #13). A real host never sends it; a guest driving the
        // bus by hand can.
        //
        // A slot that is no drive at this INIT (`joinsChainAtInit` false: a
        // Liron bay with no disk) is skipped, so the drives behind it take
        // the next numbers — the rule `SmartPortCard::ensureChain` applies
        // to its own list (2026-12-02). Where every slot joins, this is the
        // old `ids_[assigned_++]` exactly.
        int next = assigned_;
        while (next < unitCount_ && !joins(next)) ++next;
        // [C] UniDisk ROM $E892+5, $E947-$E94B: INIT takes a count of 2, else
        // $04 and no number; a drive that has its number already answers $00.
        // So a program's INIT to a drive ([1, unit]) is $04.
        const auto* taker = next < unitCount_ ? units_[next] : called;
        if (taker && taker->isUnidisk35()) {
            const bool countOk = body.size() > 1 && uniDiskCountOk(cmd, body[1]);
            if (!countOk || next >= unitCount_) {
                buildReply(countOk ? 0x00 : kErrBadPCnt, nullptr, 0, false);
                break;
            }
        }
        if (header[0] != 0 && next < unitCount_) {
            ids_[static_cast<std::size_t>(next)] = header[0];
            assigned_ = next + 1;
        }
        // "Last device" when no drive is left behind the cursor.
        int more = assigned_;
        while (more < unitCount_ && !joins(more)) ++more;
        // [C] UniDisk ROM $E95E-$E96B: the last drive sends $C0 on
        // the wire ($40 before framing). Keep the HDV's existing reply.
        const auto* drive = next < unitCount_ ? units_[next] : nullptr;
        const uint8_t last = drive && drive->isUnidisk35() ? 0x40 : 0xFF;
        const uint8_t status = (more >= unitCount_) ? last : 0x00;
        buildReply(status, nullptr, 0, false);
        break;
    }
    case kCmdStatus: {
        SmartPortBusUnit* u = unitFor(dev);
        if (!u) { buildReply(kErrBadUnit, nullptr, 0, false); break; }
        const uint8_t code = body.size() > 4 ? body[4] : 0;
        const bool media = u->hasMedia();
        // Held at $FFFF, the rule of SmartPortCard::blockCountByte: POM2's
        // policy, not a real device's. [B] IIgs Firmware Reference pp. 122-123
        // (page image): the count is three bytes, so 65536 blocks is $00 $00 $01. [C] Liron
        // $CD89-$CD91 and //c ROM bank 1 $CEF9-$CF02: the ProDOS entry keeps
        // the low 16 bits, so that answer reaches ProDOS as "no blocks".
        // Block $FFFF stays addressable: READ and WRITE ask the unit itself.
        uint32_t blocks = media ? std::min<uint32_t>(u->blockCount(), 0xFFFFu) : 0;
        if (u->isUnidisk35()) {
            const int bay = bayForChainNumber(dev);
            blocks = bay >= 0 && (singleSided_ & (1u << bay)) ? 800u : 1600u;
        }
        // General status byte ([B] Apple IIc Technical Reference, 2nd ed., p. 217): block device,
        // read allowed, format allowed; write allowed unless protected; online iff media (bit 4 —
        // the
        // firmware's own $CD93 test, which returns $2F without it).
        uint8_t gen = 0x80 | 0x20 | 0x08;
        if (media) gen |= 0x10;
        if (media && !u->writeProtected()) gen |= 0x40;
        if (media && u->writeProtected())  gen |= 0x04;
        // [A] A real UniDisk behind a real Liron (robertrico/a2m2053_controller
        // @ 9eb1d0f7, research_notes.md): $E8 no disk, $F8 writable, $FC
        // protected; [C] its ROM $EDA3-$EDBB. Bit 6 stays set on the real drive.
        if (u->isUnidisk35()) gen |= 0x40;
        uint8_t st[25] = {};
        st[0] = gen;
        st[1] = static_cast<uint8_t>(blocks & 0xFF);
        st[2] = static_cast<uint8_t>((blocks >> 8) & 0xFF);
        st[3] = static_cast<uint8_t>((blocks >> 16) & 0xFF);
        if (code == 0x03) {
            // Device Information Block: name (Pascal string in 16 bytes),
            // type, subtype, firmware version. The unit says what it is —
            // UniDisk 3.5 #5 (type $01, subtype $00) or a hard disk (type
            // $02, bit 5 = not removable): [B] Apple IIc Technical Reference, 2nd ed., pp. 218-219,
            // and SmartPort Technical Note #7. Guessing from block count / empty
            // made an ejected HDV answer as a UniDisk.
            const bool floppy = u->isUnidisk35();
            // "DISK 3.5" is the UniDisk 3.5's own name (TN SmartPort #7:
            // the UniDisk 3.5 and the Apple 3.5 Drive both answer it).
            static const char kFloppy[17] = "DISK 3.5        ";
            static const char kHard[17]   = "POM2 HARDDISK   ";
            st[4] = floppy ? 8 : 13;
            std::memcpy(st + 5, floppy ? kFloppy : kHard, 16);
            st[21] = floppy ? 0x01 : 0x02;
            st[22] = floppy ? 0x00 : 0x20;
            // [A] The same captures: 01 00 00 10 after the name; [C] ROM $ED94.
            st[23] = 0x00; st[24] = floppy ? 0x10 : 0x01;
            buildReply(0x00, st, 25, false);
        } else if (code == 0x00) {
            buildReply(0x00, st, 4, false);
        } else if (code == 0x05 && u->isUnidisk35()) {
            // "UniDiskStat" (Apple IIc Technical Reference 2nd ed., ch. 8,
            // p. 242, page image): $00, soft error, retries, A, X, P, $FF —
            // seven lines, no Y. [C] UniDisk ROM $ED96 sends RAM $56-$5D
            // (eight bytes) and [A] the SPCOMPARE capture (bug-hunt-2026-12-20)
            // returns eight: the manual drops Y. A/X/Y/P after a CONTROL
            // EXECUTE in bytes 3-6, which every other call but STATUS clears
            // (callAccepted). Bytes 1-2, the soft error and the address
            // fields passed, stay 0: no sector is searched for here.
            uint8_t unidisk[8] = {};
            unidisk[7] = 0xff; // [A] SPCOMPARE before EXECUTE, even offline
            u->driveStatus(unidisk); // real drive RAM supersedes the idle reply
            buildReply(0x00, unidisk, 8, false);
        } else {
            // $21 for the UniDisk 3.5's DCB ($01): [A] the same captures. For a
            // block device's newline ($02) too: [B] Apple IIc Technical
            // Reference (1987) pp. 129-130 (OCR).
            buildReply(kErrBadCtl, nullptr, 0, false);
        }
        break;
    }
    case kCmdRead:
    case kCmdReadCh: {
        SmartPortBusUnit* u = called;
        const bool tagged = cmd == kCmdReadCh;       // 12 tags, then the block
        if (tagged && !uniDisk)          { buildReply(kErrBadCmd, nullptr, 0, false); break; }
        uint8_t packet[kUniDiskLongBlock] = {};      // tags 0: LironCommand.h
        uint8_t* const sector = packet + kUniDiskTagBytes;
        if (!u)                          { buildReply(kErrBadUnit, nullptr, 0, false); break; }
        // [A] The same captures: block 1600 is $2D with a disk, $2F without.
        if (!u->hasMedia())              { buildReply(kErrOffline, nullptr, 0, false); break; }
        if (block >= u->blockCount())    { buildReply(kErrBadBlock, nullptr, 0, false); break; }
        if (!u->readBlock(block, sector)){ buildReply(kErrIo, nullptr, 0, false); break; }
        ++progress_.blocksRead;
        buildReply(0x00, tagged ? packet : sector,
                   tagged ? kUniDiskLongBlock : kBlockBytes, true);
        break;
    }
    case kCmdFormat: {
        // Same gate as a WRITE, and for the same reason: a FORMAT is a write
        // of the whole medium. Answering $00 on an empty bay told the
        // firmware a disk that is not there had just been formatted, and
        // answering it on a write-protected one broke the promise the STATUS
        // byte had already made (bit 2 set).
        SmartPortBusUnit* u = unitFor(dev);
        if (!u)                  { buildReply(kErrBadUnit, nullptr, 0, false); break; }
        if (!u->hasMedia())      { buildReply(kErrOffline, nullptr, 0, false); break; }
        if (u->writeProtected()) { buildReply(kErrWriteProt, nullptr, 0, false); break; }
        // POM2's policy: the image keeps its blocks. A real UniDisk does not:
        // [C] drive ROM $E3B9-$E3C7 fills the sector buffer with $96 (GCR for
        // 0) and $E365 writes it on every sector, so each block reads as
        // zeros after a FORMAT (run to its end: $80, ~43 s).
        buildReply(0x00, nullptr, 0, false);
        break;
    }
    default:
        buildReply(kErrBadCmd, nullptr, 0, false);
        break;
    }
}

/// [C] The shortest CONTROL $00 list whose answer the host hears (below).
constexpr std::size_t kUniDiskHeardListBytes = 22;

void SmartPortBusDevice::serveWriteData(const std::vector<uint8_t>& body)
{
    pendingWrite_ = false;
    const bool stale = staleWrite_;
    staleWrite_ = false;
    SmartPortBusUnit* u = unitFor(pendingUnit_);
    const bool uniDisk = u && u->isUnidisk35();
    // [C] UniDisk ROM $E861-$E86A: a wrong count is answered after the data
    // packet has been received.
    if (pendingCmd_ & kBadCountFlag) {
        buildReply(u ? kErrBadPCnt : kErrBadUnit, nullptr, 0, false);
        return;
    }
    if (pendingCmd_ == kCmdControl) {
        // The command packet's parameters are the call's own list after the
        // unit — list pointer, then the code — so the code is the low byte
        // `serveCommand` decoded as a block number. EJECT on a UniDisk 3.5
        // takes the disk out, as the drive's motor does; a hard disk "should
        // simply return from this call without an error" (TN SmartPort #2).
        // Code 0 (reset) is the drive's (driveReset); a hard disk has nothing
        // to reset. Everything else is $21, as the Apple IIc Technical
        // Reference gives it for the UniDisk 3.5: no DCB to set ($01), no
        // newline ($02, character devices), no interrupts ($03): [C] UniDisk ROM $ECEB receives the
        // list, then $ECCB answers $21; and $ECC5-$ECCD for the codes from $08 up. Codes $05-$07
        // access the intelligent drive processor.
        // Code 0: [B] Apple IIc Technical Reference, 2nd ed., p. 228 (page
        // image): "The UniDisk 3.5 disk drive does not respond to the Reset
        // call." (Apple's earlier Protocol Converter chapter and the 1987 manual
        // give the call an empty list; the later edition corrects them.)
        // [C] Why: its ROM runs $E7D9 without receiving the list ($ECF1) and
        // answers over the packet the host is still sending. So the host waits
        // for the reply for ever, with no timeout and no error code: Liron ROM
        // $C987, //c ROMs $CA02 (3420033A and the 32K v0), //c Plus the same
        // loop. Both ROMs run together on a modelled cable hang for lists of 0
        // to 21 bytes and return $00 from 22, on the Liron and on both //c ROMs.
        // Ctrl-Reset frees the host; the drive takes the next call.
        // [F] The hang was not seen on the iron, nor for codes from $08 up,
        // which take the same path ($ECC5) and keep $21 here.
        if (!u) { buildReply(kErrBadUnit, nullptr, 0, false); return; }
        const uint8_t code = static_cast<uint8_t>(pendingBlock_ & 0xFF);
        // An EXECUTE may change the disk through the drive IWM.
        if (code == 5 && (stale || (pendingMedia_ && u->mediaIdentity() != pendingMedia_))) {
            buildReply(kErrIo, nullptr, 0, false);
            return;
        }
        if (code == 0x04) {
            if (u->isUnidisk35() && u->hasMedia()) u->requestEject();
        } else if (code == 0x00) {
            if (uniDisk) {
                u->driveReset();
                if (body.size() < kUniDiskHeardListBytes) {
                    // Armed and EMPTY: the register reads $00 until REQ falls.
                    // [B] IWM spec rev 19 page 3 (image): "no falling transition
                    // within a bit cell window is considered to be a zero", so
                    // an idle line never sets D7, which $C987 waits for.
                    reply_.clear();
                    replyPos_     = 0;
                    replyArmed_   = true;
                    replyExposed_ = false;
                    return;
                }
            }
        } else {
            const uint8_t status = (uniDisk && code >= 5 && code <= 7)
                ? u->driveControl(code, body.size(), rx_, pendingUnit_) : kErrBadCtl;
            buildReply(status, nullptr, 0, false);
            return;
        }
        buildReply(0x00, nullptr, 0, false);
        return;
    }
    // WRITE $09 is the UniDisk's 524-byte block (LironCommand.h); a hard disk refuses it
    // like READ $08, after the data packet sent regardless ([C] Liron ROM $CDE3 = $83).
    const bool tagged = pendingCmd_ == kCmdWriteCh && uniDisk;
    if (pendingCmd_ != kCmdWrite && !tagged) {
        buildReply(kErrBadCmd, nullptr, 0, false);
        return;
    }
    if (!u)                                { buildReply(kErrBadUnit, nullptr, 0, false); return; }
    if (!u->hasMedia())                    { buildReply(kErrOffline, nullptr, 0, false); return; }
    // The disk the command was addressed to is not the one in the drive now:
    // this block belongs to the medium that left. Refused, and SAID so — a
    // reply keeps the handshake going; silence would hang the host.
    // `mediaChanged` only sees a drive going empty or full; a disk swapped
    // for another between two polls — or a snapshot FILE restored over a
    // different disk (bug hunt 2026-10-16) — shows only in the identity.
    if (stale || (pendingMedia_ != 0 && u->mediaIdentity() != pendingMedia_))
                                           { buildReply(kErrIo, nullptr, 0, false); return; }
    // [C] UniDisk ROM $E8B2-$E8BA, run: protection ($E5F0) is tested before
    // the block's range ($E73E), so block 1600 of a protected disk is $2B.
    // The synthetic hard disk keeps POM2's order.
    if (uniDisk && u->writeProtected())    { buildReply(kErrWriteProt, nullptr, 0, false); return; }
    if (pendingBlock_ >= u->blockCount())  { buildReply(kErrBadBlock, nullptr, 0, false); return; }
    if (u->writeProtected())               { buildReply(kErrWriteProt, nullptr, 0, false); return; }
    // A packet too short for the block is $27, POM2's choice. [C] The UniDisk
    // does not look at the length ($E89F-$E8AE, $ED01): it writes the block,
    // and the missing bytes are what its buffer held.
    const std::size_t head = tagged ? kUniDiskTagBytes : 0;
    if (body.size() < head + kBlockBytes)  { buildReply(kErrIo, nullptr, 0, false); return; }
    if (!u->writeBlock(pendingBlock_, body.data() + head)) {
        buildReply(kErrIo, nullptr, 0, false);
        return;
    }
    if (std::any_of(body.begin(), body.begin() + static_cast<std::ptrdiff_t>(head),
                    [](uint8_t b) { return b != 0; }))
        noteUniDiskTagsDropped();
    ++progress_.blocksWritten;
    buildReply(0x00, nullptr, 0, false);
}

void SmartPortBusDevice::buildReply(uint8_t status, const uint8_t* contents,
                                    std::size_t n, bool dataPacket)
{
    reply_.clear();
    replyPos_ = 0;
    reply_.insert(reply_.end(), { 0xFF, 0xFF, 0xFF, kPacketBegin });

    // [C] UniDisk $EB08 sets type $81 even for a block read. $EB3A
    // sends the unit's assigned ID. During dispatch rx_[1] is the
    // accepted packet's destination, including for the write data phase.
    const uint8_t dest = rx_[1] & 0x7f;
    const auto* unit = unitFor(dest);
    const bool floppy = unit && unit->isUnidisk35();
    const int odd    = static_cast<int>(n % 7);
    const int groups = static_cast<int>(n / 7);
    const std::array<uint8_t, 7> header = {
        0x00,                                   // dest: the host    → $0051
        floppy ? dest : uint8_t{1},             // src               → $0050
        dataPacket && !floppy ? kTypeData : kTypeStatus, // type     → $004F
        0x00,                                   // aux               → $004E
        status,                                 // status / result   → $004D
        static_cast<uint8_t>(odd),              // odd count         → $004C
        static_cast<uint8_t>(groups),           // group count       → $004B
    };
    uint8_t checksum = 0;
    for (uint8_t b : header) {
        const uint8_t wire = static_cast<uint8_t>(b | 0x80);
        reply_.push_back(wire);
        checksum ^= wire;                       // header folds in as WIRE bytes
    }
    // Odd section first, then the groups: the receiver puts the odd bytes at
    // the head of the buffer and the groups behind them ($C9AC).
    if (odd) {
        appendSection(reply_, contents, odd);
        for (int k = 0; k < odd; ++k) checksum ^= contents[k];
    }
    for (int g = 0; g < groups; ++g) {
        const uint8_t* p = contents + odd + g * 7;
        appendSection(reply_, p, 7);
        for (int k = 0; k < 7; ++k) checksum ^= p[k];
    }
    reply_.push_back(static_cast<uint8_t>(checksum | 0xAA));
    reply_.push_back(static_cast<uint8_t>((checksum >> 1) | 0xAA));
    reply_.push_back(kPacketEnd);

    replyArmed_   = true;
    replyExposed_ = false;
    ++progress_.transactions;
    if (trace())
        std::fprintf(stderr, "[SPBUS] reply armed: status=$%02X contents=%zu "
                     "(%zu wire bytes)\n", status, n, reply_.size());
}

namespace {
// 'SPB1' ended in a FIXED FOUR-entry id table (kMaxUnits was 4 until
// 2026-09-08). The section is documented as self-delimiting and every owner
// hands the loader the whole remainder of ITS blob (LironCard::loadSnapshotState,
// IIcExternalSmartPort::applySnapshotState), so a loader that reads "up to kMaxUnits ids
// while bytes remain" cannot stop at the end of an old one: it swallowed four
// bytes of the owner's tail, put them in ids_[4..7] and returned an offset
// four bytes too far. 'SPB2' carries the table's LENGTH, so both shapes are
// delimited by the blob itself.
// 'SPB3' appends the pending WRITE's medium identity (8 bytes) after the
// table. A v1/v2 blob restored with a WRITE pending cannot prove its disk is
// the one in the drive, so that WRITE comes back stale.
// SPB4 adds the 400K bay mask before the final media identity. Keep
// emitting SPB3 whenever the default 800K geometry suffices.
constexpr uint8_t kBusBlobMagicV4[4] = { 'S', 'P', 'B', '4' };
constexpr uint8_t kBusBlobMagic  [4] = { 'S', 'P', 'B', '3' };
constexpr uint8_t kBusBlobMagicV2[4] = { 'S', 'P', 'B', '2' };
constexpr uint8_t kBusBlobMagicV1[4] = { 'S', 'P', 'B', '1' };
constexpr int     kBusBlobV1Ids      = 4;
// The longest frame `hostWrote` can be holding: up to 16 sync bytes kept
// ahead of the begin marker, the marker, 7 header bytes, an odd section
// (1 + 127 — the header's count is 7 bits) and 127 groups of 8, then two
// check bytes and the end mark. 1024 refused a snapshot taken inside a
// guest-built frame that `hostWrote` had accepted.
constexpr std::size_t kMaxBlobFrame  = 16 + 1 + 7 + (1 + 127) + 127 * 8 + 3;
void put16(std::vector<uint8_t>& o, std::size_t v)
{ o.push_back(static_cast<uint8_t>(v)); o.push_back(static_cast<uint8_t>(v >> 8)); }
std::size_t get16(const uint8_t* p) { return p[0] | (static_cast<std::size_t>(p[1]) << 8); }
}  // namespace

void SmartPortBusDevice::appendSnapshotState(std::vector<uint8_t>& out) const
{
    const auto* magic = singleSided_ ? kBusBlobMagicV4 : kBusBlobMagic;
    out.insert(out.end(), magic, magic + 4);
    put16(out, rx_.size());
    out.insert(out.end(), rx_.begin(), rx_.end());
    put16(out, reply_.size());
    out.insert(out.end(), reply_.begin(), reply_.end());
    put16(out, replyPos_);
    uint8_t flags = 0;
    if (replyArmed_)   flags |= 0x01;
    if (replyExposed_) flags |= 0x02;
    if (sense_)        flags |= 0x04;
    if (req_)          flags |= 0x08;
    if (pendingWrite_) flags |= 0x10;
    if (staleWrite_)   flags |= 0x20;
    if (discardUntilReqLow_) flags |= 0x40;   // 0 in an older record: not refusing
    out.push_back(flags);
    out.push_back(pendingUnit_);
    out.push_back(pendingCmd_);
    out.push_back(static_cast<uint8_t>(pendingBlock_));
    out.push_back(static_cast<uint8_t>(pendingBlock_ >> 8));
    out.push_back(static_cast<uint8_t>(pendingBlock_ >> 16));
    out.push_back(static_cast<uint8_t>(pendingBlock_ >> 24));
    out.push_back(static_cast<uint8_t>(assigned_));
    out.push_back(static_cast<uint8_t>(kMaxUnits));   // id-table length
    for (int i = 0; i < kMaxUnits; ++i) out.push_back(ids_[static_cast<std::size_t>(i)]);
    if (singleSided_) put16(out, singleSided_);
    for (int k = 0; k < 8; ++k) out.push_back(static_cast<uint8_t>(pendingMedia_ >> (8 * k)));
}

std::size_t SmartPortBusDevice::loadSnapshotState(const uint8_t* data, std::size_t n)
{
    // Magic first, reset second: a foreign blob must not abort a live bus
    // transaction (see LironCard::loadSnapshotState).
    if (!data || n < 4) return 0;
    const bool v1 = std::memcmp(data, kBusBlobMagicV1, 4) == 0;
    const bool v2 = std::memcmp(data, kBusBlobMagicV2, 4) == 0;
    const bool v4 = std::memcmp(data, kBusBlobMagicV4, 4) == 0;
    if (!v1 && !v2 && !v4 && std::memcmp(data, kBusBlobMagic, 4) != 0) return 0;
    singleSided_ = 0;
    busReset();
    std::size_t i = 4;
    auto need = [&](std::size_t k) { return i + k <= n; };
    if (!need(2)) return 0;
    const std::size_t rxLen = get16(data + i); i += 2;
    if (rxLen > kMaxBlobFrame || !need(rxLen)) return 0;
    rx_.assign(data + i, data + i + rxLen); i += rxLen;
    // busReset() again on every later failure, not a bare `return 0`. The
    // header promises "state is left reset" on a malformed blob, and the
    // two vector assigns above have already happened by the time the reply
    // framing can fail: a blob truncated right after the rx_ payload left
    // the device holding the FILE's half-received frame on top of an
    // otherwise reset chain, so the next host byte was appended to a packet
    // from another timeline (bug hunt #13).
    if (!need(2)) { busReset(); return 0; }
    const std::size_t replyLen = get16(data + i); i += 2;
    if (replyLen > kMaxBlobFrame || !need(replyLen)) { busReset(); return 0; }
    reply_.assign(data + i, data + i + replyLen); i += replyLen;
    // A v1 blob's id table is four entries; a v2 blob states its own length.
    // Either way the count is known BEFORE the table is read, so the section
    // ends where it ends and the owner's tail starts where it should.
    if (!need(2 + 1 + 1 + 1 + 4 + 1 + (v1 ? 0 : 1))) { busReset(); return 0; }
    replyPos_ = get16(data + i); i += 2;
    if (replyPos_ > reply_.size()) replyPos_ = reply_.size();
    const uint8_t flags = data[i++];
    replyArmed_   = flags & 0x01;
    replyExposed_ = flags & 0x02;
    sense_        = flags & 0x04;
    req_          = flags & 0x08;
    pendingWrite_ = flags & 0x10;
    staleWrite_   = pendingWrite_ && (flags & 0x20);
    discardUntilReqLow_ = flags & 0x40;
    pendingUnit_  = data[i++];
    pendingCmd_   = data[i++];
    pendingBlock_ = static_cast<uint32_t>(data[i]) |
                    (static_cast<uint32_t>(data[i + 1]) << 8) |
                    (static_cast<uint32_t>(data[i + 2]) << 16) |
                    (static_cast<uint32_t>(data[i + 3]) << 24);
    i += 4;
    assigned_ = data[i++];
    if (assigned_ > kMaxUnits) assigned_ = kMaxUnits;
    const int stored = v1 ? kBusBlobV1Ids : static_cast<int>(data[i++]);
    if (stored < 0 || !need(static_cast<std::size_t>(stored))) { busReset(); return 0; }
    ids_.fill(0);
    for (int k = 0; k < stored; ++k) {
        const uint8_t id = data[i++];
        if (k < kMaxUnits) ids_[static_cast<std::size_t>(k)] = id;
    }
    // A blob written by a build with MORE units than this one: the chain the
    // host numbered no longer fits, so renumber at the next INIT rather than
    // answer for half of it.
    if (stored > kMaxUnits) { ids_.fill(0); assigned_ = 0; }
    if (v1 || v2) {
        if (pendingWrite_) staleWrite_ = true;     // no identity to check
    } else {
        if (!need(v4 ? 10 : 8)) { busReset(); return 0; }
        if (v4) {
            singleSided_ = static_cast<uint16_t>(get16(data + i));
            i += 2;
        }
        pendingMedia_ = 0;
        for (int k = 0; k < 8; ++k)
            pendingMedia_ |= static_cast<uint64_t>(data[i++]) << (8 * k);
    }
    if (assigned_ > 0 && ids_[static_cast<std::size_t>(assigned_ - 1)] == 0)
        assigned_ = 0;                          // a truncated table: renumber at the next INIT
    return i;
}

uint8_t SmartPortBusDevice::readDataRegister()
{
    uint8_t b = 0;
    if (hostReads(b)) return b;
    // A reply in progress whose bytes are all taken: the host is about to
    // wait for SENSE, not for data — "nothing yet" is the honest answer.
    if (replyArmed_ || replyExposed_) return 0x00;
    // No reply exists: an idle bus. See the header.
    return 0xFF;
}

bool SmartPortBusDevice::hostReads(uint8_t& out)
{
    if (!replyExposed_ || replyPos_ >= reply_.size()) return false;
    out = reply_[replyPos_++];
    if (replyPos_ >= reply_.size()) {
        // Last byte taken: drop ACK. The receiver waits for exactly that
        // ($C5E8) before it releases REQ.
        sense_ = false;
        progress_.replyDelivered = true;
        if (trace()) std::fprintf(stderr, "[SPBUS] reply fully read\n");
    }
    return true;
}

}  // namespace pom2
