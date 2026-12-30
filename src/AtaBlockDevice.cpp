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

#include "AtaBlockDevice.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pom2 {

namespace {
bool ataTraceOn()
{
    static const bool on = std::getenv("POM2_TRACE_CFFA") != nullptr;
    return on;
}
} // namespace

void AtaBlockDevice::reset()
{
    resetTaskFile(false);
}

void AtaBlockDevice::resetTaskFile(bool soft)
{
    // [B] ATA-2 X3T10/948D rev 4c § 8.1.1 h and Annex A.4: Device 0 posts
    //     its diagnostic result to the Error register — 01h "Device 0
    //     passed, Device 1 passed or not present" (Table 11). POM2 fits one
    //     device, and it passes.
    error_       = 0x01;
    features_    = 0x00;
    // [B] ATA-2 rev 4c § 8.1.1 g (hardware reset), § 8.2.1 g (SRST): "the
    //     device shall set the Sector Count register to 01h, the Sector
    //     Number register to 01h, the Cylinder Low register to 00h, the
    //     Cylinder High register to 00h, and the Device/Head register to
    //     00h". POM2 had SC 0, SN 0, D/H $A0 until 2026-11-29.
    sectorCount_ = 0x01;
    lba0_        = 0x01;            // Sector Number
    lba1_ = lba2_ = 0x00;           // Cylinder Low / High
    devHead_     = 0x00;
    status_      = kStDRDY | kStDSC;
    control_     = 0x00;
    phase_       = Phase::Idle;
    lba_         = 0;
    sectorsLeft_ = 0;
    pioIdx_     = 0;
    wordBuf_.fill(0);
    // [B] SanDisk CompactFlash OEM rev 12.0 §§5.1.18–19. Feature
    // $66 protects these settings across SRST only, until $CC or RESET-.
    translationRejected_ = false;
    if (!soft || !keepOnSoftReset_) {
        keepOnSoftReset_ = byteMode_ = multiple_ = false;
        numSectors_ = 63;
        numHeads_ = 16;
    }
}

uint32_t AtaBlockDevice::currentLba() const
{
    // [B] ATA-2 §§6.2.7, 7.2. Device/Head bit 6 selects
    // LBA28 direct; clear = standard CHS through the latched geometry.
    // The CFFA firmware always runs LBA, but legacy callers (and the
    // post-reset devHead_ = $00) are CHS — decoding their
    // cyl/head/sector registers as a raw LBA28 read the wrong block.
    if (devHead_ & 0x40) {
        return (static_cast<uint32_t>(devHead_ & 0x0F) << 24) |
               (static_cast<uint32_t>(lba2_) << 16) |
               (static_cast<uint32_t>(lba1_) << 8) |
                static_cast<uint32_t>(lba0_);
    }
    // [B] ATA-2 rev 4c §7.2, linear translation. Data commands validate
    // head and sector before calling this. The trace can also log non-data commands.
    const uint32_t sec1 = lba0_ ? static_cast<uint32_t>(lba0_ - 1) : 0;
    return ((((static_cast<uint32_t>(lba2_) << 8) |
               static_cast<uint32_t>(lba1_)) * numHeads_ +
             (devHead_ & 0x0F)) * numSectors_) +
           sec1;
}

void AtaBlockDevice::loadSectorToBuffer()
{
    uint8_t sector[Block512Backing::kBlockBytes];
    if (!backing_.readBlock(lba_, sector)) {
        std::memset(sector, 0, sizeof(sector)); // out-of-range LBA reads as zeros
    }
    for (size_t i = 0; i < 256; ++i) {
        wordBuf_[i] = static_cast<uint16_t>(sector[2 * i]) |
                      (static_cast<uint16_t>(sector[2 * i + 1]) << 8);
    }
    pioIdx_ = 0;
}

bool AtaBlockDevice::flushBufferToSector()
{
    uint8_t sector[Block512Backing::kBlockBytes];
    for (size_t i = 0; i < 256; ++i) {
        sector[2 * i]     = static_cast<uint8_t>(wordBuf_[i] & 0xFF);
        sector[2 * i + 1] = static_cast<uint8_t>(wordBuf_[i] >> 8);
    }
    const bool ok = backing_.writeBlock(lba_, sector);
    pioIdx_ = 0;
    return ok;
}

