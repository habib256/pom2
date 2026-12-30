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

// CffaCard — MAME-faithful CFFA 2.0 (CompactFlash / IDE) slot card: the real
// 4 KB dumped firmware (cffa20ee02.bin / cffa20eec02.bin) executed over an
// emulated ATA bus chip (AtaBlockDevice), image stored as raw LBA behind it.
// Contrast with the synthetic ProDOSHardDiskCard (AppleWin lineage). See
// DEV.md § CffaCard and TODO.md § Cartes de stockage MAME-fidèles (P1).
//
// Ported from MAME src/devices/bus/a2bus/a2cffa.cpp; the line ranges cited
// in CffaCard.cpp are those at tag mame0289 ([D], checked 2026-12-22).
//
//   $C0nX device-select  → read_c0nx / write_c0nx  : 8↔16-bit data latch + ATA
//   $CnXX slot ROM       → read_cnxx               : eeprom[off + slot*0x100]
//   $C800 expansion ROM  → read_c800 / write_c800  : eeprom[off + 0x800], WP-gated

#ifndef POM2_CFFA_CARD_H
#define POM2_CFFA_CARD_H

#include "AtaBlockDevice.h"
#include "ProDOSBlockCard.h"
#include "SlotPeripheral.h"

#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <string_view>
#include <vector>

namespace pom2 {

class CffaCard : public SlotPeripheral, public ProDOSBlockCard
{
public:
    static constexpr int    kDefaultSlot = 7; // conventional IDE/hard-disk slot
    static constexpr size_t kRomBytes    = 0x1000; // 4 KB EEPROM (MAME ROM_REGION)

    explicit CffaCard(int slot = kDefaultSlot) : slot_(slot) {}
    /// As ~ProDOSHardDiskCard: what the host's last flush could not save
    /// goes to a rescue copy (MediaRescue.h).
    ~CffaCard() override { CffaCard::rescueUnsavedMedia(); }
    void rescueUnsavedMedia() override { (void)ata_.backing().rescueUnsaved("CFFA"); }

    int getSlot() const override { return slot_; }

    /// Load the 4 KB CFFA firmware EEPROM dump. Must be exactly 4096 bytes.
    bool loadRom(const std::string& path);

    /// The settings the firmware's S)AVE menu writes: EEPROM $800-$81F, the only
    /// bytes a program can change ([B] CFFA Manual 2.11, Table 7 p. 34, Listing 1).
    /// The dump under roms/ is never written; the owner keeps them in the settings,
    /// one area per firmware build. 64 hex digits; empty while they are the dump's.
    std::string configArea() const;
    /// False, nothing changed: malformed, or of another version than the dump's.
    bool setConfigArea(const std::string& hex);
    /// "cffa_slotN_eeprom_6502" or "..._65c02"; empty with no firmware loaded.
    std::string configAreaKey() const;
    void appendSessionIdentity(std::vector<uint8_t>& out) const;
    bool installSessionIdentity(const std::vector<uint8_t>& bytes);
    bool appendSessionState(std::vector<uint8_t>& out, std::string& error) const;
    bool prepareSessionState(const std::vector<uint8_t>& bytes, CffaCard& prepared, std::string& error) const;
    void applySessionState(CffaCard& prepared);
    bool isRomLoaded() const { return romLoaded_; }

    /// Image management — forwarded to the ATA device's block backing so the
    /// HDV Library can mount .hdv/.2mg into the CFFA exactly like the HDV card.
    bool loadImage(const std::string& path) override;
    /// A swap under a restored machine mid-command (MountableMediaCard):
    /// the ATA command in flight ends aborted, not continued on the new card.
    int  transferInFlight(int bay) const override { return bay == 0 && ata_.transferInFlight() ? 1 : 0; }
    void failInterruptedTransfer(int bay, int offset) override
    { if (bay == 0 && offset > 0) ata_.failForMediaChange(); }
    /// Two-phase mount, phase 2. Out-of-line and NOT a bare forward to the
    /// backing store: this is the PRIMARY mount path (pom2::mountBlockCard),
    /// so it owes the `ata_.reset()` `loadImage` does. Without it the ATA
    /// taskfile could stay in Phase::PioOut with the OLD lba_/sectorsLeft_,
    /// and the tail of the guest's interrupted write flushed into the image
    /// that had just been mounted.
    bool adoptImage(pom2::Block512Backing::PreparedImage&& p) override;
    bool loadImageFromBytes(std::vector<uint8_t> bytes, const std::string& label,
                            const std::string& hostFolder = std::string{}) override;
    bool ejectImage() override;
    bool detachImage(pom2::Block512Backing::PendingWriteBack& out) override
    {
        pom2::Block512Backing& b = ata_.backing();
        if (!(b.isLoaded() && b.hasUnsavedChanges() &&
              b.isWriteBackEnabled() && !b.isMediumLocked()))
            return true;
        out = b.takeDetachWriteBack(std::move(out.dirtyBytes));   // phase 0's buffer
        return true;
    }
    void restoreDirtyBlocks(const std::vector<uint32_t>& indices) override
    { ata_.backing().restoreDirty(indices); }
    bool saveDirty() override;

