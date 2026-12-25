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

// AtaBlockDevice — minimal ATA/IDE taskfile device over a flat 512-byte block
// backing. The subset the Apple II IDE-class slot cards actually drive: IDENTIFY
// DEVICE, READ SECTOR(S), WRITE SECTOR(S), LBA28. Reusable across CFFA / Vulcan
// / Zip / Focus (TODO.md § Cartes de stockage MAME-fidèles, P1).
//
// Register interface is isomorphic to MAME's ata_interface_device cs0 access ([D]
// ataintf.h:132-134 @ mame0289): cs0_r/cs0_w take the taskfile register index 0..7 and the
// data register (0) defaults to 16-bit. The 8-bit↔16-bit data latch split lives in the
// owning slot card (CffaCard), as [D] MAME a2cffa.cpp:189-270 @ mame0289 does it.
//
//   reg 0  Data            (16-bit or CF 8-bit, DRQ-gated PIO)
//   reg 1  Error (R) / Features (W)
//   reg 2  Sector count    (0 ⇒ 256)
//   reg 3  LBA  0..7
//   reg 4  LBA  8..15
//   reg 5  LBA 16..23
//   reg 6  Drive/Head: bits0-3 LBA24..27, bit4 drive, bit6 LBA, bits5,7 obsolete
//   reg 7  Status (R) / Command (W)
//
// CHS addressing for I/O follows [D] MAME `ata_mass_storage_device_base::
// lba_address()` (atastorage.cpp:44-53 @ mame0289): devHead bit 6 picks LBA28, else the
// cyl/head/sector registers translate through the latched geometry (default
// 16 heads × 63 sectors = the IDENTIFY page; INITIALIZE DEVICE PARAMETERS $91
// re-latches it). NOT modelled: DMA, interrupts, security/SMART, power
// management (those opcodes end with ABRT, see kCmdNop). CHD backing
// is P1-phase-2.

#ifndef POM2_ATA_BLOCK_DEVICE_H
#define POM2_ATA_BLOCK_DEVICE_H

#include "Block512Backing.h"

#include <array>
#include <cstdint>

namespace pom2 {

class AtaBlockDevice
{
public:
    // ATA status register bits.
    static constexpr uint8_t kStBSY  = 0x80; // busy
    static constexpr uint8_t kStDRDY = 0x40; // device ready
    static constexpr uint8_t kStDF   = 0x20; // device fault
    static constexpr uint8_t kStDSC  = 0x10; // seek complete
    static constexpr uint8_t kStDRQ  = 0x08; // data request
    static constexpr uint8_t kStERR  = 0x01; // error

    // ATA Error-register bit: aborted command (used for a write to a
    // write-protected device). [B] ATA-1 X3T9.2 791D rev 4c § 7.2.9 (text
    // layer): "the requested command has been aborted due to a drive status
    // error … or because the command code is invalid".
    static constexpr uint8_t kErrABRT = 0x04;
    // ATA Error-register bit: ID NOT FOUND — the addressed sector is not on
    // this device. [B] ATA-1 791D rev 4c § 7.2.9 and ATA-2 X3T10/948D rev 4c
    // § 6.2.8 (text layers): "IDNF (ID Not Found) indicates the requested
    // sector's ID field could not be found". That is what an out-of-range LBA is, on READ as much as on
    // WRITE; READ used to answer a zero-filled sector with a clean status.
    static constexpr uint8_t kErrIDNF = 0x10;