void AtaBlockDevice::fillIdentify()
{
    wordBuf_.fill(0);
    const uint32_t total = static_cast<uint32_t>(backing_.blockCount());

    // Plausible CHS geometry for legacy callers (16 heads × 63 sectors).
    const uint32_t spt   = 63;
    const uint32_t heads = 16;
    uint32_t cyls = total / (spt * heads);
    if (cyls > 0xFFFF) cyls = 0xFFFF;

    auto putString = [&](size_t firstWord, size_t wordLen, const char* s) {
        // [B] ATA-2 rev 4c §7.15: first character on DD15–8, space padding.
        for (size_t w = 0; w < wordLen; ++w) {
            char hi = *s ? *s++ : ' ';
            char lo = *s ? *s++ : ' ';
            wordBuf_[firstWord + w] =
                static_cast<uint16_t>((static_cast<uint8_t>(hi) << 8) |
                                       static_cast<uint8_t>(lo));
        }
    };

    wordBuf_[0]  = 0x0040;                 // general config: fixed device
    wordBuf_[1]  = static_cast<uint16_t>(cyls);
    wordBuf_[3]  = static_cast<uint16_t>(heads);
    wordBuf_[6]  = static_cast<uint16_t>(spt);
    putString(10, 10, "POM2-0001");        // serial number  (words 10..19)
    putString(23, 4,  "1.0");              // firmware rev   (words 23..26)
    putString(27, 20, "POM2 ATA Block Device"); // model      (words 27..46)
    wordBuf_[47] = 0x8001;                 // max sectors per READ/WRITE MULTIPLE = 1
    wordBuf_[49] = 0x0200;                 // capabilities: LBA supported (bit 9)
    wordBuf_[53] = translationRejected_ ? 0 : 1; // current CHS valid
    // Words 54-56 = the CURRENT (post-INITIALIZE DEVICE PARAMETERS) logical
    // geometry, and word 53 bit 0 above is the flag that says they mean
    // something ([B] ATA-1 791D rev 4c § 9.9 word 53; ATA-2 rev 4c § 7.15.21). They were left at zero while the flag
    // claimed them valid (bug hunt 4 #25) — a host that trusts the flag then
    // computes a zero-cylinder, zero-head drive. Report the geometry the
    // taskfile is actually decoding through, which after a $91 is the latched
    // pair and before it the power-on default.
    const uint32_t curSpt   = (numSectors_ != 0) ? numSectors_ : 63u;
    const uint32_t curHeads = (numHeads_   != 0) ? numHeads_   : 16u;
    uint32_t curCyls = total / (curSpt * curHeads);
    if (curCyls > 0xFFFF) curCyls = 0xFFFF;
    wordBuf_[54] = static_cast<uint16_t>(curCyls);
    wordBuf_[55] = static_cast<uint16_t>(curHeads);
    wordBuf_[56] = static_cast<uint16_t>(curSpt);
    // Current capacity in sectors (words 57-58, 32-bit low-word-first). The
    // CFFA firmware reads THIS field — not 60-61 — to size its partitions
    // ([B] firmware listing, manual 2.11 pp. 69-70, $CD1F-$CD52); leaving it zero ⇒ 0 partitions ⇒ Err $28.
    // POM2's policy, AGAINST the standard: this is the image's whole size.
    // [B] ATA-2 rev 4c § 7.15.25 (text layer): the current capacity "shall be
    // the product of words 54, 55 and 56" (Annex D.2.9 too). With 16 heads of
    // 63 sectors that product drops the last partial cylinder, so the CFFA
    // would see 1008 blocks of an 800K image's 1600, or 65520 of 65535.
    // One less when the last 32 MB partition would be exactly full: STATUS
    // returns that partition's size on 16 bits (same manual p. 63, page image),
    // so a 65536-block image was announced to ProDOS as 0 blocks. No real card
    // has that size; blocks 0-65535 still read and write.
    const uint32_t announced = (total != 0 && (total & 0xFFFF) == 0) ? total - 1 : total;
    wordBuf_[57] = static_cast<uint16_t>(announced & 0xFFFF);
    wordBuf_[58] = static_cast<uint16_t>((announced >> 16) & 0xFFFF);
    wordBuf_[59] = 0x0100 | (multiple_ ? 1 : 0); // valid, current block count
    wordBuf_[60] = static_cast<uint16_t>(total & 0xFFFF);        // LBA28 total,
    wordBuf_[61] = static_cast<uint16_t>((total >> 16) & 0xFFFF);// low word first

    pioIdx_ = 0;
}

