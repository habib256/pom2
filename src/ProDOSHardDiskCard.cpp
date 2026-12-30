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

#include "ProDOSHardDiskCard.h"
#include "Logger.h"
#include "SlotRomAsm.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace {

// ── 256-byte slot ROM layout (offsets from $Cn00) ─────────────────────────
// The page is assembled (SlotRomAsm.h): regions declare where they start and
// end, and every address in the code is a label. Before that, the write
// routine here was ONE byte from the SmartPort failure — it ended at $CnBF
// with STATUS starting at $CnC0.
constexpr uint8_t  kBootOff    = 0x20;
/// Shared error tail, between the boot routine's exits (which end at $Cn43)
/// and the ProDOS driver. Both transfer routines BRANCH here rather
/// than carrying their own `LDA #err / SEC / RTS`, which is what buys the room
/// for WRITE to pre-flight the bay at all — see the layout note in buildRom().
/// It grew from 11 to 19 bytes when it took on the second question ("is the
/// block ON the medium?"), and everything below it moved down.
constexpr uint8_t  kErrNoDev   = 0x45;   // → A = $27 / $28 / $2B, SEC, RTS
constexpr uint8_t  kDriverOff  = 0x58;
constexpr uint8_t  kReadOff    = 0x6E;
constexpr uint8_t  kWriteOff   = 0x9C;
constexpr uint8_t  kStatusOff  = 0xD0;
/// The driver entry where real cards have it — see buildRom().
constexpr uint8_t  kFixedEntryOff = 0x0A;
/// Boot failure, part 1: the autostart-scan test, between that entry and the
/// boot routine, and its two exits after the routine — see buildRom().
constexpr uint8_t  kBootFailOff = 0x0D;
constexpr uint8_t  kBootExitOff = 0x3E;
/// Boot failure, part 2: restore the I/O hooks, print "ERR", cold BASIC.
constexpr uint8_t  kBootMsgOff = 0xE3;
/// The ProDOS entry ($CnFF points here, not at the dispatch): latch ProDOS's
/// unit byte into $C0n6 so the card knows which drive, then JMP to the
/// dispatch. It lives in the free bytes above the boot-failure message
/// because the dispatch region is exactly full (22 of 22).
constexpr uint8_t  kEntryOff   = 0xF2;

// Block-level I/O trace, gated by POM2_TRACE_HDV=1 (mirrors the env-var
// diagnostics in DiskIICard.cpp / Memory.cpp). One line per 512-byte block
// transfer — enough to see the read/write sequence around a game crash
// without drowning in 512 lines per block.
bool hdvTraceOn()
{
    // POM2_TRACE_HANG implies HDV tracing too, so a single env var captures
    // both the frozen-loop dump and the block-read sequence that led to it.
    static const bool on = std::getenv("POM2_TRACE_HDV")  != nullptr ||
                           std::getenv("POM2_TRACE_HANG") != nullptr;
    return on;
}

} // namespace

ProDOSHardDiskCard::ProDOSHardDiskCard(int slotNum)
    : slot(slotNum)
{
    buildRom();
}

ProDOSHardDiskCard::~ProDOSHardDiskCard() { ProDOSHardDiskCard::rescueUnsavedMedia(); }

void ProDOSHardDiskCard::rescueUnsavedMedia()
{
    for (auto& backing : backings_) (void)backing.rescueUnsaved("HDV");
}

void ProDOSHardDiskCard::mediumChanged(int drive)
{
    // The firmware-visible cursor ($C0n0/$C0n1 block select + the byte
    // offset inside it) belongs to the selected drive. adoptDrive is what
    // pom2::mountBlockCard calls — the path a GUI mount actually takes — and
    // it used to forward to the backing alone, leaving the OUTGOING image's
    // cursor pointed into the incoming one.
    if (drive != drive_) return;
    // In the middle of a block: the driver's loop goes on, and its next bytes
    // used to land at the start of the NEW disk's block 0, its boot block.
    if (streamOffset != 0) {
        failInterruptedTransfer(drive, static_cast<int>(streamOffset));
        return;                        // the next command clears it
    }
    selectedBlock = 0;
    streamOffset  = 0;
    blockWriteLatched_ = writePrimed_ = false;
}

bool ProDOSHardDiskCard::loadDrive(int drive, const std::string& path)
{
    if (!validDrive(drive)) { lastError_ = "no such drive"; return false; }
    const bool ok = backings_[drive].loadImage(path);
    lastError_ = ok ? std::string{} : backings_[drive].lastError();
    if (ok) mediumChanged(drive);   // a failed mount keeps the old medium
    return ok;
}

bool ProDOSHardDiskCard::adoptDrive(int drive,
                                    pom2::Block512Backing::PreparedImage&& p)
{
    if (!validDrive(drive)) { lastError_ = "no such drive"; return false; }
    const bool ok = backings_[drive].adoptImage(std::move(p));
    lastError_ = ok ? std::string{} : backings_[drive].lastError();
    // Only a medium that changed resets the transfer state: a FAILED adopt
    // leaves the old one mounted mid-transfer (bug hunt 2026-09-29).
    if (ok) mediumChanged(drive);
    return ok;
}

bool ProDOSHardDiskCard::loadImageFromBytes(std::vector<uint8_t> bytes,
                                            const std::string& label,
                                            const std::string& hostFolder)
{
    // Drive 1: a synthesised host-folder volume is the boot volume.
    return loadDriveFromBytes(0, std::move(bytes), label, hostFolder);
}