    // ATA commands we honour; EVERY other opcode ends with ABRT, and so does
    // every SET FEATURES subcommand not accepted in startCommand.
    // [B] ATA-2 X3T10/948D rev 4c § 7.20 (NOP: "as it does to an
    // unrecognized command", ABRT + ERR), § 6.2.8 ("ABRT … the command code
    // is invalid"), § 7.29 ("if any input value is not supported or is
    // invalid, the device posts an Aborted Command error") — text layer.
    // [C] The CFFA 2.0 firmware issues three commands only, IDENTIFY $EC,
    // READ SECTORS $20 and WRITE SECTORS $30: roms/cffa20ee02.bin and
    // cffa20eec02.bin each hold ONE write to the command register (STA
    // $C08F,X at file offsets $D1E / $CF4, a routine that takes the opcode
    // in A), reached by LDA #$EC and by LDA #$20 / LDA #$30 (BCC on the
    // write flag) — da65 disassembly of $C800-$CFFF, 2026-12-22. No SET
    // FEATURES, no $91, no $C6. [B] The same three are the only ATA codes
    // the firmware source defines (CFFA manual 2.11, firmware listing, PDF
    // p. 45, text layer: ATACRead = $20, ATACWrite = $30, ATAIdentify =
    // $EC). Kept beyond those three: ATA-2 Table 10's
    // MANDATORY commands (READ/WRITE without retries $21/$31, READ VERIFY
    // $40/$41, SEEK $7x, $90, $91, $EC) and the optional ones a CompactFlash
    // card lists ([B] SanDisk CompactFlash OEM Product Manual rev 12.0
    // Table 5-1) that an image can answer exactly: RECALIBRATE $1x, WRITE
    // VERIFY $3C, READ/WRITE MULTIPLE + SET MULTIPLE MODE, SET FEATURES.
    // ABRT on purpose: the power-management set ($94-$99, $E0-$E6 — [B]
    // ATA-2 § 7.9 allows ABRT "if the device does not support the Power
    // Management command set"), READ/WRITE BUFFER, LONG and DMA (the CFFA
    // wires no DMA), the CFA extensions ($03 $38 $87 $C0 $CD $F5) and FLUSH
    // CACHE $E7 (not in ATA-2 rev 4c nor in the SanDisk table; [D] MAME
    // atahle.cpp:207 @ mame0289 accepts it).
    static constexpr uint8_t kCmdNop        = 0x00;
    static constexpr uint8_t kCmdRecalibrate = 0x10;  // $10-$1F
    static constexpr uint8_t kCmdRead       = 0x20;
    static constexpr uint8_t kCmdReadNoRetry = 0x21;
    static constexpr uint8_t kCmdReadMulti  = 0xC4;
    static constexpr uint8_t kCmdWrite      = 0x30;
    static constexpr uint8_t kCmdWriteNoRetry = 0x31;
    static constexpr uint8_t kCmdWriteVerify = 0x3C;
    static constexpr uint8_t kCmdVerify     = 0x40;
    static constexpr uint8_t kCmdVerifyNoRetry = 0x41;
    static constexpr uint8_t kCmdSeek       = 0x70;   // $70-$7F
    static constexpr uint8_t kCmdWriteMulti = 0xC5;
    static constexpr uint8_t kCmdSetMulti   = 0xC6;
    static constexpr uint8_t kCmdFeatures   = 0xEF;
    static constexpr uint8_t kCmdIdentify   = 0xEC;
    static constexpr uint8_t kCmdDiagnostic = 0x90;   // EXECUTE DEVICE DIAGNOSTIC
    // INITIALIZE DEVICE PARAMETERS — latches the CHS translation geometry
    // ([D] MAME `IDE_COMMAND_SET_CONFIG`, atahle.h:143 / atastorage.cpp:267-269 @ mame0289).
    static constexpr uint8_t kCmdInitParams = 0x91;

    /// The backing this device serves. CffaCard mounts images through it.
    Block512Backing&       backing()       { return backing_; }
    const Block512Backing& backing() const { return backing_; }

    /// Power-on or RESET- (wired to Apple RESET on CFFA) drops any in-flight PIO and leaves the taskfile as ATA-2
    /// § 8.1.1 / § 8.2.1 say (Error 01h, SC 01h, SN 01h, cylinder 0,
    /// D/H 00h) with the default 16 × 63 geometry. Sources at the definition.
    void reset();

    /// Is THIS device the one the host last addressed? Register 6 bit 4 (DRV
    /// / IDE_DEVICE_HEAD_DRV) picks master (0) or slave (1) on the shared
    /// cable, and POM2 fits exactly one device — the master ([B] ATA-2 rev 4c
    /// § 8.7 says what then answers for the slave: see cs0_r). MAME
    /// `ata_hle_device_base::device_selected()` ([D] machine/atahle.h:79 @
    /// mame0289) compares that bit against the device's own cable position
    /// and `command_r` reads status 0 when they differ; POM2 read the bit nowhere, so the CFFA firmware's
    /// slave scan ([C] roms/cffa20ee02.bin file offsets $CC7-$CCE: LDA $05F8,Y
    /// / EOR #$10 / STA $C08E,X — the scan MAME enables by patching
    /// m_rom[0x800/0x801] to 13, [D] a2cffa.cpp:160-164 @ mame0289) found a SECOND copy of the same
    /// medium, and a write addressed to it landed on the master's image.
    bool selected() const { return (devHead_ & 0x10) == 0; }

    /// cs0 (command block) register access. reg 0 is the 16-bit data port; the
    /// other registers carry an 8-bit value in the low byte.
    uint16_t cs0_r(uint8_t reg);
    void     cs0_w(uint8_t reg, uint16_t val);