void AtaBlockDevice::nextSector()
{
    // The register file is the driver's view of the head. It used to stand
    // still through a multi-sector transfer: after a 3-sector READ from LBA 5
    // the registers still said 5 and the count still said 3. They end on the
    // LAST sector, 7 and 0: [B] SanDisk CF OEM manual rev 12.0 §§ 5.1.11,
    // 5.1.13, 5.1.14 (text layer; the READs and READ VERIFY: "the ... number
    // of the last sector read" / "verified"); [D] MAME atastorage.cpp
    // finished_read / finished_write @ mame0289 ("unless this is the last
    // sector"), the only source here for a WRITE. POM2 left 8 until
    // 2026-12-23. No POM2-supported driver reads them back today.
    // [B] ATA-2 rev 4c §6.2.10: a zero initial count requests 256 sectors.
    if (--sectorCount_ == 0) return;                  // 0 wraps: 256 → 255 … → 0
    if (devHead_ & 0x40) {                            // LBA28
        const uint32_t lba = currentLba() + 1;
        lba0_    = static_cast<uint8_t>(lba);
        lba1_    = static_cast<uint8_t>(lba >> 8);
        lba2_    = static_cast<uint8_t>(lba >> 16);
        devHead_ = static_cast<uint8_t>((devHead_ & 0xF0) | ((lba >> 24) & 0x0F));
        return;
    }
    // Keep the increment wider than the register: a 255-sector geometry
    // must compare 256 against numSectors_ before wrapping to sector 1.
    uint16_t sector = lba0_;                          // CHS, 1-based sectors
    uint8_t  head   = devHead_ & 0x0F;
    uint16_t cyl    = static_cast<uint16_t>(lba1_ | (lba2_ << 8));
    if (++sector > numSectors_) {
        sector = 1;
        if (++head >= numHeads_) { head = 0; ++cyl; }
    }
    lba0_    = static_cast<uint8_t>(sector);
    lba1_    = static_cast<uint8_t>(cyl);
    lba2_    = static_cast<uint8_t>(cyl >> 8);
    devHead_ = static_cast<uint8_t>((devHead_ & 0xF0) | head);
}

void AtaBlockDevice::failPastEnd()
{
    // The transfer ends at the first sector the medium has not. Those before
    // it are done, and the taskfile, which nextSector has stepped, names it:
    // [B] SanDisk CF OEM manual rev 12.0 §§ 5.1.11, 5.1.13-14 and Write Sector(s)
    // (text layer): "the read terminates at the sector where the error
    // occurred. The Command Block registers contain the cylinder, head and
    // sector number of the sector where the error occurred"; for a write "of
    // more than one sector" the same. Write Multiple: the Sector Count keeps
    // "the residual number of sectors". [B] ATA-2 rev 4c § 7.25 ERROR OUTPUTS.
    // [F] A card that checks the whole range before its first sector: neither
    // text rules it out. Settled by: READ of 4 sectors at capacity - 2 on a CFFA.
    // DRQ stays low for it: optional on an error ([B] ATA-2 § 8.3 g).
    error_       = kErrIDNF;
    status_      = kStDRDY | kStDSC | kStERR;
    phase_       = Phase::Idle;
    sectorsLeft_ = 0;
}