bool ProDOSHardDiskCard::loadDriveFromBytes(int drive, std::vector<uint8_t> bytes,
                                            const std::string& label,
                                            const std::string& hostFolder)
{
    if (!validDrive(drive)) { lastError_ = "no such drive"; return false; }
    const bool ok = backings_[drive].loadFromBytes(std::move(bytes), label, hostFolder);
    lastError_ = ok ? std::string{} : backings_[drive].lastError();
    if (ok) mediumChanged(drive);
    return ok;
}

bool ProDOSHardDiskCard::ejectDrive(int drive)
{
    if (!validDrive(drive)) return false;
    pom2::Block512Backing& b = backings_[drive];
    // Save-on-eject policy lives here (the card owns the user-facing eject):
    // flush dirty blocks first when write-back is on and the medium allows it,
    // then drop the image. b.saveDirty() is itself a guarded no-op.
    // `isMediumLocked()`, not `isWriteProtected()`: a notch flipped on the
    // mounted image must not make the eject drop blocks the guest already
    // wrote (Block512Backing::isMediumLocked).
    if (b.isLoaded() && b.hasUnsavedChanges() &&
        b.isWriteBackEnabled() && !b.isMediumLocked()) {
        if (!b.saveDirty()) {
            lastError_ = b.lastError();
            pom2::log().warn("HDV", "Save-on-eject failed on drive " +
                             std::to_string(drive + 1) + ": " + lastError_);
            return false;
        }
    }
    b.eject();
    lastError_.clear();
    mediumChanged(drive);
    return true;
}

bool ProDOSHardDiskCard::detachDrive(int drive,
                                     pom2::Block512Backing::PendingWriteBack& out)
{
    if (!validDrive(drive)) return false;
    pom2::Block512Backing& b = backings_[drive];
    if (!(b.isLoaded() && b.hasUnsavedChanges() &&
          b.isWriteBackEnabled() && !b.isMediumLocked()))
        return true;                     // nothing to write: out stays invalid
    out = b.takeDetachWriteBack(std::move(out.dirtyBytes));   // phase 0's buffer
    return true;
}

bool ProDOSHardDiskCard::saveDirty()
{
    bool ok = true;
    lastError_.clear();
    for (int d = 0; d < kDrives; ++d) {
        if (backings_[d].saveDirty()) continue;
        ok = false;
        if (!lastError_.empty()) lastError_ += "; ";
        lastError_ += "drive " + std::to_string(d + 1) + ": " +
                      backings_[d].lastError();
    }
    return ok;
}

// ── Bays ─────────────────────────────────────────────────────────────────

pom2::MediaBayInfo ProDOSHardDiskCard::bayInfo(int bay) const
{
    pom2::MediaBayInfo info;
    if (!validDrive(bay)) return info;
    info.typeKey           = "hdv";
    info.kindLabel         = "ProDOS HDV";
    const pom2::Block512Backing& b = backings_[bay];
    info.loaded            = b.isLoaded();
    info.busy              = b.isBusy();
    info.path              = b.path();
    // Already the copy when diverted; said so for the DAN ][, whose bays this
    // reports and whose keys follow `divertedTo` (StorageCoordinator).
    if (!b.divertedFrom().empty()) info.divertedTo = b.path();
    info.divertedFrom      = b.divertedFrom();
    info.hostFolder        = b.hostFolder();
    info.folderSync        = b.folderSync();
    info.lastError         = b.lastError();
    info.blockCount        = static_cast<uint32_t>(b.blockCount());
    info.writeProtected    = b.isWriteProtected();
    info.fileWriteProtected = b.isWriteProtected();
    info.writeBackEnabled  = b.isWriteBackEnabled();
    info.hasUnsavedChanges = b.hasUnsavedChanges();
    info.unsavedBlocks     = b.dirtyBlockCount();
    info.supportsWriteBack = b.canWriteBack();
    info.persistenceState  = b.persistenceState();
    info.persistenceError  = b.persistenceError();
    info.mountId           = b.mountId();
    return info;
}

bool ProDOSHardDiskCard::mountBay(int bay, const std::string& path,
                                  std::string& errOut)
{
    if (!validDrive(bay)) { errOut = "invalid bay"; return false; }
    if (!loadDrive(bay, path)) { errOut = lastError_; return false; }
    errOut.clear();
    return true;
}

bool ProDOSHardDiskCard::adoptBay(int bay,
                                  pom2::Block512Backing::PreparedImage&& prepared,
                                  std::string& errOut)
{
    if (!validDrive(bay)) { errOut = "invalid bay"; return false; }
    if (!adoptDrive(bay, std::move(prepared))) {
        // Every bay here has block backing: a false return is a real
        // failure, and must never read as "fall back and retry".
        errOut = lastError_.empty() ? std::string("image could not be adopted")
                                    : lastError_;
        return false;
    }
    errOut.clear();
    return true;
}

bool ProDOSHardDiskCard::flushBay(int bay, std::string& errOut)
{
    errOut.clear();
    if (!validDrive(bay)) { errOut = "no such bay"; return false; }
    pom2::Block512Backing& b = backings_[bay];
    if (!b.isLoaded() || !b.hasUnsavedChanges()) return true;
    if (b.saveDirty()) return true;
    errOut = b.lastError().empty() ? std::string("write-back failed") : b.lastError();
    return false;
}

bool ProDOSHardDiskCard::prepareEjectBay(
    int bay, pom2::Block512Backing::PendingWriteBack& out, std::string& errOut)
{
    errOut.clear();
    if (!validDrive(bay)) return false;  // empty errOut → caller falls back
    return detachDrive(bay, out);
}

void ProDOSHardDiskCard::onReset()
{
    selectedBlock = 0;
    streamOffset = 0;
    blockWriteLatched_ = writePrimed_ = false;   // a block cut here stays the old one
    abortStream_ = abortFailed_ = false;
    drive_ = 0;
}

