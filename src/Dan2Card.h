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

// Dan2Card — the DAN ][ Controller (Daniel L. Marks, 2022; improved firmware
// Thorsten Brehm): an 82C55 in front of an ATmega328P that serves ProDOS
// blocks from SD cards. Catalog key `dan2`. github.com/profdc9/Apple2Card,
// github.com/ThorstenBr/Apple2Card (zlib licence); [D] izapple2
// core/cardDan2Controller.go @ 0598a8a3 for the emulated protocol.
//
// [B] Intersil 82C55A FN2969 rev. 11, fig. 4 (p. 5) and fig. 16 (p. 14),
// page images read. The DAN ][ mode word $FA selects bidirectional port A
// and PC2..0 as outputs. Port C reports /OBF on bit 7, INTE1 on bit 6, IBF
// on bit 5 and INTE2 on bit 4. POM2 acknowledges host writes immediately
// and reports IBF while a reply byte is available.
// [C] ThorstenBr/Apple2Card @ 28e95956, eprom/eprom.asm, jumpbank and
// jumpbank2: the bit set/reset words $01 and $00 switch EPROM pages.
//
// [C] Apple2Arduino.ino at the same revision defines the command protocol.
// POM2 serves ProDOS blocks from one mounted image per SD bay. The firmware's
// volume configuration is fixed at 1 for both drives here. Its boot-menu
// program is omitted, so requests for its blocks answer $27; and the boot
// read of an empty bay under the real EPROM, which the card would answer
// with that program, gets a guard block of POM2's own (Dan2Card.cpp).
//
// The 6502 firmware: the Dan ][ EPROM (512 bytes, two pages) when
// roms/dan2_eprom.bin is there — the reference; else POM2's own page,
// written to the same protocol: the ProDOS signature, boot by SAFEREAD of
// block 0 to $0800, the block driver. `dan2_card` boots ProDOS on both.

#ifndef POM2_DAN2_CARD_H
#define POM2_DAN2_CARD_H

#include "MountableMediaCard.h"
#include "ProDOSHardDiskCard.h"
#include "SlotPeripheral.h"

#include <cstdint>
#include <deque>
#include <vector>

class Dan2Card : public SlotPeripheral, public pom2::MountableMediaCard
{
public:
    static constexpr const char* kEpromPath = "roms/dan2_eprom.bin";

    explicit Dan2Card(int slot);
    void rescueUnsavedMedia() override { disks_.rescueUnsavedMedia(); }   // its destructor does too

    /// The Dan ][ EPROM (512 bytes). False, keeping POM2's page, otherwise.
    bool loadEprom(const std::vector<uint8_t>& bytes);
    bool epromLoaded() const { return epromLoaded_; }
    void useOwnFirmware();
    bool romLayoutError() const { return romLayoutError_; }
    int  romPage() const { return portC_ & 1; }
    /// The page(s) the card serves: the EPROM's 512 bytes, or POM2's 256.
    const std::vector<uint8_t>& rom() const { return rom_; }

    /// A WRITE whose 512 bytes are still streaming into `bay`: its offset
    /// (1-511; 1 while none has arrived), 0 otherwise. A READ's reply is the
    /// ATmega's buffer, read off the old disk before it was sent, so it is
    /// never "in flight" against the medium.
    int  transferInFlight(int bay) const override;
    /// The disk under that WRITE was swapped (pom2::mountSessionDrive): the
    /// rest of the block is taken and dropped — it reaches neither disk.
    /// [C] The protocol answers a WRITE's status BEFORE its data
    /// (Apple2Arduino.ino do_command, as izapple2 models it), so there is no
    /// later status byte the driver could find an error in.
    void failInterruptedTransfer(int bay, int offset) override;

    // ─── MountableMediaCard: SD slot A and B ────────────────────────────
    int  bayCount() const override { return 2; }
    pom2::MediaBayInfo bayInfo(int bay) const override { return disks_.bayInfo(bay); }
    bool mountBay(int bay, const std::string& path, std::string& err) override
    { return dropWrite(bay, disks_.mountBay(bay, path, err)); }
    bool adoptBay(int bay, pom2::Block512Backing::PreparedImage&& p, std::string& err) override
    { return dropWrite(bay, disks_.adoptBay(bay, std::move(p), err)); }
    bool ejectBay(int bay) override { return dropWrite(bay, disks_.ejectBay(bay)); }
    bool flushBay(int bay, std::string& err) override { return disks_.flushBay(bay, err); }
    bool prepareEjectBay(int bay, pom2::Block512Backing::PendingWriteBack& out, std::string& err) override
    { return disks_.prepareEjectBay(bay, out, err); }
    void restoreBayDirty(int bay, const std::vector<uint32_t>& idx) override { disks_.restoreBayDirty(bay, idx); }
    void setBayWriteBack(int bay, bool on) override { disks_.setBayWriteBack(bay, on); }
    void setBayHostWriteProtected(int bay, bool on) override { disks_.setBayHostWriteProtected(bay, on); }
    std::vector<pom2::Block512Backing*> blockBackings() override { return disks_.blockBackings(); }
    pom2::Block512Backing& backing(int bay) { return disks_.backing(bay); }

    // ─── SlotPeripheral ─────────────────────────────────────────────────
    std::string_view name() const override { return "DAN ][ Controller"; }
    uint8_t deviceSelectRead (uint8_t low4) override;
    void    deviceSelectWrite(uint8_t low4, uint8_t v) override;
    uint8_t slotRomRead(uint8_t low8) override;
    bool    peekSlotRom(uint8_t low8, uint8_t& out) const override;
    void    onReset() override;
    void    appendSnapshotState(std::vector<uint8_t>& out) const override;
    void    loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// The same restore, saying whether the record was taken: a session load
    /// must fail on a record the card refuses, not come back with a fresh
    /// card under a 6502 restored mid-transfer.
    bool    restoreRuntime(const uint8_t* data, std::size_t len);

private:
    /// Another medium in the bay: a WRITE streaming into the old one is not
    /// the new one's.
    bool dropWrite(int bay, bool changed) { if (changed) failInterruptedTransfer(bay, 1); return changed; }
    void buildOwnFirmware();
    void command(uint8_t b);
    void execute();
    void reply(uint8_t code) { out_.push_back(code); }
    void replyBlock(const uint8_t* data512);

    int slot_;
    ProDOSHardDiskCard disks_;           // the two images, never plugged
    std::vector<uint8_t> rom_;           // 256 (POM2) or 512 (EPROM) bytes
    bool epromLoaded_ = false;
    bool romLayoutError_ = false;

    uint8_t portC_ = 0;                  // the bit set/reset latch (page = bit 0)
    static constexpr uint8_t kResetControl = 0x9B;
    static constexpr uint8_t kFirmwareControl = 0xFA;   // the mode word every DAN ][ firmware writes
    uint8_t control_ = kResetControl;    // the last mode word, read back at $C0n3
    bool    inCommand_ = false;          // $AC seen
    std::vector<uint8_t> cmd_;           // the six bytes after it
    int     writeUnit_ = -1;             // a write in flight: its bay (kDiscardWrite: dropped)
    static constexpr int kDiscardWrite = 2;
    // Unread reply bytes past which a new command drops the backlog (five
    // whole block replies): keeps the record under the session's 4096 bytes.
    static constexpr std::size_t kMaxUnreadReply = 5 * 513;
    uint16_t writeBlock_ = 0;
    std::vector<uint8_t> writeBuf_;
    std::deque<uint8_t> out_;            // bytes for the 6502
};

#endif // POM2_DAN2_CARD_H