void AtaBlockDevice::startCommand(uint8_t cmd)
{
    // A command written while the host has the OTHER device selected is not
    // ours to run — [B] ATA-2 rev 4c § 8.7 c (text layer): with Device 0
    // alone, a write to the Command register while Device 1 is selected is
    // ignored. [D] MAME `ata_hle_device_base::command_w`, the same
    // (machine/atahle.cpp:800-801 @ mame0289). The CFFA firmware probes
    // the slave by setting register 6 bit 4 and issuing IDENTIFY. Answering
    // it advertised a second drive that was the same medium.
    // EXECUTE DEVICE DIAGNOSTIC runs whichever device is selected, and ends
    // with the post-reset taskfile and a diagnostic CODE in the Error
    // register. [B] ATA-2 X3T10/948D rev 4c § 7.13 and Table 11 (text layer):
    // "the device selection bit in the Device/Head register is ignored";
    // Sector Count 01h, Sector Number 01h, cylinder 0, Device/Head 00h; 01h =
    // "Device 0 passed, Device 1 passed or not present", while 00h means
    // "Device 0 failed". It completed as a no-op, so a driver read 00h —
    // a failed drive (bug hunt 2026-12-22).
    if (cmd == kCmdDiagnostic) {
        phase_       = Phase::Idle;
        sectorsLeft_ = 0;
        pioIdx_      = 0;
        advanceRegs_ = false;
        sectorCount_ = 0x01;
        lba0_        = 0x01;
        lba1_ = lba2_ = 0x00;
        devHead_     = 0x00;
        error_       = 0x01;
        status_      = kStDRDY | kStDSC;
        return;
    }
    if (!selected()) return;

    // The opcode as dispatched: the "without retries" twins and WRITE VERIFY
    // fold onto their base command (an image has no retry to skip and no
    // read-back that can differ), SEEK and RECALIBRATE take their low nibble
    // as don't-care. [B] ATA-2 rev 4c Table 10, §§ 7.26-7.28, § 7.40.
    uint8_t op = cmd;
    if (cmd == kCmdReadNoRetry) op = kCmdRead;
    else if (cmd == kCmdWriteNoRetry || cmd == kCmdWriteVerify) op = kCmdWrite;
    else if (cmd == kCmdVerifyNoRetry) op = kCmdVerify;
    else if ((cmd & 0xF0) == kCmdSeek) op = kCmdSeek;
    else if ((cmd & 0xF0) == kCmdRecalibrate) op = kCmdRecalibrate;

    error_  = 0x00;
    status_ = kStDRDY | kStDSC; // BSY would pulse on real silicon; we settle instantly
    advanceRegs_ = (op == kCmdRead || op == kCmdReadMulti ||
                    op == kCmdWrite || op == kCmdWriteMulti);
    const bool addressed = advanceRegs_ || op == kCmdVerify || op == kCmdSeek;

    if (ataTraceOn()) {
        std::fprintf(stderr,
            "[ATA] cmd=$%02X lba=%u count=%u devHead=$%02X blocks=%zu\n",
            cmd, currentLba(),
            (sectorCount_ == 0) ? 256u : sectorCount_,
            devHead_, backing_.blockCount());
    }

    // [B] ATA-2 §7.18 applies to all media accesses, including LBA.
    if (translationRejected_ && addressed) {
        error_ = kErrIDNF;
        status_ |= kStERR;
        phase_ = Phase::Idle;
        return;
    }
    // SanDisk §§5.1.19, 5.1.28: C4/C5 require a successful C6.
    if ((op == kCmdReadMulti || op == kCmdWriteMulti) && !multiple_) {
        error_ = kErrABRT;
        status_ |= kStERR;
        phase_ = Phase::Idle;
        return;
    }
    // A coordinate outside the programmed track must not alias another
    // track's data. ATA-2 §7.2: sector 1 is first, head 0 is first.
    if (addressed && !(devHead_ & 0x40) &&
        (lba0_ == 0 || lba0_ > numSectors_ || (devHead_ & 0x0F) >= numHeads_)) {
        error_ = kErrIDNF;
        status_ = kStDRDY | kStDSC | kStERR;
        phase_ = Phase::Idle;
        return;
    }
    switch (op) {
        case kCmdVerify: {
            // READ VERIFY: a READ with no data phase. [B] ATA-2 rev 4c
            // § 7.26: "identical to the READ SECTOR(S) command, except that
            // the DRQ bit is never set". The same IDNF past the end; on
            // success the taskfile steps as a READ's does ([D] MAME
            // atastorage.cpp:706-720 @ mame0289 runs it through
            // read_first_sector / next_sector).
            const uint32_t requestedCount =
                (sectorCount_ == 0) ? 256u : sectorCount_;
            const size_t blocks = backing_.blockCount();
            const uint32_t first = currentLba();
            phase_ = Phase::Idle;
            // It stops at the first sector the medium has not (failPastEnd).
            for (uint32_t i = 0; i < requestedCount; ++i) {
                if (static_cast<size_t>(first) + i >= blocks) { failPastEnd(); break; }
                nextSector();
            }
            break;
        }
        case kCmdSeek:
            // [B] ATA-2 rev 4c § 7.28 / SanDisk CF rev 12.0 Table 5-43: no
            // data, IDNF for an address the medium does not hold.
            phase_ = Phase::Idle;
            if (currentLba() >= backing_.blockCount()) {
                error_  = kErrIDNF;
                status_ = kStDRDY | kStDSC | kStERR;
            }
            break;
        case kCmdRecalibrate:
            // [B] ATA-2 rev 4c § 7.27 NORMAL OUTPUTS: cylinder 0, head 0, and
            // the Sector Number 1 in CHS mode, 0 in LBA mode.
            phase_   = Phase::Idle;
            lba1_ = lba2_ = 0x00;
            lba0_    = (devHead_ & 0x40) ? 0x00 : 0x01;
            devHead_ = static_cast<uint8_t>(devHead_ & 0xF0);
            break;
        case kCmdIdentify:
            fillIdentify();
            sectorsLeft_ = 1;
            phase_  = Phase::PioIn;
            status_ = kStDRDY | kStDSC | kStDRQ;
            break;

        case kCmdRead:
        case kCmdReadMulti: {
            // A READ whose range leaves the medium is ID NOT FOUND, not a
            // zero-filled sector with a clean status (bug hunt 4 #11). [B]
            // ATA-1 rev 4c § 7.2.9 / ATA-2 rev 4c § 6.2.8: IDNF = "the
            // requested sector's ID field could not be found". WRITE already refused; READ handed the caller 512 zeros
            // and CLC, so a driver reading past a truncated image saw a valid
            // (empty) block instead of an error.
            const uint32_t requestedLba = currentLba();
            const uint32_t requestedCount =
                (sectorCount_ == 0) ? 256u : sectorCount_;
            const size_t blocks = backing_.blockCount();
            // Of a range that crosses the end, the good sectors are read first.
            if (requestedLba >= blocks) { failPastEnd(); break; }
            lba_         = requestedLba;
            sectorsLeft_ = static_cast<uint16_t>(requestedCount);
            loadSectorToBuffer();
            phase_  = Phase::PioIn;
            status_ = kStDRDY | kStDSC | kStDRQ;
            break;
        }

        case kCmdWrite:
        case kCmdWriteMulti: {
            // ATA-1: a WRITE to a write-protected device must abort — ERR set
            // in Status, ABRT in the Error register, no DRQ — rather than
            // accept the data and silently drop it in flushBufferToSector
            // (which returns "success" to ProDOS). The HDV synthetic card
            // surfaces WP via its own status path; the ATA/CFFA path does it
            // here so a WP 2IMG can't be "written" without an error.
            const uint32_t requestedLba = currentLba();
            const uint32_t requestedCount =
                (sectorCount_ == 0) ? 256u : sectorCount_;
            const size_t blocks = backing_.blockCount();
            // A range that crosses the end: the image receives the sectors it
            // has, then the command ends in error (failPastEnd).
            const bool outside = requestedLba >= blocks;
            if (backing_.isWriteProtected() || outside) {
                // Two different faults, two different Error-register codes
                // ([B] ATA-1 rev 4c § 7.2.9): a write-protected medium ABORTS the command,
                // an address off the end is ID NOT FOUND. They used to share
                // ABRT, so a driver could not tell "locked disk" from "block
                // past the end" — and READ reported neither.
                // ERR alone: DF is ATA-1's Drive Write Fault ([B] § 7.2.13), a write that
                // was attempted and failed — not a command refused before any
                // data moved. MAME's security_error / IDNF paths set ERR only
                // ([D] machine/atastorage.cpp @ mame0289, `m_status |= IDE_STATUS_ERR`).
                error_  = outside ? kErrIDNF : kErrABRT;
                status_ = kStDRDY | kStDSC | kStERR;
                phase_  = Phase::Idle;
                break;
            }
            lba_         = requestedLba;
            sectorsLeft_ = static_cast<uint16_t>(requestedCount);
            pioIdx_     = 0;
            phase_  = Phase::PioOut;
            status_ = kStDRDY | kStDSC | kStDRQ; // host now feeds the first sector
            break;
        }

        case kCmdFeatures:
            phase_ = Phase::Idle;
            pioIdx_ = 0;
            // The subcommands ATA-2 rev 4c Table 14 defines AND the SanDisk
            // CF manual rev 12.0 Table 5-27 lists ([B] both, text layer);
            // anything else is ABRT ([B] ATA-2 § 7.29, quoted at kCmdNop).
            // SanDisk's $69/$96/$9A ("accepted for backward compatibility
            // with the SDP Series") are reserved values in ATA-2: ABRT.
            switch (features_) {
                case 0x01: byteMode_ = true; break;
                case 0x81: byteMode_ = false; break;
                case 0x66: keepOnSoftReset_ = true; break;
                case 0xCC: keepOnSoftReset_ = false; break;
                // Write cache on, read look-ahead off, 4 ECC bytes on READ/
                // WRITE LONG: nothing an image can show (and LONG is ABRT).
                case 0x02: case 0x55: case 0xBB: break;
                case 0x03:
                    // Set transfer mode from the Sector Count. PIO default
                    // ($00; $01 = the same with IORDY off — [B] SanDisk
                    // Table 5-27 notes "d is ignored", while ATA-2 § 7.29
                    // makes $01 conditional on IORDY being disableable,
                    // which IDENTIFY word 49 bit 10 does not claim) and PIO
                    // flow-control mode 0 ($08), the only mode IDENTIFY
                    // word 51 = 0 advertises. [D] MAME atahle.cpp:281-300 @
                    // mame0289 also takes flow-control modes 1 and 2.
                    // DMA modes: ABRT, the CFFA has no DMA.
                    if (sectorCount_ != 0x00 && sectorCount_ != 0x01 &&
                        sectorCount_ != 0x08) {
                        error_  = kErrABRT;
                        status_ |= kStERR;
                    }
                    break;
                default:
                    error_  = kErrABRT;
                    status_ |= kStERR;
                    break;
            }
            break;

        case kCmdSetMulti:
            phase_ = Phase::Idle;
            multiple_ = sectorCount_ == 1; // IDENTIFY word 47
            if (sectorCount_ > 1) {
                error_ = kErrABRT;
                status_ |= kStERR;
            }
            break;

        case kCmdInitParams:
            // [B] ATA-2 §§7.2, 7.18. POM2 supports 1..255 sectors
            // per track. Zero means 256 only for a data transfer.
            phase_ = Phase::Idle;
            translationRejected_ = sectorCount_ == 0;
            if (translationRejected_) {
                error_ = kErrABRT;
                status_ |= kStERR;
                break;
            }
            numSectors_ = sectorCount_;
            numHeads_ = static_cast<uint8_t>((devHead_ & 0x0F) + 1);
            break;

        case kCmdNop:
        default:
            // NOP and every command not listed above (sources at kCmdNop):
            // ERR + ABRT, no data, the other registers unchanged ([B] ATA-2
            // rev 4c § 7.20 NORMAL OUTPUTS). Until 2026-12-22 every unknown
            // opcode completed as a clean no-op, so a driver that sent
            // FLUSH CACHE or a WRITE DMA was told it had worked.
            error_  = kErrABRT;
            status_ = kStDRDY | kStDSC | kStERR;
            phase_  = Phase::Idle;
            break;
    }
}