// A swap under a restored machine (pom2::mountSessionDrive) in the middle of
// a block: the bytes the guest has left get $FF / go nowhere — never the new
// disk's — and the status reports bit 5 so the driver's error tail can fail
// the call. [F] A real hard disk does not change medium; this is POM2's
// choice for an event only its swap can make, the same as the SmartPort
// card's. Settled by: nothing on the iron — it is a policy.
int ProDOSHardDiskCard::transferInFlight(int bay) const
{
    return (bay == drive_ && streamOffset != 0) ? static_cast<int>(streamOffset) : 0;
}

void ProDOSHardDiskCard::failInterruptedTransfer(int bay, int offset)
{
    if (bay != drive_ || offset <= 0) return;
    streamOffset = static_cast<size_t>(offset) % kBlockBytes;
    abortStream_ = streamOffset != 0;
    abortFailed_ = true;
    blockWriteLatched_ = writePrimed_ = false;
}

// $CnFC-$CnFD is the medium's size in blocks, $0000 = "ask STATUS" ([B] ProDOS
// 8 TRM, the block-device signature). ALS's CP/M Plus 3.01C for ProDOS reads it
// there and picks its block numbers, 8 or 16 bits, from it: the NOP fill of
// before 2026-12-13, 60 138 blocks, made garbage of an 800K volume's files.
// One field for two drives: with two sizes mounted it says $0000.
uint8_t ProDOSHardDiskCard::mediumSizeByte(int shift) const
{
    const auto blocks = [](const pom2::Block512Backing& b) {
        return b.isLoaded() ? std::min<std::size_t>(b.blockCount(), 0xFFFFu) : std::size_t{0};
    };
    const std::size_t one = blocks(backings_[0]), two = blocks(backings_[1]);
    const std::size_t size = (one == 0 || two == 0) ? one + two : (one == two ? one : 0);
    return static_cast<uint8_t>(size >> shift);
}

uint8_t ProDOSHardDiskCard::slotRomRead(uint8_t low8)
{
    uint8_t value;
    peekSlotRom(low8, value);
    return value;
}

bool ProDOSHardDiskCard::peekSlotRom(uint8_t low8, uint8_t& out) const
{
    out = (low8 == 0xFC || low8 == 0xFD) ? mediumSizeByte(low8 == 0xFD ? 8 : 0) : rom[low8];
    return true;
}

bool ProDOSHardDiskCard::installSessionFirmware(const std::vector<uint8_t>& page)
{
    // The ProDOS signature and the two-drive byte, which no version changed.
    if (page.size() != rom.size()) return false;
    for (const std::size_t at : {std::size_t{0x01}, std::size_t{0x03}, std::size_t{0x05},
                                 std::size_t{0x07}, std::size_t{0xFE}})
        if (page[at] != rom[at]) return false;
    std::copy(page.begin(), page.end(), rom.begin());
    rom[0xFC] = rom[0xFD] = 0x00;      // mediumSizeByte answers these
    return true;
}

void ProDOSHardDiskCard::deviceSelectWrite(uint8_t low4, uint8_t v)
{
    // Firmware protocol:
    //   $C0D0 write = block low byte
    //   $C0D1 write = block high byte
    //   $C0D2 read  = next byte from selected 512-byte block
    //   $C0D2 write = next byte INTO selected block (write-back enabled)
    //   $C0D3 read  = bit-7 = imageLoaded, bit-6 = isWriteProtected
    //   $C0D6 write = drive select, bit 7 (ProDOS's unit byte, verbatim)
    if (low4 == 0x0 || low4 == 0x1 || low4 == 0x6) {
        blockWriteLatched_ = writePrimed_ = false;
        abortStream_ = abortFailed_ = false;   // a new transfer
    }
    if (low4 == 0x6) {
        drive_ = (v & 0x80) ? 1 : 0;
        if (hdvTraceOn())
            std::fprintf(stderr, "[HDV] DRIVE %d\n", drive_ + 1);
    } else if (low4 == 0x0) {
        selectedBlock = static_cast<uint16_t>((selectedBlock & 0xFF00u) | v);
        streamOffset = 0;
        if (hdvTraceOn())
            std::fprintf(stderr, "[HDV] SETLO blk=%u\n",
                         static_cast<unsigned>(selectedBlock));
    } else if (low4 == 0x1) {
        selectedBlock = static_cast<uint16_t>((selectedBlock & 0x00FFu) |
                                              (static_cast<uint16_t>(v) << 8));
        streamOffset = 0;
        if (hdvTraceOn())
            std::fprintf(stderr, "[HDV] SETHI blk=%u\n",
                         static_cast<unsigned>(selectedBlock));
    } else if (low4 == 0x2) {
        writeDataByte(v);
    }
}

