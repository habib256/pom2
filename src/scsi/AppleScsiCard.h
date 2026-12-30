// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "Block512Backing.h"
#include "ProDOSHardDiskCard.h"
#include "IScsiTarget.h"
#include "Ncr5380.h"
#include "ScsiBus.h"

namespace pom2::scsi {

// [D] MAME mame0288 a2scsi.cpp, Casso c57c591 AppleScsiCard.h:
// Apple II SCSI Card Rev C, single initiator (ID 7).
// [B] Apple II SCSI Card Technical Reference Manual (Apple/APDA A2G0029,
// 1988) Table 2-1 p. 8 (page image): $C0n0-$C0n7 the 5380, $C0n8 PDMA/DACK,
// $C0n9 (R) SCSI device ID, $C0nA (W) bank select, $C0nB (W) reset 5380,
// $C0nD (W) PDMA mode enable, $C0nE (R) DRQ in D7, $C0nC and $C0nF not used.
// Fig. 2-4 p. 6 (OCR): RAM bank in bits 6-4 of $C0nA, ROM bank in 3-0.
class AppleScsiCard : public SlotPeripheral, public MountableMediaCard {
public:
    ~AppleScsiCard() override;
    void rescueUnsavedMedia() override;
    static constexpr const char* kRomPath = "roms/341-0437-a.bin";
    explicit AppleScsiCard(const std::array<uint8_t, 16384>& firmware);
    std::string_view name() const override { return "Apple II SCSI Card (Rev C)"; }
    Block512Backing& disk(unsigned index) { return targets_.at(index).disk; }
    int  bayCount() const override { return 2; }
    pom2::MediaBayInfo bayInfo(int bay) const override;
    bool mountBay(int bay, const std::string& path, std::string& err) override
    { return disks_.mountBay(bay, path, err); }
    bool adoptBay(int bay, pom2::Block512Backing::PreparedImage&& p, std::string& err) override
    { return disks_.adoptBay(bay, std::move(p), err); }
    bool ejectBay(int bay) override { return disks_.ejectBay(bay); }
    bool flushBay(int bay, std::string& err) override { return disks_.flushBay(bay, err); }
    bool prepareEjectBay(int bay, pom2::Block512Backing::PendingWriteBack& out, std::string& err) override
    { return disks_.prepareEjectBay(bay, out, err); }
    void restoreBayDirty(int bay, const std::vector<uint32_t>& idx) override { disks_.restoreBayDirty(bay, idx); }
    void setBayWriteBack(int bay, bool on) override { disks_.setBayWriteBack(bay, on); }
    void setBayHostWriteProtected(int bay, bool on) override { disks_.setBayHostWriteProtected(bay, on); }
    std::vector<pom2::Block512Backing*> blockBackings() override { return disks_.blockBackings(); }
    const auto& firmware() const { return rom_; }
    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    bool restoreRuntime(const uint8_t* bytes, size_t length);
    void loadSnapshotState(const uint8_t* bytes, size_t length) override
    { (void)restoreRuntime(bytes, length); }
    uint8_t deviceSelectRead(uint8_t reg) override;
    void deviceSelectWrite(uint8_t reg, uint8_t value) override;
    uint8_t slotRomRead(uint8_t offset) override { return slotByte(offset); }
    bool peekSlotRom(uint8_t offset, uint8_t& out) const override
    { out = slotByte(offset); return true; }
    uint8_t expansionRomRead(uint16_t offset) override;
    /// The same byte, no side effect (expansionRomRead has none): the
    /// debugger's view of the $C800 window. Without it the listing showed
    /// the empty mirror, $00 — BRKs — and Break on BRK stopped on every
    /// instruction the card's firmware ran there (bug hunt 2026-12-16).
    bool peekExpansionRom(uint16_t offset, uint8_t& out) const override
    {
        out = offset < 1024 ? ram_[((bank_ >> 4) & 7) * 1024 + offset]
                            : rom_[(bank_ & 15) * 1024 + (offset & 1023)];
        return true;
    }
    void expansionRomWrite(uint16_t offset, uint8_t value) override;
    bool takesC800() const override { return true; }
    void onReset() override;
    void onPowerCycle() override;

private:
    // IOSEL gates the three low bank bits, but ROM A13 still follows BANK_SEL
    // bit 3. [B] Jerzy Sobola's schematic of the card (2005-02-26, a trace of
    // a real card, not an Apple document; image read): EA13 (27128) is
    // 74LS273 U3E Q5, latched from D3 and wired to the ROM with no gate.
    // [C] The ROM agrees: banks 0 and 8 hold the same code but for their last
    // four bytes (gorlik/a2scsi-rom README, a disassembly of 341-0437-A).
    uint8_t slotByte(uint8_t offset) const { return rom_[((bank_ & 8) << 10) | offset]; }
    struct DiskTarget : IScsiTarget {
        DiskTarget(int targetId, Block512Backing& backing) : disk(backing), id(targetId) {}
        Block512Backing& disk;
        const int id;
        uint8_t sense = 0, asc = 0;
        /// The first invalid block of an ASC $21, for REQUEST SENSE. Not in a
        /// session: after one the sense data only lacks its Valid bit.
        uint32_t invalidBlock = 0;
        bool     invalidBlockKnown = false;
        /// A pending UNIT ATTENTION, as its additional sense code: kPowerOnReset
        /// or kMediumChanged; 0 = none. A target is powered on with it.
        static constexpr uint8_t kPowerOnReset = 0x29, kMediumChanged = 0x28;
        uint8_t attention = kPowerOnReset;
        uint64_t seenMedia = 0;    ///< the mount at the last command, 0 = empty drive
        /// `attention`, plus a disk put in since the last command. An empty bay
        /// is off the bus (IsSelectable), so the disk that follows is the news.
        uint8_t pendingAttention() const
        {
            const uint64_t now = disk.mountId();
            return !attention && now && now != seenMedia ? kMediumChanged : attention;
        }
        /// The mount a START/STOP UNIT stopped, 0 = none: another disk spins.
        uint64_t stoppedMedia = 0;
        bool stopped() const { return stoppedMedia && stoppedMedia == disk.mountId(); }
        uint32_t writeBlock = 0, writeCount = 0;
        uint64_t writeMedia = 0;
        int GetScsiId() const override { return id; }
        bool IsSelectable() const override { return disk.isLoaded(); }
        void ResetTarget() override;
        void AbortCommand(int lun) override;
        void BeginCommand(const std::vector<uint8_t>& cdb, int lun, uint64_t,
                          ScsiCommandResult& result) override;
        ScsiStatus FinishDataOut(const std::vector<uint8_t>& cdb, const std::vector<uint8_t>& bytes,
                                 uint64_t, uint64_t&) override;
        /// The additional sense code that refuses a parameter list, 0 = accepted.
        uint8_t checkModeList(const std::vector<uint8_t>& list) const;
    };
    std::array<uint8_t, 16384> rom_;
    std::array<uint8_t, 8192> ram_{};
    uint8_t bank_ = 0;
    // The rack and the NCR targets share each backing, including its mount generation.
    ProDOSHardDiskCard disks_;
    std::array<DiskTarget, 2> targets_ = {DiskTarget(6, disks_.backing(0)),
                                          DiskTarget(5, disks_.backing(1))};
    ScsiBus bus_;
    Ncr5380 controller_{bus_};
};

} // namespace pom2::scsi