uint16_t AtaBlockDevice::cs0_r(uint8_t reg)
{
    // Device 1 selected on a cable that has only Device 0.
    // [B] ATA-2 X3T10/0948D rev 4c § 8.7, "Device 0 only configurations", the
    // first and recommended method (text layer): d, a read of any register but
    // Status and Alternate Status "shall complete as if device 0 was
    // selected"; e, "a read of the Status or Alternate status register returns
    // the value 00H".
    // [D] MAME `ata_hle_device_base::command_r` (machine/atahle.cpp:530-635 @
    // mame0289): the same, under `m_single_device`.
    // Status 0 has DRDY clear, which is what makes the CFFA slave scan come
    // back empty instead of cloning the master. The data port stays shut,
    // POM2's choice: a stray read there would eat the master's PIO sector.
    if (!selected() && ((reg & 0x07) == 0 || (reg & 0x07) == 7)) return 0x0000;
    switch (reg & 0x07) {
        case 0: { // data port (PIO in)
            if (phase_ != Phase::PioIn) return 0xFFFF;
            const size_t i = pioIdx_++;
            const uint16_t w = byteMode_
                ? (wordBuf_[i / 2] >> (8 * (i & 1))) & 0xFF
                : wordBuf_[i];
            if (pioIdx_ >= (byteMode_ ? 512u : 256u)) {
                // Sector complete.
                if (advanceRegs_) nextSector();
                if (sectorsLeft_ > 0) --sectorsLeft_;
                if (sectorsLeft_ > 0 && static_cast<size_t>(++lba_) >= backing_.blockCount()) {
                    failPastEnd();
                } else if (sectorsLeft_ > 0) {
                    loadSectorToBuffer();      // DRQ stays set for the next sector
                } else {
                    phase_  = Phase::Idle;
                    status_ = kStDRDY | kStDSC; // DRQ cleared
                }
            }
            return w;
        }
        case 1: return error_;
        case 2: return sectorCount_;
        case 3: return lba0_;
        case 4: return lba1_;
        case 5: return lba2_;
        case 6: return devHead_;
        case 7: return status_;
    }
    return 0xFF;
}