    std::vector<pom2::Block512Backing*> blockBackings() override { return {&ata_.backing()}; }
    const pom2::Block512Backing* blockBacking() const override { return &ata_.backing(); }
    pom2::Block512Backing* blockBacking() override { return &ata_.backing(); }
    bool isImageLoaded()      const override { return ata_.backing().isLoaded(); }
    const std::string& getImagePath() const override { return ata_.backing().path(); }
    const std::string& getLastError() const override { return lastError_; }
    size_t getBlockCount()    const override { return ata_.backing().blockCount(); }
    bool isWriteProtected()   const override { return ata_.backing().isWriteProtected(); }
    bool isWriteBackEnabled() const override { return ata_.backing().isWriteBackEnabled(); }
    void setHostWriteProtected(bool on) override { ata_.backing().setHostWriteProtected(on); }
    void setWriteBackEnabled(bool on) override { ata_.backing().setWriteBackEnabled(on); }
    bool canWriteBack()       const override { return ata_.backing().canWriteBack(); }
    bool hasUnsavedChanges()  const override { return ata_.backing().hasUnsavedChanges(); }
    bool isBusy() const override { return ata_.backing().isBusy(); }
    void tickActivityDecay() override { ata_.backing().tickActivityDecay(); }

    std::string_view name() const override { return "CFFA 2.0"; }
    uint8_t deviceSelectRead (uint8_t low4) override;       // read_c0nx
    void    deviceSelectWrite(uint8_t low4, uint8_t v) override; // write_c0nx
    uint8_t slotRomRead (uint8_t low8) override;            // read_cnxx
    bool    peekSlotRom(uint8_t low8, uint8_t& out) const override   // no side effect
    { out = rom_[static_cast<size_t>(low8) + static_cast<size_t>(slot_) * 0x100]; return true; }
    uint8_t expansionRomRead (uint16_t offset) override;    // read_c800
    bool    peekExpansionRom(uint16_t offset, uint8_t& out) const override   // no side effect
    { const size_t idx = 0x800 + static_cast<size_t>(offset);
      out = idx < rom_.size() ? rom_[idx] : 0xFF; return true; }
    bool    takesC800() const override { return true; }     // MAME a2bus.h:136 @ mame0289 take_c800
    bool    firmwareDependsOnCpu() const override { return true; }   // the 6502 / 65C02 build
    /// The EEPROM is deselected by $CFFF **and by $CFEF**, and RESET does
    /// not re-enable or disable it.
    /// [B] CFFA v2.0 Reference Manual (R&D Automation, May 2006), CPLD
    ///     source: "Decode address range $CFFF and $CFEF for deselecting the
    ///     onboard EPROM" — the term ANDs A0-A3 and A5-A10 with /IO_STRB,
    ///     A4 is absent; and the text: "Address line A4 is not connected to
    ///     the CPLD (U6) so a single address $CFFF could not be uniquely
    ///     decoded." The equation is the hardware; a sentence elsewhere in
    ///     the same manual ("any access of $CF00 to $CFFF") is looser than it.
    ///     The flip-flops are declared with CLRN = PRN = VCC: no RESET.
    /// [C] The firmware agrees: $CFEF is a lone $FF between a table and the
    ///     routine at $CFF0-$CFFE — the one byte it steps around.
    /// [D] MAME @ mame0289: the $CFFF release is the machine's (apple2e.cpp),
    ///     common to every card; a2cffa.cpp adds no $CFEF.
    /// [B] Read again 2026-12-22 in CFFA Manual 2.11: the CPLD equation on
    ///     p. 30 (Listing 1) and the A4 sentence on p. 37 (page images).
    bool    releasesC800At(uint16_t offset) const override
    { return offset == 0x7FF || offset == 0x7EF; }
    /// The EEPROM does not answer the access that deselects it: the bus floats.
    /// [B] Manual 2.11 Listing 1 p. 30: "/EEAddr = (/C800_FF # /IO_STRB #
    ///     !/CFFF) ..."; p. 37: "EEPROM never enabled for these two locations".
    uint8_t releasingRead(uint16_t) override { return openBus(); }
    void    expansionRomWrite(uint16_t offset, uint8_t v) override; // write_c800

    /// Snapshot/rewind: 'CFA1'-tagged blob wrapping the ATA chip state
    /// (taskfile + in-flight PIO) and the card latches. Media stays
    /// host-side; a rewind mid-transfer used to desync the 512-byte
    /// stream against the restored firmware cursor.
    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    void loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// The bus RESET: the drive (through JP1, factory-installed) and nothing
    /// else — the EEPROM write-enable latch and the '373 data latches have no
    /// reset input. Sources at the definition.
    void    onReset() override;
    /// Power off and on: the CPLD's power-up reset locks the EEPROM again,
    /// the data latches go to a stand-in zero, then onReset().
    void    onPowerCycle() override;

private:
    int slot_;
    std::array<uint8_t, kRomBytes> rom_{};
    bool romLoaded_ = false;
    bool rom65C02_  = false;                             // which of the two dumps
    std::array<uint8_t, 32> dumpConfig_{};               // the dump's own $800-$81F
    std::string lastError_;

    AtaBlockDevice ata_;

    // 8↔16-bit data-port latch (a2cffa.cpp m_lastreaddata / m_lastdata).
    uint16_t lastReadData_  = 0;
    uint16_t lastWriteData_ = 0;
    // Run 6, CPLD v2.1, JP2 fitted. Neither SR latch has a RESET input.
    bool maskAtaReads_ = false; // CS_MASK ($C0n1/$C0n2)
    // CONFIG_ALLOW_WRITE ($C0n3/$C0n4) only overrides JP2 at $C800–$C81F.
    bool writeProtect_ = true;
};

} // namespace pom2

#endif // POM2_CFFA_CARD_H