uint8_t ProDOSHardDiskCard::deviceSelectRead(uint8_t low4)
{
    if (low4 == 0x2) return readDataByte();
    if (low4 == 0x6) return static_cast<uint8_t>(drive_ << 7);
    if (low4 == 0x3) {
        // Status byte. Preserves the original encoding for backward compat:
        //   bit-7 = 0 when image loaded, 1 when missing (legacy).
        //   bit-6 = 1 when write-protected (used by the write driver in the
        //           ROM to gate ProDOS WRITE_BLOCK and return $2B without
        //           touching the in-memory image).
        //   bit-5 = 1 when the SELECTED block is past the end of the medium.
        //
        // Bit 5 is what makes the driver able to fail an out-of-range
        // transfer at all (bug hunt 4 #5). Before it, a READ past the end
        // streamed 512 × $FF and a WRITE dropped its bytes, and BOTH returned
        // CLC "success" — so a truncated .hdv looked to ProDOS like a healthy
        // volume full of $FF. The ATA/CFFA path has always refused
        // (AtaBlockDevice::startCommand); this is the synthetic card catching
        // up. Only meaningful with media present — the ROM's error tail reads
        // "bit 5 clear" as "the bay is empty", so an empty bay must not set it.
        if (!cur().isLoaded()) return 0x80;
        uint8_t s = 0x00;
        if (abortFailed_) s |= 0x20;      // failInterruptedTransfer
        if (cur().isWriteProtected()) s |= 0x40;
        if (static_cast<size_t>(selectedBlock) >= cur().blockCount())
            s |= 0x20;
        return s;
    }
    if (low4 == 0x4 || low4 == 0x5) {
        // STATUS block count, low ($C0n4) / high ($C0n5). The ProDOS
        // STATUS driver call (cmd $00) must return the device's total
        // block count in X (low) / Y (high); the ROM STATUS routine
        // reads it from this register pair — same scheme (and same
        // BITSY-crash lesson) as SmartPortCard::blockCountByte. Counts
        // above $FFFF clamp (an exactly-65536-block 32 MiB image must
        // report $FFFF, not truncate to 0 = "empty volume").
        size_t blocks = cur().isLoaded() ? cur().blockCount() : 0u;
        if (blocks > 0xFFFFu) blocks = 0xFFFFu;
        return static_cast<uint8_t>(
            (blocks >> (low4 == 0x5 ? 8 : 0)) & 0xFF);
    }
    return 0xFF;
}

uint8_t ProDOSHardDiskCard::readDataByte()
{
    if (abortStream_) {                   // failInterruptedTransfer
        streamOffset = (streamOffset + 1) % kBlockBytes;
        if (streamOffset == 0) abortStream_ = false;
        return 0xFF;
    }
    if (!cur().isLoaded()) return 0xFF;

    if (hdvTraceOn() && streamOffset == 0) {
        const bool inRange = (selectedBlock + 1u) <= cur().blockCount();
        std::fprintf(stderr, "[HDV] READ  blk=%u%s\n",
                     static_cast<unsigned>(selectedBlock),
                     inRange ? "" : " (OUT-OF-RANGE -> $FF)");
    }

    const size_t absolute =
        static_cast<size_t>(selectedBlock) * kBlockBytes + streamOffset;
    // A block being written is read ahead of the cursor: the medium's bytes still.
    const uint8_t out = cur().readByte(absolute);
    streamOffset = (streamOffset + 1) % kBlockBytes;
    if (streamOffset == 0) commitWrittenBlock();
    return out;
}

// The block goes to the medium whole, when the cursor wraps. Each byte used to
// land as it came, so a RESET (or an eject, a quit) inside the driver's loop left
// half of the new block over half of the old one, and the autosave took it to the
// user's file (bug hunt 2026-12-30, 424 bytes of 512). The CFFA and SmartPort cards
// commit whole blocks too.
void ProDOSHardDiskCard::commitWrittenBlock()
{
    if (!writePrimed_) return;
    writePrimed_ = false;
    (void)cur().writeBlockLatched(selectedBlock, writeBuf_.data());
}

void ProDOSHardDiskCard::writeDataByte(uint8_t v)
{
    // Writes land in the in-memory image, a block at a time (commitWrittenBlock),
    // so the running session sees a fully writable volume (a real hard disk is read/write to ProDOS). Only
    // a protected medium (2MG header lock or the notch, latched per block
    // below) blocks the write. Persisting those RAM changes to the host
    // .hdv/.2mg file is a separate policy — on by default, writeBackEnabled —
    // applied by the autosave, saveDirty() and ejectDrive().
    if (abortStream_) {                   // failInterruptedTransfer: dropped
        streamOffset = (streamOffset + 1) % kBlockBytes;
        if (streamOffset == 0) abortStream_ = false;
        return;
    }
    if (!cur().isLoaded()) return;
    // Decided per block, as the ROM decides it (blockWriteLatched_): once a
    // block has begun writable, a notch flipped mid-loop no longer stops it.
    if (streamOffset == 0 || !blockWriteLatched_)
        blockWriteLatched_ = !cur().isWriteProtected();
    if (!blockWriteLatched_) return;

    if (hdvTraceOn() && streamOffset == 0) {
        const bool inRange = (selectedBlock + 1u) <= cur().blockCount();
        std::fprintf(stderr, "[HDV] WRITE blk=%u wb=%d%s\n",
                     static_cast<unsigned>(selectedBlock),
                     cur().isWriteBackEnabled() ? 1 : 0,
                     inRange ? "" : " (OUT-OF-RANGE -> dropped)");
    }

    if (!writePrimed_) {
        // Primed with the medium's bytes: a write that starts inside the block
        // (after some reads) keeps what is before it.
        writePrimed_ = true;
        if (!cur().readBlock(selectedBlock, writeBuf_.data())) writeBuf_.fill(0xFF);
    }
    writeBuf_[streamOffset] = v;
    streamOffset = (streamOffset + 1) % kBlockBytes;
    if (streamOffset == 0) { blockWriteLatched_ = false; commitWrittenBlock(); }
}