void AtaBlockDevice::cs0_w(uint8_t reg, uint16_t val)
{
    const uint8_t v = static_cast<uint8_t>(val & 0xFF);
    // Only a held SRST shows BSY here (cs1_w). [B] ATA-2 rev 4c § 6.2.12:
    // with BSY set a command block write "shall be ignored by the device".
    if (status_ & kStBSY) return;
    switch (reg & 0x07) {
        case 0: { // data port (PIO out)
            // Shut while the absent slave is selected, POM2's choice as in
            // cs0_r: its words must not enter the master's pending sector.
            // [B] ATA-2 rev 4c § 8.7 b (text layer) reads otherwise: a write
            // to any command block register but Command "shall complete as if
            // device 0 was selected".
            if (!selected() || phase_ != Phase::PioOut) return;
            const size_t i = pioIdx_++;
            if (!byteMode_) wordBuf_[i] = val;
            else if (i & 1) wordBuf_[i / 2] |= static_cast<uint16_t>(v << 8);
            else wordBuf_[i / 2] = v;
            if (pioIdx_ >= (byteMode_ ? 512u : 256u)) {
                if (!flushBufferToSector()) {
                    error_       = kErrABRT;
                    status_      = kStDRDY | kStDSC | kStDF | kStERR;
                    phase_       = Phase::Idle;
                    sectorsLeft_ = 0;
                    return;
                }
                if (advanceRegs_) nextSector();
                if (sectorsLeft_ > 0) --sectorsLeft_;
                if (sectorsLeft_ > 0 && static_cast<size_t>(++lba_) >= backing_.blockCount()) {
                    failPastEnd();
                } else if (sectorsLeft_ == 0) { // else DRQ stays set for the next sector

                    phase_  = Phase::Idle;
                    status_ = kStDRDY | kStDSC; // DRQ cleared
                }
            }
            return;
        }
        case 1: features_    = v; return;
        case 2: sectorCount_ = v; return;
        case 3: lba0_        = v; return;
        case 4: lba1_        = v; return;
        case 5: lba2_        = v; return;
        case 6: devHead_     = v; return;
        case 7: startCommand(v);  return;
    }
}

