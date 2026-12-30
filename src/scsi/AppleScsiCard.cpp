// SPDX-License-Identifier: GPL-3.0-or-later
#include "AppleScsiCard.h"
#include "SessionIO.h"
#include <algorithm>
#include <cstring>

namespace pom2::scsi {

AppleScsiCard::~AppleScsiCard() { AppleScsiCard::rescueUnsavedMedia(); }

void AppleScsiCard::rescueUnsavedMedia()
{
    for (auto& target : targets_)
        if (!target.disk.saveDirty()) target.disk.rescueUnsaved("SCSI");
}

MediaBayInfo AppleScsiCard::bayInfo(int bay) const
{
    auto info = disks_.bayInfo(bay);
    if (bay >= 0 && bay < bayCount())
        info.kindLabel = "SCSI ID " + std::to_string(targets_[bay].id);
    return info;
}

AppleScsiCard::AppleScsiCard(const std::array<uint8_t, 16384>& firmware) : rom_(firmware)
{
    for (auto& target : targets_) bus_.AttachTarget(&target);
    onReset();
}

void AppleScsiCard::onReset()
{
    // The slot's RESET clears the bank latch and resets the 5380 alone. No
    // bus RST: a target left in DATA OUT keeps BSY, and the driver's next
    // call clocks ACK until the bus is free ([C] 341-0437-A bank 12, $CCC7-$CCDC),
    // which ends the block with the bytes already sent, then filler.
    // [D] MAME a2scsi.cpp reset_from_bus @ mame0289: "CLR on 74LS273 at U3E
    // is connected to RES", then ncr5380->reset() alone.
    // [B] NCR SP-1051 (March 1986) § 9.1, p. 23 (text layer): the chip's
    // RESET pin "is a chip reset only and does not create an SCSI bus reset
    // condition". [B] Jerzy Sobola's schematic of the card (2005-02-26, a
    // trace of a real card, not an Apple document; image read): the 5380's
    // RST, pin 16, goes to the SCSI connector alone, and its RESET, pin 28,
    // comes from U2BC (74LS08): the slot's RES and the select of $C0nB. GG
    // Labs' schematic, A2SCSI-A01 (traced from their own Rev C, image read)
    // has the same gate, U12A.
    // Until 2026-12-22 POM2 also pulsed the bus RST here (an owner's choice of
    // 2026-12-12, from the same unknown): a reset mid-write left the block as
    // it was instead of completed with filler. That pulse is onPowerCycle's.
    bank_ = 0;
    controller_.Reset();
}

void AppleScsiCard::onPowerCycle()
{
    // [F] Power: every target on the bus restarts with the machine (POM2's
    // drives are powered with it), so a power cycle is a SCSI bus reset, then
    // the card's own reset. Settled by: a real drive powered from the
    // Apple II's supply, cut in the middle of a write.
    ScsiInitiatorLines reset;
    reset.rst = true;
    bus_.SetInitiatorLines(reset);
    // The card's own RAM goes with the power. Kept, it told the firmware the
    // chain was already scanned ([C] 341-0437-A, INIT_FLAG = $77 in that RAM),
    // so nothing took the drives' UNIT ATTENTION and the first boot read
    // failed. [F] What the RAM holds at power-on: zeros here, as in a new card.
    ram_.fill(0);
    onReset();
}

uint8_t AppleScsiCard::deviceSelectRead(uint8_t reg)
{
    if (reg < 8) return controller_.ReadRegister(reg);
    switch (reg) {
    case 8: return controller_.ReadDma();
    // The card's own SCSI ID; POM2's card is always ID 7, $80. [B] A2G0029
    // p. 8, "SCSI device ID", and p. 3 (page images): "set by positioning a
    // jumper on a strip of pins", 1-16 for ID 7, the usual one, 8-9 for ID 0;
    // Table 3-1 (OCR): the code of ID 7 is $80. [B] Jerzy Sobola's schematic
    // (image read) has J1, eight positions, read through a 74LS240.
    case 9: return 0x80;
    // The decoder (74LS138 U2D) has no R/W input: a read of $C0nA clocks the
    // bank latch too, one of $C0nB resets the 5380. [B] Both schematics
    // (onReset). Nothing drives the card's data bus in those reads, nor D0-D6
    // in one of $C0nE (its PAL drives D7 alone): its 3.3 kOhm pull-ups, RP2,
    // make them 1. That the latch then takes $FF is derived from that.
    case 10: bank_ = 0xff; return 0xff;
    case 11: controller_.Reset(); return 0xff;
    case 14: return controller_.IsDrq() ? 0xff : 0x7f;
    default: return 0xff;
    }
}

void AppleScsiCard::deviceSelectWrite(uint8_t reg, uint8_t value)
{
    if (reg < 8) controller_.WriteRegister(reg, value);
    else if (reg == 8) controller_.WriteDma(value);
    else if (reg == 10) bank_ = value;
    else if (reg == 11) controller_.Reset();
    // $C0nD, "PDMA mode enable" ([B] A2G0029 Table 2-1), and $C0nC are not
    // modelled. [C] The card's two PALs (342-0415-A and 342-0416-A, fuse maps
    // in hkzlab/MiSCUSI_AppleII_Plus on codeberg, decoded): a write to $C0nD
    // sets a latch, one to $C0nC or RESET clears it. While it is clear, a
    // start register (5 for a send, 6 or 7 for a receive) turns $C800-$CBFF
    // into the 5380's DMA port, in that direction, and an access there holds
    // RDY low until DRQ; any access to register 2 gives the RAM back.
    // [D] MAME a2scsi.cpp @ mame0289 has it, off after RESET. [C] 341-0437-A
    // writes $C0nD before each start register but never $C0nC, so nothing here
    // needs it. A driver that does would find RAM in the window.
}

uint8_t AppleScsiCard::expansionRomRead(uint16_t offset)
{
    uint8_t out = 0;
    (void)peekExpansionRom(offset, out);   // RAM, then ROM: no side effect
    return out;
}

void AppleScsiCard::expansionRomWrite(uint16_t offset, uint8_t value)
{
    if (offset < 1024) ram_[((bank_ >> 4) & 7) * 1024 + offset] = value;
}

void AppleScsiCard::DiskTarget::ResetTarget()
{
    writeMedia = 0;
    writeCount = 0;
    sense = asc = 0;
    attention = kPowerOnReset;
    stoppedMedia = 0;       // [F] after a bus reset alone: a drive told to stop, then reset
}

void AppleScsiCard::DiskTarget::AbortCommand(int lun)
{
    if (lun != 0) return;
    // [B] X3.131-1986 pp. 45-46: the unit's pending data and status are
    // cleared. X3.131-1994 § 7.6, p. 78: so is its sense data, and (p. 55)
    // nothing else: a pending UNIT ATTENTION stays. (Text layer of the scans.)
    writeMedia = 0;
    writeCount = 0;
    sense = asc = 0;
}

namespace {

std::vector<uint8_t> senseData(uint8_t key, uint8_t additional, uint8_t allocation)
{
    std::vector<uint8_t> data(18);
    data[0] = 0x70;
    data[2] = key;
    data[7] = 10;
    data[12] = additional;
    data.resize(allocation ? std::min<int>(18, allocation) : 4);
    return data;
}

std::vector<uint8_t> inquiryData(uint8_t deviceType, uint8_t allocation)
{
    std::vector<uint8_t> data(36);
    data[0] = deviceType;
    data[2] = 1;
    data[4] = 31;
    std::memcpy(data.data() + 8, "POM2    SCSI DISK       0001", 28);
    data.resize(std::min<int>(36, allocation));
    return data;
}

} // namespace

void AppleScsiCard::DiskTarget::BeginCommand(const std::vector<uint8_t>& cdb, int lun, uint64_t,
                                             ScsiCommandResult& result)
{
    // One disk per target, unit 0. [B] X3.131-1994 § 7.5.3, p. 75 (page image),
    // for a unit the target does not have: INQUIRY answers with byte 0 = $7F
    // (X3.131-1986 Table 7-10, p. 70, "Logical unit not present"), REQUEST SENSE
    // with key 5 and ASC $25, anything else is CHECK CONDITION. Unit 0's own
    // sense data and UNIT ATTENTION are not concerned.
    // [B] The same in a drive Apple shipped: Quantum ProDrive 40S/80S Product
    // Manual (June 1988) § 5.7.1.2 p. 5-16.
    // [F] Whether an Apple II utility scans the units: before 2026-12-24 every
    // number answered as the same disk. Settled by: such a utility's bus scan.
    if (lun != 0) {
        if (cdb[0] == 0x12) result.dataIn = inquiryData(0x7f, cdb[4]);
        else if (cdb[0] == 0x03) result.dataIn = senseData(5, 0x25, cdb[4]);
        else result.status = ScsiStatus::CheckCondition;
        return;
    }
    writeCount = 0;
    attention = pendingAttention();
    seenMedia = disk.mountId();
    auto fail = [&](uint8_t key, uint8_t additional) {
        result.status = ScsiStatus::CheckCondition;
        result.dataIn.clear();
        sense = key;
        asc = additional;
    };
    const uint8_t cmd = cdb[0];
    // [B] X3.131-1986 (SCSI-1) REQUEST SENSE, p. 63, and X3.131-1994 (SCSI-2)
    // p. 113, § 7.6 p. 78 (text layer of the scans): the sense data of a
    // CHECK CONDITION is kept for REQUEST SENSE and cleared by any other
    // command. Kept longer, it reported an old error after a GOOD command.
    if (cmd != 0x03) { sense = asc = 0; invalidBlockKnown = false; }
    // UNIT ATTENTION. [B] X3.131-1986 pp. 52-53 and X3.131-1994 pp. 83, 123
    // (text layer of the scans): after a power-on, a bus reset or a medium
    // change the target refuses one command with CHECK CONDITION, key 6 and
    // ASC $29 or $28. INQUIRY is served and leaves it pending; REQUEST SENSE
    // reports and clears it. [C] Apple's firmware expects it: 341-0437-A tests
    // for sense key 6 and then ASC $28 (gorlik/a2scsi-rom, a disassembly:
    // bank 6 CHECK_REQ_SENSE and FN_66, bank 9 FN_39), and answers $27 to a
    // ProDOS call, $2E (disk switched) to a SmartPort one. Its boot scan takes
    // the power-on one, so a guest meets it only after a medium change or a
    // drive reset under a running system.
    if (attention && cmd != 0x03 && cmd != 0x12) {
        fail(6, attention);
        attention = 0;
        return;
    }
    // [B] X3.131-1986 Table 6-5 p. 58 (page image): a target without linked
    // commands refuses the link and flag bits, key 5. [F] The ASC: $24 here.
    if (cdb.back() & 3) { fail(5, 0x24); return; }
    const uint32_t blocks = static_cast<uint32_t>(disk.blockCount());
    // A stopped unit is NOT READY (key 2) until it is started. [B] X3.131-1986 p. 112
    // and Quantum ProDrive 40S/80S (June 1988) p. 5-58 (page images), byte 4 bit 0;
    // p. 5-21 (text layer), the answer. ASC $04, not ready: X3.131-1994 Table 71;
    // Quantum's own code is $B2. [C] 341-0437-A sends it for a SmartPort Control $19.
    if (stopped()) switch (cmd) {
    case 0x00: case 0x01: case 0x04: case 0x08: case 0x0a:
    case 0x25: case 0x28: case 0x2a: case 0x2f: fail(2, 0x04); return;
    default: break;
    }
    switch (cmd) {
    case 0x1b: stoppedMedia = cdb[4] & 1 ? 0 : disk.mountId(); return;
    case 0x00: case 0x01: case 0x1e: return;
    // Optional in SCSI-1 (X3.131-1986 Table 8-1, p. 86), but the ROM sends them
    // (SmartPort Control $0A, $0B, $0E, $0C) and a drive of the time had them: [B]
    // Quantum Table 5-4, p. 5-15 (page image). RESERVE and RELEASE of the whole
    // unit, one initiator on the bus (extents refused, p. 5-53); SEND DIAGNOSTIC's
    // self-test; READ DEFECT DATA: an empty list (Table 5-39). REASSIGN BLOCKS stays
    // refused: an image has no bad block, and the ROM's call ends well either way.
    case 0x16: case 0x17:
        if (cdb[1] & 1) fail(5, 0x24);
        return;
    case 0x1d:
        if (!(cdb[1] & 4) || cdb[3] || cdb[4]) fail(5, 0x24);
        return;
    case 0x37:
        result.dataIn = {0, uint8_t(cdb[2] & 0x1f), 0, 0};
        result.dataIn.resize(std::min(4, cdb[7] << 8 | cdb[8]));
        return;
    case 0x03:
        if (attention && !sense) { sense = 6; asc = attention; attention = 0; }
        result.dataIn = senseData(sense, asc, cdb[4]);
        // [B] X3.131-1986 pp. 96-97 (page image) and Table 7-5 p. 65: Valid, and
        // "the logical block address of the first invalid address".
        if (sense == 5 && asc == 0x21 && invalidBlockKnown) {
            if (!result.dataIn.empty()) result.dataIn[0] |= 0x80;
            for (size_t i = 3; i < 7 && i < result.dataIn.size(); ++i)
                result.dataIn[i] = uint8_t(invalidBlock >> (8 * (6 - i)));
        }
        sense = asc = 0;
        return;
    case 0x12:
        result.dataIn = inquiryData(0, cdb[4]);
        return;
    // FORMAT UNIT. [B] X3.131-1986 p. 88 (page image), X3.131-1994 p. 158:
    // "There is no guarantee that the medium has or has not been altered". So
    // the blocks are KEPT: an image has no surface to format, and nothing is
    // written, so the rewind epoch does not move either. A protected disk
    // refuses it (key 7, S1 p. 67). FmtData = 0 has no DATA OUT; with it, the
    // four-byte header of an empty block-format list is the other mandatory
    // form (S2 Table 112, p. 160), the rest optional and refused.
    case 0x04:
        if (disk.isWriteProtected() || !disk.isWriteBackEnabled()) { fail(7, 0x27); return; }
        if ((cdb[1] & 0x10) && (cdb[1] & 7)) { fail(5, 0x24); return; }
        result.dataOutLength = (cdb[1] & 0x10) ? 4 : 0;
        return;
    // MODE SELECT(6). [B] X3.131-1986 p. 98: byte 4 is the list's length, 0
    // is no error. X3.131-1994 p. 105: SP is refused, no page being saved.
    case 0x15:
        if (cdb[1] & 1) { fail(5, 0x24); return; }
        result.dataOutLength = cdb[4];
        return;
    // MODE SENSE(6). [B] X3.131-1986 Table 8-20, p. 110 (page image): a header
    // and zero or more block descriptors. One here: [C] 341-0437-A bank 10
    // (SmartPort Set Block Size) overwrites the block length in this data and
    // sends it back with MODE SELECT, so it needs the descriptor.
    // [B] A2G0029 p. 16 (page image): the firmware answers a Status call with it.
    // [B] A drive Apple shipped gives one: Quantum ProDrive 40S/80S Product
    // Manual (June 1988) p. 5-56, "BLOCK DESCRIPTOR LENGTH = 8", with 0 blocks.
    // [F] Apple's own firmware for that drive. Settled by: a capture.
    // A count past 24 bits is 0, "all of the remaining" blocks (p. 111, text).
    case 0x1a: {
        const uint32_t n = blocks > 0xffffff ? 0 : uint32_t(blocks);
        result.dataIn = {11, 0, uint8_t((disk.isWriteProtected() || !disk.isWriteBackEnabled()) ? 128 : 0), 8,
                         0, uint8_t(n >> 16), uint8_t(n >> 8), uint8_t(n), 0, 0, 2, 0};
        result.dataIn.resize(std::min<int>(12, cdb[4]));
        return;
    }
    case 0x25: {
        const uint32_t last = blocks ? blocks - 1 : 0;
        result.dataIn = {uint8_t(last >> 24), uint8_t(last >> 16), uint8_t(last >> 8),
                         uint8_t(last), 0, 0, 2, 0};
        return;
    }
    default: break;
    }
    // VERIFY(10): the same address and length as READ(10); no block is no
    // error. [B] X3.131-1986 p. 121 (page image), X3.131-1994 p. 187 (text layer).
    const bool ten = cmd == 0x28 || cmd == 0x2a || cmd == 0x2f;
    if (!ten && cmd != 8 && cmd != 10) { fail(5, 0x20); return; }
    const uint32_t block = ten ? (uint32_t(cdb[2]) << 24 | uint32_t(cdb[3]) << 16 |
                                  uint32_t(cdb[4]) << 8 | cdb[5])
                               : ((cdb[1] & 31u) << 16 | unsigned(cdb[2]) << 8 | cdb[3]);
    const unsigned count = ten ? (unsigned(cdb[7]) << 8 | cdb[8]) : cdb[4] ? cdb[4] : 256u;
    if (block > blocks || count > blocks - block) {
        fail(5, 0x21);
        invalidBlock = std::max(block, blocks);
        invalidBlockKnown = true;
        return;
    }
    const bool compare = cmd == 0x2f && (cdb[1] & 2);   // BytChk
    if (cmd == 0x2f && !compare) {
        uint8_t scratch[512];
        for (unsigned i = 0; i < count; ++i)
            if (!disk.readBlock(block + i, scratch)) { fail(3, 0x11); return; }
        return;
    }
    if (cmd == 10 || cmd == 0x2a || compare) {
        if (!compare && (disk.isWriteProtected() || !disk.isWriteBackEnabled())) { fail(7, 0x27); return; }
        writeBlock = block;
        writeCount = count;
        writeMedia = disk.mountId();
        result.dataOutLength = size_t(count) * 512;
        return;
    }
    result.dataIn.resize(size_t(count) * 512);
    for (unsigned i = 0; i < count; ++i)
        if (!disk.readBlock(block + i, result.dataIn.data() + i * 512)) {
            fail(3, 0x11);
            return;
        }
}

// The list may only repeat what MODE SENSE and READ CAPACITY say, as nothing
// here can change. [B] X3.131-1986 pp. 98-101: a four-byte header, block
// descriptors of eight, then vendor unique bytes (page images). X3.131-1994 p. 105: a cut
// list is ASC $1A, an unsupported value ASC $26 (text layer of the scans). The
// header's byte 2 is not looked at: it is the WP of a MODE SENSE sent back.
uint8_t AppleScsiCard::DiskTarget::checkModeList(const std::vector<uint8_t>& list) const
{
    if (list.size() < 4 || list[3] % 8 || size_t(list[3]) + 4 > list.size()) return 0x1a;
    if (list[1] || list.size() > size_t(list[3]) + 4) return 0x26;   // medium type, page
    for (size_t at = 4; at < list.size(); at += 8) {
        const uint32_t blocks = uint32_t(list[at + 1]) << 16 | uint32_t(list[at + 2]) << 8 | list[at + 3];
        const uint32_t length = uint32_t(list[at + 5]) << 16 | uint32_t(list[at + 6]) << 8 | list[at + 7];
        // 0 blocks = all that remain (S1 p. 101).
        if (list[at] || (blocks && blocks != disk.blockCount()) || length != 512) return 0x26;
    }
    return 0;
}

ScsiStatus AppleScsiCard::DiskTarget::FinishDataOut(const std::vector<uint8_t>& cdb,
                                                    const std::vector<uint8_t>& bytes,
                                                    uint64_t, uint64_t&)
{
    const uint8_t cmd = cdb.empty() ? 0 : cdb[0];
    const bool list = cmd == 0x04 || cmd == 0x15;       // parameters, not blocks
    const unsigned count = writeCount;
    writeCount = 0;
    if (!disk.isLoaded() || (!list && disk.mountId() != writeMedia)) {
        sense = 6; asc = kMediumChanged;
        seenMedia = disk.mountId();     // said here: not a second time
        return ScsiStatus::CheckCondition;
    }
    if (list) {
        // FORMAT UNIT's header (X3.131-1994 pp. 159-162): the options but
        // Immed, and a list of defects, are not implemented: ASC $26.
        const uint8_t refused = cmd == 0x15 ? checkModeList(bytes)
            : bytes.size() != 4 || (bytes[1] & 0xfd) || bytes[2] || bytes[3] ? 0x26 : 0;
        if (!refused) return ScsiStatus::Good;
        sense = 5; asc = refused;
        return ScsiStatus::CheckCondition;
    }
    if (bytes.size() != size_t(count) * 512) {
        sense = 5; asc = 0x24;
        return ScsiStatus::CheckCondition;
    }
    for (unsigned i = 0; i < count; ++i) {
        if (cmd == 0x2f) {
            // [B] X3.131-1986 p. 121: a difference is key $E, MISCOMPARE; ASC
            // $1D, X3.131-1994 p. 122 (text layer).
            uint8_t block[512];
            const bool readable = disk.readBlock(writeBlock + i, block);
            if (readable && !std::memcmp(block, bytes.data() + i * 512, 512)) continue;
            sense = readable ? 0x0e : 3;
            asc = readable ? 0x1d : 0x11;
            return ScsiStatus::CheckCondition;
        }
        if (!disk.writeBlock(writeBlock + i, bytes.data() + i * 512)) {
            sense = disk.isWriteProtected() ? 7 : 3;
            asc = disk.isWriteProtected() ? 0x27 : 0x0c;
            return ScsiStatus::CheckCondition;
        }
    }
    return ScsiStatus::Good;
}

// Save bus edges as well as register values: writing the registers during
// restoration would acknowledge another byte or select a different target.
void AppleScsiCard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    const auto& c = controller_;
    const auto& b = bus_;
    const auto& l = b.m_initiator;
    // The version is 1, plus 1 when the two pending UNIT ATTENTIONs follow,
    // plus 2 when the messages' state does, plus 4 when the stopped disks do
    // (2026-12-30). Each is written only while there is one: any other record stays readable by an older POM2.
    const bool attention = targets_[0].pendingAttention() || targets_[1].pendingAttention();
    const bool message = b.m_identified || !b.m_message.empty() || b.m_resume != ScsiPhase::Command;
    const uint8_t stopped = uint8_t(targets_[0].stopped() | targets_[1].stopped() << 1);
    out.insert(out.end(), {uint8_t(1 + attention + 2 * message + (stopped ? 4 : 0)), bank_, c.m_odr, c.m_icr, c.m_mode, c.m_tcr, c.m_ser, c.m_idr,
                           c.m_arbitrating, c.m_irq, c.m_busyError, uint8_t(c.m_dma),
                           l.data, l.driveData, l.bsy, l.sel, l.atn, l.ack, l.rst,
                           uint8_t(b.m_selected ? b.m_selected->GetScsiId() : 0),
                           uint8_t(b.m_phase), b.m_targetBsy, b.m_req, b.m_msg, b.m_cd, b.m_io,
                           b.m_targetData, b.m_status});
    byteio::putU64(out, b.m_reqAtCycle);
    byteio::putU32(out, uint32_t(b.m_index));
    byteio::putU32(out, uint32_t(b.m_expected));
    sessionio::blob(out, b.m_buffer);
    sessionio::blob(out, b.m_lastCommand);
    for (const auto& t : targets_) {
        out.insert(out.end(), {t.sense, t.asc, uint8_t(t.writeCount && t.writeMedia && t.writeMedia == t.disk.mountId())});
        byteio::putU32(out, t.writeBlock);
        byteio::putU32(out, t.writeCount);
    }
    out.insert(out.end(), ram_.begin(), ram_.end());
    if (message) {
        out.push_back(b.m_identified ? uint8_t(0x80 | b.m_lun) : 0);
        out.push_back(uint8_t(b.m_resume));
        sessionio::blob(out, b.m_message);
    }
    if (stopped) out.push_back(stopped);
    if (attention) for (const auto& t : targets_) out.push_back(t.pendingAttention());
}