void ProDOSHardDiskCard::buildRom()
{
    rom.fill(0xEA); // NOP padding

    const uint16_t kDeviceBase = static_cast<uint16_t>(0xC080 + slot * 16);
    const uint8_t  kUnitNumber = static_cast<uint8_t>(slot << 4);
    const uint8_t  dataReg = static_cast<uint8_t>(kDeviceBase + 0x02);
    const uint8_t  statReg = static_cast<uint8_t>(kDeviceBase + 0x03);

    // ── Layout ──────────────────────────────────────────────────────────
    //   $Cn00..$Cn07  ProDOS signature + the PR#n entry
    //   $Cn0A..$Cn0C  ProDOS entry at the real cards' address: JMP $CnF2
    //   $Cn0D..$Cn1E  boot failure: continue the autostart scan?
    //   $Cn20..$Cn3D  boot
    //   $Cn3E..$Cn43  boot failure: its two exits
    //   $Cn45..$Cn57  shared error tail  ($27 / $28 / $2B)
    //   $Cn58..$Cn6D  ProDOS driver dispatch
    //   $Cn6E..$Cn96  read block
    //   $Cn9C..$CnCB  write block
    //   $CnD0..$CnE2  STATUS
    //   $CnE3..$CnF1  boot failure: SETVID/SETKBD, "ERR", JMP $E000
    //   $CnF2..$CnF9  ProDOS entry: latch the drive, JMP dispatch
    //   $CnFC..$CnFD  size in blocks (mediumSizeByte)
    //   $CnFE..$CnFF  capability + driver-entry bytes
    //
    // Every address in the page below is a LABEL. The dispatch's three
    // displacements used to be hand-computed literals, and the middle one
    // carried a comment recording that somebody had already re-counted it
    // once ("read grew 9 B"); $CnFF was the driver's offset typed a second
    // time. Both are now derived, so moving a routine cannot leave anything
    // pointing at where it used to be.
    pom2::SlotRomAsm a(rom, slot, "ProDOSHardDiskCard");

    // Entry used by PR#n / direct boot: load block 0 at $0800, then jump to
    // the universal ProDOS boot loader's real entry at $0801 with X=unit.
    // The signature bytes ProDOS scans for are $Cn01/$Cn03/$Cn05/$Cn07, and
    // $Cn01 doubles as the JMP's low byte — which is exactly why boot lives
    // at $Cn20 and not somewhere more convenient.
    //
    // $Cn07 = $3C, the Disk II's own byte, exactly as AppleWin's HDD firmware
    // does it ([D] AppleWin firmware/HDD/hddrvr.a65 @ d3c98bae, lines 83-91,
    // `start`: LDA #$20 / LDA #$00 /
    // LDA #$03 / LDA #$3C, with the note "$Cn07 should be $00 for a SmartPort
    // Interface, but changing this means that it won't autoboot on ][, ][+
    // and unenhanced IIe"). The autostart scan of those machines compares
    // FOUR bytes ($FABA: LDY #$07), the enhanced //e only three (LDY #$05)
    // ([C] read in roms/apple2.rom, apple2p.rom, apple2e_unenh.rom and
    // apple2e.rom, 2026-12-22);
    // the old $01 made an Unenhanced //e walk straight past a bootable HDV.
    // ProDOS 8 only asks $Cn07 whether the device is a SmartPort ($00); any
    // other value is a plain block device driven through $CnFF, which this
    // card is. The CFFA ships $3C for the same reason.
    a.region("entry", 0x00, 0x08)
     .jmp("boot")                 // $Cn01 = $20 falls out of the JMP operand
     .poke(0x03, 0x00)            // ProDOS signature byte
     .poke(0x05, 0x03)            // ProDOS signature byte
     .poke(0x07, 0x3C);           // autostart-bootable; non-zero: not SmartPort

    a.region("boot", kBootOff, kBootExitOff)
     .emit({ 0xA9, 0x01,       // LDA #$01        ; read command
             0x85, 0x42,       // STA $42
             0xA9, kUnitNumber,
             0x85, 0x43,       // STA $43         ; slot N, drive 1
             0xA9, 0x08,
             0x85, 0x45,       // STA $45         ; buffer high = $08
             0xA9, 0x00,
             0x85, 0x44,       // STA $44         ; buffer low = $00
             0x85, 0x46,       // STA $46         ; block low = 0
             0x85, 0x47 })     // STA $47         ; block high = 0
     .jsr("entry2")            // through the latch: drive 1, whatever was last
     .branch(0xB0, "bootFail") // BCS bootFail
     .emit({ 0xA2, kUnitNumber,       // LDX #unit       ; A = 0, from READ
             0x4C, 0x01, 0x08 });     // JMP $0801

    // ── The driver entry at $Cn0A ──────────────────────────────────────
    // [C] Apple's Liron ROM and the CFFA 2.0's both have $CnFF = $0A, and
    // software carries that address instead of reading $CnFF: Glen Bredon's
    // DOS.MASTER stores the one of the card its volume was made on, so a
    // 16 MB CompactFlash image JSRs to $C70A (AppleWin GH#61). It landed in
    // the middle of the boot failure below and printed "ERR". SmartPortCard
    // has had the same door since DIX. $CnFF keeps naming $CnF2.
    a.region("fixedEntry", kFixedEntryOff, kBootFailOff).jmp("entry2");

    // ── Boot failure ($Cn0D) ───────────────────────────────────────────
    // An empty bay (or a block 0 that will not read) used to park the CPU in
    // a JMP-to-self, so a //e with an empty HDV card in slot 7 never reached
    // the Disk II in slot 6: the autostart scan runs $C7 → $C1 and stops at
    // the first slot that signs. The real Liron firmware answers this case
    // ([C] roms/liron.rom $E90-$ED3, its $CE90 bank): SETVID, SETKBD, then
    //     LDX $00 / BNE err / LDX $01 / CPX $07F8 / BNE err / JMP $FABA
    // — $00 = 0 and $01 = $07F8 = $Cn is exactly what the scan loop at
    // $FAB4-$FAD2 ([C] roms/apple2e.rom) leaves when it JMP ($0000)s into a slot, so the card
    // hands control back to the loop, which DECs $01 and tries the next slot
    // down. [D] AppleWin's HDD firmware does it more bluntly (hddrvr.a65:181-182
    // @ d3c98bae, `BootSlot6: jmp slot6`). Anything else — PR#n, a direct boot —
    // prints an error and goes to BASIC (`JMP $E000`).
    //
    // One check the Liron does not need: the opcode at $FABA must be the
    // scan's `LDY #imm` ($A0). A Liron's code lives in its own card; this
    // page can be entered on any ROM, and on a //c (`LDA $AC`) or an
    // original Apple ][ $FABA is not the scan loop at all.
    a.region("bootFail", kBootFailOff, kBootOff)
     .emit({ 0xA6, 0x01,              // LDX $01
             0xEC, 0xF8, 0x07 })      // CPX $07F8
     .branch(0xD0, "bootMsgJ")        // BNE → not the scan
     .emit({ 0xAD, 0xBA, 0xFA,        // LDA $FABA
             0x49, 0xA0,              // EOR #$A0   ; LDY #imm = the scan
             0x05, 0x00 })            // ORA $00    ; and $00 = 0
     .branch(0xF0, "scanOn")
     .branch(0xD0, "bootMsgJ");
    a.region("bootExit", kBootExitOff, kErrNoDev)
     .label("scanOn").emit({ 0x4C, 0xBA, 0xFA })   // JMP $FABA  ; next slot down
     .label("bootMsgJ").jmp("bootMsg");

    // ── Shared error tail ($Cn45) ──────────────────────────────────────
    // Three codes, one exit. Both transfer routines branch here instead of
    // each carrying `LDA #err / SEC / RTS`, and that is not tidiness: it is
    // the bytes that let them ask anything about the bay at all. The routine
    // had ZERO slack before — the write routine ended at $CnBF with STATUS at
    // $CnC0 — so the first pre-flight had to be paid for by removing bytes.
    //
    // `errNoDev` is now a DISCRIMINATOR, not a constant: the caller has
    // already established that $C0n3 said "something is wrong" (bit 7 or
    // bit 5 set), and the second read separates the two. Bit 5 is only ever
    // set with media present, so "bit 5 clear" is unambiguously "empty bay".
    //   $27 = I/O error        — block past the end of the medium
    //   $28 = no device        — nothing in the bay
    //   $2B = write protected  — WRITE only, entered at `errWProt`
    //
    // Lives in the gap the boot routine leaves. Unlike SmartPortCard, whose
    // identical first attempt had to be undone, this ROM has no authentic
    // dump overlaid on it, so the gap really is free.
    a.region("errNoDev", kErrNoDev, kDriverOff)
     .emit({ 0xAD, statReg, 0xC0,   // LDA $C0n3
             0x29, 0x20 })          // AND #$20   ; block out of range?
     .branch(0xF0, "errNoMedia")    // BEQ → empty bay
     .emit({ 0xA9, 0x27 })          // LDA #$27  I/O error
     .branch(0xD0, "errExit")       // BNE errExit  (always: A != 0)
     .label("errNoMedia")
     .emit({ 0xA9, 0x28 })          // LDA #$28  no device connected
     .branch(0xD0, "errExit")       // BNE errExit  (always: A != 0)
     .label("errWProt")
     .emit({ 0xA9, 0x2B })          // LDA #$2B  write protected
     .label("errExit")
     .emit({ 0x38,                  // SEC
             0x60 });               // RTS

    // ── ProDOS driver dispatch ($Cn58) ─────────────────────────────────
    //   $00 status → JMP $CnD0 (returns the block count in X/Y)
    //   $01 read   → read block
    //   $02 write  → write block
    //   any other  → A=$01 (bad command), SEC, RTS
    //
    // Both transfer routines PRE-FLIGHT the bay before touching anything.
    // The block registers are latched FIRST, then one `LDA $C0n3 / AND #$A0`
    // asks both media questions at once — bit 7 "no media", bit 5 "that block
    // is not on this medium" — and the shared tail separates them. WRITE adds
    // a `BIT $C0n3 / BVS` for bit 6 "write protected" AFTER that, so media is
    // still asked about first: an empty bay is $28 "no device connected", not
    // $2B "write protected", which is what WRITE used to say because it
    // tested the WP bit and never tested media at all.
    a.region("driver", kDriverOff, kReadOff)
     .emit({ 0xA5, 0x42,       // LDA $42         ; command
             0xC9, 0x01 })     // CMP #$01
     .branch(0xF0, "read")
     .emit({ 0xC9, 0x02 })     // CMP #$02
     .branch(0xF0, "write")
     .emit({ 0xC9, 0x00 })     // CMP #$00
     .branch(0xF0, "dispStatus")
     .emit({ 0xA9, 0x01,       // LDA #$01    ; bad-command error
             0x38,             // SEC
             0x60 })           // RTS
     // The STATUS arm is a JMP rather than the routine itself because
     // STATUS lives above the transfer routines; keeping it 4 bytes (JMP +
     // pad) is what the BITSY crash in SmartPortCard::buildRom cost to
     // learn. The pad is no longer load-bearing — the branches above are
     // computed — but removing it would change the page for no reason.
     .label("dispStatus").jmp("status").emit({ 0xEA });

    a.region("read", kReadOff, kWriteOff)
     .emit({ 0xA5, 0x46,              // LDA $46     ; block low
             0x8D, static_cast<uint8_t>(kDeviceBase + 0x00), 0xC0,
             0xA5, 0x47,              // LDA $47     ; block high
             0x8D, static_cast<uint8_t>(kDeviceBase + 0x01), 0xC0 })
     .label("readCheck")
     .emit({ 0xAD, statReg, 0xC0,     // LDA $C0n3   ; after the block latch,
             0x29, 0xA0 })            // AND #$A0    ; so bit 5 is about THIS
     .branch(0xD0, "errNoDev")        // BNE → $28 (no media) or $27 (range)
     .emit({ 0xA0, 0x00 })            // LDY #$00
     .label("readPage1")
     .emit({ 0xAD, dataReg, 0xC0,     // LDA $C0n2
             0x91, 0x44,              // STA ($44),Y
             0xC8 })                  // INY
     .branch(0xD0, "readPage1")
     .emit({ 0xE6, 0x45 })            // INC $45
     .label("readPage2")
     .emit({ 0xAD, dataReg, 0xC0,     // LDA $C0n2
             0x91, 0x44,              // STA ($44),Y
             0xC8 })                  // INY
     .branch(0xD0, "readPage2")
     .emit({ 0xC6, 0x45,              // DEC $45
             // [B] ProDOS 8 TRM § 6.3.1 (of STATUS): "the driver should
             // clear the carry, place a zero in the accumulator"; § 4.8: no
             // error = "the C-flag is clear, and the Accumulator contains
             // $00" (asimov transcription, a re-typed text). READ follows the
             // same convention. READ was the one arm of this
             // ROM that did not — it fell out of the loop with A = the LAST
             // BYTE OF THE BLOCK and only cleared the carry, so a caller
             // that reads the accumulator on a successful READ_BLOCK gets a
             // byte of user data where an error code belongs (the probe
             // that found it read $2B — "write protected" — off a perfectly
             // healthy block). WRITE and STATUS in this same page already
             // load #$00, as does SmartPortCard's read arm; the region has
             // five spare bytes.
             0xA9, 0x00,              // LDA #$00
             0x18,                    // CLC
             0x60 });                 // RTS

    a.region("write", kWriteOff, kStatusOff)
     .emit({ 0xA5, 0x46,              // LDA $46
             0x8D, static_cast<uint8_t>(kDeviceBase + 0x00), 0xC0,
             0xA5, 0x47,              // LDA $47
             0x8D, static_cast<uint8_t>(kDeviceBase + 0x01), 0xC0,
             0xAD, statReg, 0xC0,     // LDA $C0n3
             0x29, 0xA0 })            // AND #$A0    ; media + range, FIRST
     .branch(0xD0, "errNoDev")        // BNE → $28 / $27
     .emit({ 0x2C, statReg, 0xC0 })   // BIT $C0n3   ; V = write protected
     .branch(0x70, "errWProt")        // BVS → $2B
     .emit({ 0xA0, 0x00 })            // LDY #$00
     .label("writePage1")
     .emit({ 0xB1, 0x44,              // LDA ($44),Y
             0x8D, dataReg, 0xC0,     // STA $C0n2
             0xC8 })                  // INY
     .branch(0xD0, "writePage1")
     .emit({ 0xE6, 0x45 })            // INC $45
     .label("writePage2")
     .emit({ 0xB1, 0x44,              // LDA ($44),Y
             0x8D, dataReg, 0xC0,     // STA $C0n2
             0xC8 })                  // INY
     .branch(0xD0, "writePage2")
     .emit({ 0xC6, 0x45,              // DEC $45
             0xA9, 0x00,              // LDA #$00
             0x18,                    // CLC
             0x60 })                  // RTS
     .label("statusWProt")            // STATUS's $2B: no room in its region
     .emit({ 0xA9, 0x2B, 0x38, 0x60 });

    // ── STATUS ($CnD0) ─────────────────────────────────────────────────
    // ProDOS STATUS (cmd $00) must return total blocks in X (low) / Y (high)
    // so a volume scanner (BITSY, ProDOS ONLINE) can size the device. The
    // count comes from $C0n4/$C0n5 (deviceSelectRead 0x4/0x5, clamped to
    // $FFFF).
    //
    // It pre-flights the bay like the transfer routines do (bug hunt 4 #14).
    // An empty bay used to answer CLC with X=Y=0 — "there IS a device here
    // and it has zero blocks" — which is a different claim from "no device",
    // and the one a ProDOS scanner records as a live unit. $28 is the answer
    // READ and WRITE already gave. Bit 6 gives $2B: [B] UniDisk 3.5
    // Technical Note #3 calls a STATUS without it a bug (ProDOS leaves files open).
    // Bit 5 is about the last block selected, so BIT (N = bit 7, V = bit 6) it is.
    a.region("status", kStatusOff, kBootMsgOff)
     .emit({ 0x2C, statReg, 0xC0 })   // BIT $C0n3   ; N = no media
     .branch(0x30, "readCheck")       // BMI: READ's own check answers $28
     .emit({ 0xAE, static_cast<uint8_t>(kDeviceBase + 0x04), 0xC0,   // LDX $C0n4
             0xAC, static_cast<uint8_t>(kDeviceBase + 0x05), 0xC0 }) // LDY $C0n5
     .branch(0x70, "statusWProt")     // BVS: V still BIT's bit 6
     .emit({ 0xA9, 0x00,        // LDA #$00
             0x18,              // CLC
             0x60 });           // RTS

    // Boot failure, not entered from the scan: put the I/O hooks back first
    // (after PR#n, CSW points at THIS page and COUT would reboot it), then
    // the Monitor's CROUT + PRERR ("ERR" + bell) and Applesoft's cold start,
    // like the Liron's message path ends in `JMP $E000`. All four are fixed
    // Monitor/BASIC entry points on every Apple II ROM.
    a.region("bootMsg", kBootMsgOff, kEntryOff)
     .emit({ 0x20, 0x93, 0xFE,        // JSR $FE93  SETVID
             0x20, 0x89, 0xFE,        // JSR $FE89  SETKBD
             0x20, 0x8E, 0xFD,        // JSR $FD8E  CROUT
             0x20, 0x2D, 0xFF,        // JSR $FF2D  PRERR
             0x4C, 0x00, 0xE0 });     // JMP $E000  BASIC

    // ── ProDOS entry ($CnF2) ───────────────────────────────────────────
    // ProDOS passes the unit in $43: bits 6-4 the slot, bit 7 the DRIVE. The
    // card has two (2026-09-11), so the drive bit has to reach it before
    // anything else does — and STATUS, READ and WRITE all start by asking
    // $C0n3 about the bay, which is now "the bay of the drive latched here".
    // Written verbatim: the card looks at bit 7 only.
    a.region("entry2", kEntryOff, kEntryOff + 8)
     .emit({ 0xA5, 0x43,                                   // LDA $43
             0x8D, static_cast<uint8_t>(kDeviceBase + 0x06), 0xC0 }) // STA $C0n6
     .jmp("driver");

    // $CnFE = the ProDOS device-characteristics byte. [B] ProDOS 8 TRM
    // § 6.3.1: bit 0 = status, bit 1 = read, bit 2 = WRITE, bit 3 = format,
    // bit 6 = interruptible, bit 7 = removable; bits 5-4 "Number of volumes
    // on the device (0-3)". [B] ProDOS 8 TN #21 reads the same two bits as
    // the number of volumes MINUS ONE (and TN #20 supersedes § 6.3.1); the
    // measurement below agrees with TN #21: $07 lists D1 only, $17 lists D1
    // and D2. (TRM read in the asimov transcription; TN #21 in
    // docs/Apple 2 Tech Notes 1993 03.pdf, p. 657.) It said $03
    // — "status + read", i.e. a READ-ONLY device — while the ROM has carried
    // a working WRITE_BLOCK all along and ProDOS's own SAVE goes through it.
    // $07 adds the write bit. Same fix, same reason, as SmartPortCard's
    // $13 → $17 (SmartPortCard.cpp).
    //
    // Bit 4 since 2026-09-11: TWO volumes (one more than one), drive 1 and
    // drive 2 — $17, the
    // byte SmartPortCard already carries. ProDOS installs S<n>,D2 from it, so
    // drive 2 is in DEVLST from boot (empty until mounted, like a Disk II's
    // second drive), and a disk mounted there later needs no reboot.
    //
    // $CnFC-$CnFD: the size in blocks, answered by mediumSizeByte.
    a.region("size", 0xFC, 0xFE).poke(0xFC, 0x00).poke(0xFD, 0x00);
    a.region("tail", 0xFE, pom2::kSlotRomBytes)
     .emit({ 0x17 })      // status + read + write; bits 5-4 = 1 → two units
     .byteOf("entry2");   // ProDOS driver entry offset: the drive latch

    romLayoutError_ = !a.finish();
}