uint16_t AtaBlockDevice::cs1_r(uint8_t reg)
{
    // Offset 6 = alternate status (same value as the primary status register,
    // but reading it does not clear a pending interrupt — moot, no IRQ here).
    // 0 for the absent Device 1, as in cs0_r ([B] ATA-2 rev 4c § 8.7 e).
    if ((reg & 0x07) == 6) return selected() ? status_ : uint8_t{0};
    return 0xFF;
}

void AtaBlockDevice::cs1_w(uint8_t reg, uint16_t val)
{
    // Offset 6 = device control: bit 2 = SRST (software reset). It is a
    // level: [B] ATA-2 rev 4c § 6.2.6 "The device is held reset when this bit
    // is set", § 8.2.1 b, f, h: BSY from SRST = 1 until the host clears it.
    // The time the device then takes is not modelled: ready at once.
    if ((reg & 0x07) == 6) {
        const bool held = (control_ & 0x04) != 0;
        const uint8_t v = static_cast<uint8_t>(val & 0xFF);
        if (v & 0x04) {
            resetTaskFile(true);          // clears control_ too
            status_ = kStBSY;
        } else if (held) {
            status_ = kStDRDY | kStDSC;
        }
        control_ = v;
    }
}

void AtaBlockDevice::appendSnapshotState(std::vector<uint8_t>& out) const
{
    // A rewind mid-PIO used to desync the 512-byte stream: the guest's
    // firmware resumed pulling data words from wherever the LIVE pioIdx_
    // happened to sit, not where the restored machine's firmware was.
    out.push_back(error_);
    out.push_back(features_);
    out.push_back(sectorCount_);
    out.push_back(lba0_);
    out.push_back(lba1_);
    out.push_back(lba2_);
    out.push_back(devHead_);
    out.push_back(status_);
    out.push_back(control_);
    // Bit 7 = an IDENTIFY in flight (the taskfile does not step at its end):
    // the layout is fixed, the bit is free (bug hunt 2026-12-09).
    out.push_back(static_cast<uint8_t>(static_cast<uint8_t>(phase_) |
                  (byteMode_ ? 0x40 : 0) | (multiple_ ? 0x20 : 0) |
                  (keepOnSoftReset_ ? 0x10 : 0) | (translationRejected_ ? 0x08 : 0) |
                  (phase_ != Phase::Idle && !advanceRegs_ ? 0x80 : 0)));
    for (int i = 0; i < 4; ++i)
        out.push_back(static_cast<uint8_t>(lba_ >> (8 * i)));
    out.push_back(static_cast<uint8_t>(sectorsLeft_));
    out.push_back(static_cast<uint8_t>(sectorsLeft_ >> 8));
    out.push_back(static_cast<uint8_t>(pioIdx_));
    out.push_back(static_cast<uint8_t>(pioIdx_ >> 8));
    for (uint16_t w : wordBuf_) {
        out.push_back(static_cast<uint8_t>(w));
        out.push_back(static_cast<uint8_t>(w >> 8));
    }
    out.push_back(numSectors_);
    out.push_back(numHeads_);
}