    /// cs1 (control block) register access — only the alternate status (read)
    /// and device control (write) at offset 6 are meaningful here.
    uint16_t cs1_r(uint8_t reg);
    void     cs1_w(uint8_t reg, uint16_t val);

    /// Snapshot of the guest-visible chip state (taskfile + in-flight PIO
    /// phase + sector word buffer + CHS geometry). Backing media is
    /// host-side and NOT serialized — same policy as every other card.
    /// Raw layout, no magic: the owning card wraps it.
    /// A PIO READ or WRITE is in flight (DRQ phase).
    bool transferInFlight() const { return phase_ != Phase::Idle; }
    /// The medium under an in-flight command was swapped
    /// (pom2::mountSessionDrive): the command ends ABORTED — ERR with ABRT,
    /// no DRQ, the data port reading $FFFF, nothing more written. [F] What a
    /// CompactFlash card pulled mid-command answers is not measured (it
    /// loses power); ABRT is the error a driver already handles. Settled by:
    /// a CFFA with a card pulled during a read loop.
    void failForMediaChange()
    {
        phase_       = Phase::Idle;
        sectorsLeft_ = 0;
        pioIdx_     = 0;
        error_       = kErrABRT;
        status_      = kStDRDY | kStDSC | kStERR;
    }
    bool sessionAdvancesTaskFile() const { return advanceRegs_; }
    void setSessionAdvancesTaskFile(bool advance) { advanceRegs_ = advance; }
    void appendSnapshotState(std::vector<uint8_t>& out) const;
    /// Restores a blob appendSnapshotState produced. Returns bytes
    /// consumed, or 0 on malformed input (device left untouched).
    size_t loadSnapshotState(const uint8_t* data, size_t len);
    /// Fixed serialized size (see the .cpp): 9 regs + phase + lba(4) +
    /// sectorsLeft(2) + pioIdx(2) + wordBuf(512) + CHS(2).
    static constexpr size_t kSnapshotBytes = 9 + 1 + 4 + 2 + 2 + 512 + 2;

private:
    enum class Phase { Idle, PioIn, PioOut };

    void resetTaskFile(bool soft);
    void startCommand(uint8_t cmd);
    void loadSectorToBuffer();   // backing block at lba_ → wordBuf_
    bool flushBufferToSector();  // wordBuf_ → backing block at lba_
    void fillIdentify();
    uint32_t currentLba() const;
    /// MAME `ata_mass_storage_device_base::next_sector()` and its callers:
    /// after every sector of a READ/WRITE except the last one the address
    /// registers step to the next sector (LBA28 with its carry into
    /// the device/head nibble, or CHS through the latched geometry) and the
    /// sector count counts down, so a driver that reads them back after a multi-sector transfer sees the last sector and 0.
    void nextSector();
    /// ID NOT FOUND at the sector the taskfile names; the transfer ends there.
    void failPastEnd();

    Block512Backing backing_;

    // Taskfile registers (8-bit each except data).
    uint8_t error_       = 0x00;
    uint8_t features_    = 0x00;
    uint8_t sectorCount_ = 0x00;
    uint8_t lba0_        = 0x00;
    uint8_t lba1_        = 0x00;
    uint8_t lba2_        = 0x00;
    uint8_t devHead_     = 0xA0; // bits 5,7 obsolete-1, LBA bit clear initially
    uint8_t status_      = kStDRDY | kStDSC;
    uint8_t control_     = 0x00;

    bool byteMode_ = false;
    bool multiple_ = false;
    bool keepOnSoftReset_ = false;
    Phase    phase_       = Phase::Idle;
    uint32_t lba_         = 0;   // LBA latched at command start
    uint16_t sectorsLeft_ = 0;   // sectors remaining in the current transfer
    bool     advanceRegs_ = false; // READ/WRITE step the taskfile; IDENTIFY does not
    size_t   pioIdx_     = 0;   // data transfers completed (bytes or words)
    std::array<uint16_t, 256> wordBuf_{}; // one 512-byte sector as 256 LE words

    // CHS translation geometry, used when devHead_ bit 6 (LBA select) is
    // CLEAR — [D] MAME `ata_mass_storage_device_base::lba_address()`
    // (atastorage.cpp:44-53 @ mame0289) falls back to standard CHS with
    // m_num_heads/m_num_sectors. Defaults match the IDENTIFY geometry
    // (16 heads × 63 sectors); INITIALIZE DEVICE PARAMETERS ($91)
    // re-latches them like MAME's set_geometry (atastorage.cpp:267-269 @ mame0289).
    uint8_t numSectors_ = 63;
    uint8_t numHeads_   = 16;
};

} // namespace pom2

#endif // POM2_ATA_BLOCK_DEVICE_H