bool AppleScsiCard::restoreRuntime(const uint8_t* p, size_t length)
{
    if (!p || length < 44 || p[0] < 1 || p[0] > 8 || p[11] > 2 || p[20] > uint8_t(ScsiPhase::MessageIn))
        return false;
    const auto selected = p[19];
    const auto phase = ScsiPhase(p[20]);
    if ((phase == ScsiPhase::BusFree) != (selected == 0) ||
        (selected != 0 && selected != 5 && selected != 6)) return false;
    for (unsigned i : {8,9,10,13,14,15,16,17,18,21,22,23,24,25})
        if (p[i] > 1) return false;
    byteio::Reader sizes(p+28, 16);
    const auto ready = sizes.u64();
    const auto index = sizes.u32(), expected = sizes.u32();
    constexpr unsigned maxTransfer = 65535u * 512u;
    std::vector<uint8_t> buffer, last;
    sessionio::Reader r(p+44, length-44);
    const size_t attentionBytes = p[0] % 2 == 0 ? targets_.size() : 0;
    if (!r.blob(buffer, maxTransfer) || !r.blob(last, 12) || expected > maxTransfer ||
        index > buffer.size() || !r.need(22 + ram_.size())) return false;
    for (size_t i = 0; i < attentionBytes; ++i) {
        const uint8_t a = p[length - attentionBytes + i];
        if (a && a != DiskTarget::kPowerOnReset && a != DiskTarget::kMediumChanged) return false;
    }
    if (phase == ScsiPhase::Command) {
        if (buffer.size() > 12 || (buffer.empty() && !p[22]) ||
            (!buffer.empty() && buffer.size() > ScsiBus::GetCommandLength(buffer[0])) ||
            // One byte with REQ up again has had its length set: a shorter one
            // made the next ACK run a CDB past the end of its bytes.
            ((buffer.size() >= 2 || (buffer.size() == 1 && p[22])) &&
             expected != ScsiBus::GetCommandLength(buffer[0]))) return false;
    }
    struct Pending { uint8_t sense, asc, same; uint32_t block, count; };
    std::array<Pending, 2> writes{};
    for (auto& w : writes) {
        w = {r.u8(), r.u8(), r.u8(), r.u32(), r.u32()};
        if (w.same > 1 || w.count > 65535 || (w.same && !w.count)) return false;
    }

    const size_t ramAt = r.pos;
    r.pos += ram_.size();
    uint8_t identify = 0;
    auto resume = ScsiPhase::Command;
    std::vector<uint8_t> message;
    if ((p[0] - 1) & 2) {
        identify = r.u8();
        resume = ScsiPhase(r.u8());
        if (!r.blob(message, 258)) return false;            // the longest one: OnMessageByte
    }
    uint8_t stopped = 0;
    if ((p[0] - 1) & 4) {
        stopped = r.u8();
        if (!stopped || stopped > 3) return false;
    }
    if (!r.ok || r.size - r.pos != attentionBytes) return false;
    // Where the messages lead back to must be a place a phase can go on from.
    const bool inMessages = phase == ScsiPhase::MessageOut ||
                            (phase == ScsiPhase::MessageIn && p[26] != 0);
    if ((identify && (identify & 0xf8) != 0x80) || (!message.empty() && phase != ScsiPhase::MessageOut) ||
        (!inMessages && resume != ScsiPhase::Command)) return false;
    if (inMessages) switch (resume) {
    case ScsiPhase::Command:
        if (buffer.empty() ? expected != 0
                           : expected != ScsiBus::GetCommandLength(buffer[0]) || buffer.size() >= expected) return false;
        break;
    case ScsiPhase::DataIn: if (index >= buffer.size()) return false; break;
    case ScsiPhase::DataOut: if (buffer.size() >= expected) return false; break;
    case ScsiPhase::MessageIn: break;
    default: return false;
    }

    auto& c = controller_;
    bank_ = p[1];
    c.m_odr = p[2]; c.m_icr = p[3]; c.m_mode = p[4]; c.m_tcr = p[5];
    c.m_ser = p[6]; c.m_idr = p[7]; c.m_arbitrating = p[8]; c.m_irq = p[9];
    c.m_busyError = p[10]; c.m_dma = Ncr5380::DmaMode(p[11]);
    // ACK up without ICR's bit: the DMA logic's (Ncr5380::SendByte, WatchReq).
    c.m_dmaAck = c.m_dma != Ncr5380::DmaMode::None && p[17] && !(c.m_icr & Ncr5380::kIcrAssertAck);
    auto& b = bus_;
    b.m_initiator = {p[12], bool(p[13]), bool(p[14]), bool(p[15]), bool(p[16]), bool(p[17]), bool(p[18])};
    b.m_selected = selected ? b.m_targets[selected] : nullptr;
    b.m_phase = phase; b.m_targetBsy = p[21]; b.m_req = p[22]; b.m_msg = p[23];
    b.m_cd = p[24]; b.m_io = p[25]; b.m_targetData = p[26]; b.m_status = p[27];
    b.m_reqAtCycle = ready; b.m_index = index; b.m_expected = expected;
    b.m_buffer = std::move(buffer); b.m_lastCommand = std::move(last);
    b.m_message = std::move(message); b.m_resume = resume;
    b.m_identified = identify != 0; b.m_lun = identify & 7;
    c.m_lastReq = b.IsReq();           // a REQ already up is not a new edge
    for (size_t i = 0; i < targets_.size(); ++i) {
        auto& t = targets_[i];
        const auto& w = writes[i];
        t.sense = w.sense; t.asc = w.asc; t.writeBlock = w.block; t.writeCount = w.count;
        t.invalidBlockKnown = false;       // not in a record: the later timeline's
        t.writeMedia = w.same ? t.disk.mountId() : 0;
        t.attention = attentionBytes ? p[length - attentionBytes + i] : 0;
        t.stoppedMedia = stopped >> i & 1 ? t.disk.mountId() : 0;
        t.seenMedia = t.disk.mountId();    // the session's own disk: no change to report
    }
    std::copy_n(r.data + ramAt, ram_.size(), ram_.begin());
    return true;
}

} // namespace pom2::scsi