size_t AtaBlockDevice::loadSnapshotState(const uint8_t* data, size_t len)
{
    if (data == nullptr || len < kSnapshotBytes) return 0;
    size_t p = 0;
    error_       = data[p++];
    features_    = data[p++];
    sectorCount_ = data[p++];
    lba0_        = data[p++];
    lba1_        = data[p++];
    lba2_        = data[p++];
    devHead_     = data[p++];
    status_      = data[p++];
    control_     = data[p++];
    const uint8_t ph = data[p++];
    // Older records have all three CF flags clear.
    byteMode_ = (ph & 0x40) != 0;
    multiple_ = (ph & 0x20) != 0;
    keepOnSoftReset_ = (ph & 0x10) != 0;
    translationRejected_ = (ph & 0x08) != 0;
    const uint8_t phase = ph & 0x07;
    phase_ = (phase == 1) ? Phase::PioIn : (phase == 2) ? Phase::PioOut
                                                        : Phase::Idle;
    // Bit 7 marks an IDENTIFY (no step at its end); an older blob has it
    // clear and reads as a READ/WRITE, as it always did.
    advanceRegs_ = (phase_ != Phase::Idle) && !(ph & 0x80);
    if (translationRejected_ && (advanceRegs_ || phase_ == Phase::PioOut)) {
        phase_ = Phase::Idle;
        advanceRegs_ = false;
        status_ &= ~kStDRQ;
    }
    lba_ = 0;
    for (int i = 0; i < 4; ++i)
        lba_ |= static_cast<uint32_t>(data[p++]) << (8 * i);
    sectorsLeft_ = static_cast<uint16_t>(data[p] | (data[p + 1] << 8)); p += 2;
    pioIdx_     = static_cast<size_t>(data[p] | (data[p + 1] << 8));   p += 2;
    // Reject a cursor at or beyond the end before indexing wordBuf_.
    if (pioIdx_ >= (byteMode_ ? 512u : 256u)) pioIdx_ = 0;
    for (auto& w : wordBuf_) {
        w = static_cast<uint16_t>(data[p] | (data[p + 1] << 8));
        p += 2;
    }
    numSectors_ = data[p++];
    numHeads_   = data[p++];
    if (numSectors_ == 0) numSectors_ = 63;   // CHS divide-by-zero guard
    if (numHeads_   == 0) numHeads_   = 16;
    return p;
}

} // namespace pom2