// ── Snapshot / rewind ─────────────────────────────────────────────────────

namespace {
constexpr uint8_t kHdvSnapMagicV1[4] = { 'H', 'D', 'V', '1' };
constexpr uint8_t kHdvSnapMagic[4]   = { 'H', 'D', 'V', '2' };   // + drive
// + the block being written, only in the middle of one.
constexpr uint8_t kHdvSnapMagicV3[4] = { 'H', 'D', 'V', '3' };
}

void ProDOSHardDiskCard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    const uint8_t* magic = writePrimed_ ? kHdvSnapMagicV3 : kHdvSnapMagic;
    out.insert(out.end(), magic, magic + 4);
    out.push_back(static_cast<uint8_t>(selectedBlock));
    out.push_back(static_cast<uint8_t>(selectedBlock >> 8));
    // streamOffset ∈ [0, 512]; two bytes are plenty.
    out.push_back(static_cast<uint8_t>(streamOffset));
    out.push_back(static_cast<uint8_t>(streamOffset >> 8));
    // v2: the latched drive. A rewind into a drive-2 transfer that came back
    // on drive 1 would stream the rest of the block out of the other volume.
    out.push_back(static_cast<uint8_t>(drive_));
    if (writePrimed_) out.insert(out.end(), writeBuf_.begin(), writeBuf_.end());
}

void ProDOSHardDiskCard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    if (data == nullptr || len < 8) return;
    const bool v3 = std::memcmp(data, kHdvSnapMagicV3, 4) == 0;
    const bool v2 = v3 || std::memcmp(data, kHdvSnapMagic, 4) == 0;
    if (!v2 && std::memcmp(data, kHdvSnapMagicV1, 4) != 0)
        return;   // foreign blob — a different card sat here
    if (v2 && len < (v3 ? kSnapshotMaxBytes : 9)) return;
    selectedBlock = static_cast<uint16_t>(data[4] | (data[5] << 8));
    streamOffset  = static_cast<size_t>(data[6] | (data[7] << 8));
    // An HDV1 blob predates drive 2: everything it recorded was drive 1.
    drive_ = (v2 && data[8] != 0) ? 1 : 0;
    // >=: a restored 512 would address the FIRST byte of the next block
    // before the modulo wrap, handing the guest one wrong byte (and
    // corrupting one byte of the wrong block on the write path).
    if (streamOffset >= 512) streamOffset = 0;   // untrusted input
    // An interrupted transfer belongs to the timeline left behind.
    abortStream_ = abortFailed_ = false;
    // An HDV3 record is a block already promised: the notch is not asked again
    // (dropping it here made the record differ, and the session was refused).
    // Otherwise a block restored mid-stream is decided again.
    writePrimed_ = v3 && streamOffset != 0 && cur().isLoaded();
    blockWriteLatched_ = writePrimed_ || (streamOffset != 0 && cur().isLoaded() &&
                                          !cur().isWriteProtected());
    if (writePrimed_) std::copy_n(data + 9, kBlockBytes, writeBuf_.begin());
}
