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

#include "CffaCard.h"
#include "Logger.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cstring>

#include <fstream>

namespace pom2 {

bool CffaCard::loadRom(const std::string& path)
{
    std::ifstream f(pom2::fsPath(path), std::ios::binary);
    if (!f) {
        lastError_ = "Cannot open CFFA ROM: " + path;
        pom2::log().warn("CFFA", lastError_);
        return false;
    }
    f.seekg(0, std::ios::end);
    const auto sz = static_cast<size_t>(f.tellg());
    f.seekg(0, std::ios::beg);
    if (sz != kRomBytes) {
        lastError_ = "CFFA ROM must be exactly 4096 bytes (got " +
                     std::to_string(sz) + "): " + path;
        pom2::log().warn("CFFA", lastError_);
        return false;
    }
    f.read(reinterpret_cast<char*>(rom_.data()),
           static_cast<std::streamsize>(rom_.size()));
    if (!f) {
        lastError_ = "Short read on CFFA ROM: " + path;
        pom2::log().warn("CFFA", lastError_);
        return false;
    }
    // [B] CFFA manual 2.11, Table 7 p. 34 (page image): $C800/$C801 are the
    // owner's EEPROM partition limits (Max32MBPartitionsDev0/1, defaults 4
    // and 0). [C] Both stock firmware images hold 04 00 at file offsets
    // $800-$801 (read 2026-12-22).
    romLoaded_ = true;
    rom65C02_  = (rom_[0x824] & 0x80) == 0;   // [B] CFFA manual p. 54; [C] both dumps
    std::copy_n(rom_.begin() + 0x800, dumpConfig_.size(), dumpConfig_.begin());
    pom2::log().debug("CFFA", "Loaded firmware ROM: " + path);
    return true;
}

std::string CffaCard::configAreaKey() const
{
    if (!romLoaded_) return {};
    return "cffa_slot" + std::to_string(slot_) + (rom65C02_ ? "_eeprom_65c02" : "_eeprom_6502");
}

std::string CffaCard::configArea() const
{
    if (!romLoaded_ || std::equal(dumpConfig_.begin(), dumpConfig_.end(), rom_.begin() + 0x800)) return {};
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    for (std::size_t i = 0; i < dumpConfig_.size(); ++i) {
        out += kHex[rom_[0x800 + i] >> 4];
        out += kHex[rom_[0x800 + i] & 15];
    }
    return out;
}

bool CffaCard::setConfigArea(const std::string& hex)
{
    std::array<uint8_t, 32> area{};
    // [B] Listing p. 53 (page image): the CFFA signature follows the area at $C820.
    if (!romLoaded_ || rom_[0x820] != 0xCF || rom_[0x821] != 0xFA || hex.size() != 2 * area.size()) return false;
    for (std::size_t i = 0; i < hex.size(); ++i) {
        const char c = hex[i];
        const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (v < 0) return false;
        area[i / 2] = static_cast<uint8_t>(area[i / 2] << 4 | v);
    }
    if (area[31] != dumpConfig_[31]) return false;   // [B] $C81F: its version, p. 53
    std::copy(area.begin(), area.end(), rom_.begin() + 0x800);
    return true;
}

bool CffaCard::loadImage(const std::string& path)
{
    const bool ok = ata_.backing().loadImage(path);
    if (ok) ata_.reset();   // a failed mount keeps the old medium — see adoptImage
    lastError_ = ok ? std::string{} : ata_.backing().lastError();
    return ok;
}

bool CffaCard::adoptImage(pom2::Block512Backing::PreparedImage&& p)
{
    // Mirrors loadImage. The reset is the load-bearing half: a mount that
    // lands while the guest is mid-PIO leaves phase_/lba_/sectorsLeft_
    // describing the OUTGOING medium, and the next 256 words the guest feeds
    // the data port would have been flushed into the new image at the old
    // LBA. `adoptImage` is the path pom2::mountBlockCard takes, so it was the
    // common one, not the exotic one.
    //
    // Only when the medium actually changed. A FAILED adopt leaves the old
    // medium mounted, and resetting then threw away a guest's in-flight PIO
    // write — the status read DRDY with no error, so the driver reported a
    // block that was never written as saved (bug hunt 2026-09-29).
    const bool ok = ata_.backing().adoptImage(std::move(p));
    if (ok) ata_.reset();
    lastError_ = ok ? std::string{} : ata_.backing().lastError();
    return ok;
}

bool CffaCard::loadImageFromBytes(std::vector<uint8_t> bytes,
                                  const std::string& label,
                                  const std::string& hostFolder)
{
    const bool ok = ata_.backing().loadFromBytes(std::move(bytes), label, hostFolder);
    if (ok) ata_.reset();
    lastError_ = ok ? std::string{} : ata_.backing().lastError();
    return ok;
}

bool CffaCard::saveDirty()
{
    const bool ok = ata_.backing().saveDirty();
    lastError_ = ok ? std::string{} : ata_.backing().lastError();
    return ok;
}

bool CffaCard::ejectImage()
{
    // Save-on-eject when the user opted into write-back and the medium allows.
    Block512Backing& b = ata_.backing();
    // `isMediumLocked()`, not `isWriteProtected()`: a notch flipped on the
    // mounted image must not make the eject drop blocks the guest already
    // wrote (Block512Backing::isMediumLocked).
    if (b.isLoaded() && b.hasUnsavedChanges() &&
        b.isWriteBackEnabled() && !b.isMediumLocked()) {
        if (!b.saveDirty()) {
            lastError_ = b.lastError();
            pom2::log().warn("CFFA", "Save-on-eject failed: " + b.lastError());
            return false;
        }
    }
    b.eject();
    ata_.reset();
    lastError_.clear();
    return true;
}

// THE BUS RESET reaches the drive and nothing else on this card (audit
// docs/audits/reset-wiring-2026-11-29.md § 2).
void CffaCard::onReset()
{
    // The drive IS reset by the Apple's RESET:
    // [B] CFFA 2.0B schematic (Rich Dreher, rev B): edge pin 31 → JP1
    //     "Reset Enable" → 40-pin IDE header pin 1 and CompactFlash socket
    //     pin 41 (-IDE_RESET), R1 47k pull-up. CFFA Manual 2.11 Table 1
    //     (p. 10): "JP1 Reset Enable. Factory Default: jumper installed."
    //     POM2 models the factory default; with JP1 out no reset would reach
    //     the drive (not modelled — no setting for it).
    ata_.reset();
    // NOT the EEPROM write-enable latch: it stays as the program left it.
    // [B] CFFA Manual 2.11 Listing 1 (CPLD v2.1, AHDL):
    //     CONFIG_ALLOW_WRITE = SRFF(!ENABLE_CONFIG, !DISABLE_CONFIG, 7Mclk,
    //     VCC, VCC) — set by $C0n3, cleared by $C0n4, CLRN = PRN = VCC, and
    //     the CPLD has no RESET input at all. Power-up is the only other
    //     thing that sets it: onPowerCycle.
    // [D] MAME a2cffa.cpp reset_from_bus() (178-182 @ mame0289) sets
    //     `m_writeprotect = true` — OVERRULED by the CPLD source above (a
    //     lower grade never overrules a higher one). POM2 followed MAME here
    //     until 2026-11-29; do not "re-align" on it.
    // NOR the two data latches: [B] U1/U3 are SN74HCT373s, which have no
    // clear input, so the high byte of the last data word survives.
}

// Power off and on: what the RESET line does not reach but power loss does.
void CffaCard::onPowerCycle()
{
    // [B] ATF1502AS(L) DS20006619A p. 6 and Atmel-8989 p. 6:
    // power_reset selects hysteresis. Both settings initialize the
    // registers on clean power-up. [B] Manual 2.11 Listing 1 defaults
    // CONFIG_ALLOW_WRITE and CS_MASK low. [F] Assume that polarity
    // in the fitted Run 6 device.
    writeProtect_ = true;
    maskAtaReads_ = false;
    // [F] '373 content at power-up is undefined; zero is a stand-in.
    lastReadData_  = 0;
    lastWriteData_ = 0;
    onReset();
}

// ── $C0nX device-select — [D] MAME a2cffa.cpp read_c0nx (189-222 @ mame0289) ─
// [B] CFFA Manual 2.11, Table 9 pp. 38-39 (page images). On an unmasked
// read, $C0n8 returns the low byte and latches the high byte for $C0n0.
uint8_t CffaCard::deviceSelectRead(uint8_t low4)
{
    // [D] MAME's read_c0nx at master f8e4e451 (a2cffa.cpp:224) ends every
    // non-data path in `get_open_bus()` — the switch cases that only flip the
    // EEPROM write-enable latch `break` out and fall into the shared tail, as
    // does an offset the card does not decode. At mame0289 the same tail is
    // `return 0xff;` (a2cffa.cpp:221). POM2 answered a hard $00, which is a value a probing driver can
    // mistake for real data; the floating bus is what the 6502 actually sees
    // (Memory installs the source via SlotBus::setFloatingBusSource).
    // [B] CFFA Manual 2.11, Listing 1 and Table 9: CS_MASK suppresses
    // drive selects only on reads. [B] Firmware listing, manual 2.11 p. 64
    // ($CB68-$CB83): it brackets the block write loop with LDA $C081,X and LDA $C082,X.
    if (maskAtaReads_ && (low4 >= 8 || low4 == 6)) {
        // R_ATA still clocks U1 on a masked data read. [F] Neither
        // undriven ATA byte is known. Sample the bus for both.
        const uint8_t v = openBus();
        if (low4 == 8) lastReadData_ = static_cast<uint16_t>(v * 0x101u);
        return v;
    }
    switch (low4) {
        case 0x0: // high byte of the last 16-bit ATA data word read at $C0n8
            return static_cast<uint8_t>(lastReadData_ >> 8);
        case 0x1: case 0x2: case 0x3: case 0x4:
            deviceSelectWrite(low4, 0); // these switches ignore R/W and data
            return openBus();
        case 0x6: // ATAAltStatus, on the drive's CS1 (see deviceSelectWrite)
            return static_cast<uint8_t>(ata_.cs1_r(6) & 0xFF);
        case 0x8: { // ATA data register: 16-bit read, low byte to bus, high latched
            const uint16_t d = ata_.cs0_r(0);
            lastReadData_ = d;
            return static_cast<uint8_t>(d & 0xFF);
        }
        case 0x9: case 0xA: case 0xB: case 0xC:
        case 0xD: case 0xE: case 0xF: // ATA taskfile registers 1..7
            return static_cast<uint8_t>(ata_.cs0_r(static_cast<uint8_t>(low4 - 8)) & 0xFF);
        default:
            return openBus();
    }
}

// ── $C0nX device-select — [D] MAME a2cffa.cpp write_c0nx (230-266 @ mame0289)
// [B] CFFA Manual 2.11, Table 9 pp. 38-39 (page images). Write the high
// byte to $C0n0 first. Writing the low byte to $C0n8 sends the whole word.
void CffaCard::deviceSelectWrite(uint8_t low4, uint8_t v)
{
    switch (low4) {
        case 0x0: // high byte of the 16-bit ATA data word (committed at $C0n8)
            lastWriteData_ = static_cast<uint16_t>((lastWriteData_ & 0x00FF) |
                                                   (static_cast<uint16_t>(v) << 8));
            break;
        case 0x1: maskAtaReads_ = true;  break;
        case 0x2: maskAtaReads_ = false; break;
        case 0x3: writeProtect_ = false; break;
        case 0x4: writeProtect_ = true;  break;
        // ATADevCtrl: SRST and nIEN. [B] CFFA Manual 2.11, Table 9 p. 38 and
        // Listing 1 p. 31: "/CS1 = ... (LA3 # !(LA1 & LA2)) # (CS_MASK & /RW)",
        // so $C0n6 reads the alternate status and the mask covers it too.
        // [B] Listing p. 66 (C02), [C] the 6502 dump: both write $06 then $02 here before their first scan
        // (cffa20ee02 $CC31/$CC3B, C02 $CC10/$CC1A). $C0n7 also asserts CS1,
        // at an address ATA-2 (Table 7 note 1) leaves unanswered: it floats.
        // [D] MAME a2cffa.cpp @ mame0289 wires CS0 only; so did POM2 until
        // 2026-12-25, and that soft reset went nowhere.
        case 0x6: ata_.cs1_w(6, v); break;
        case 0x8: // ATA data register: combine latched high byte, write 16-bit
            lastWriteData_ = static_cast<uint16_t>((lastWriteData_ & 0xFF00) | v);
            ata_.cs0_w(0, lastWriteData_);
            break;
        case 0x9: case 0xA: case 0xB: case 0xC:
        case 0xD: case 0xE: case 0xF: // ATA taskfile registers 1..7
            ata_.cs0_w(static_cast<uint8_t>(low4 - 8), v);
            break;
        default:
            break;
    }
}

// ── $CnXX slot ROM — [B] CFFA Manual 2.11 Table 8 p. 37: $Cn00-$CnFF is EEPROM
// offset $n00-$nFF. [D] MAME a2cffa.cpp read_cnxx (274-280 @ mame0289), the same.
// [C] CFFA 2.0 EEPROMs (02 and C02), pages 1..7: +$0E calls $CnA1
// on its own slot page, then jumps to the common routine at $C828.
uint8_t CffaCard::slotRomRead(uint8_t low8)
{
    return rom_[static_cast<size_t>(low8) + static_cast<size_t>(slot_) * 0x100];
}

// ── $C800 expansion ROM — [B] CFFA Manual 2.11 Table 8 p. 37: $C800-$CFFF is
// EEPROM offset $800-$FFF. [D] MAME a2cffa.cpp read_c800 / write_c800 (286-297 @
// mame0289); its write has no $C81F limit.
uint8_t CffaCard::expansionRomRead(uint16_t offset)
{
    const size_t idx = 0x800 + offset;
    return (idx < rom_.size()) ? rom_[idx] : 0xFF;
}

void CffaCard::expansionRomWrite(uint16_t offset, uint8_t v)
{
    // [B] Manual 2.11, Table 1 and Listing 1. With JP2 fitted the
    // override requires /IO_STRB asserted and A5..A10 all low. Not modelled: the
    // part's 200 us write time (p. 33). The byte lives in this copy of the EEPROM,
    // in sessions and in the user's settings (configArea), never in roms/.
    if (!writeProtect_ && offset < 0x20) rom_[0x800 + offset] = v;
}

namespace {
constexpr uint8_t kCffaSnapMagic[4]   = { 'C', 'F', 'A', '1' };
// v2 appends the EEPROM image: MAME saves it (`save_item(NAME(m_eeprom))`),
// and without it a rewind or a session load could not undo the settings the
// CFFA config utility wrote there.
constexpr uint8_t kCffaSnapMagicV2[4] = { 'C', 'F', 'A', '2' };
}

void CffaCard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    out.insert(out.end(), kCffaSnapMagicV2, kCffaSnapMagicV2 + 4);
    out.push_back(static_cast<uint8_t>(lastReadData_));
    out.push_back(static_cast<uint8_t>(lastReadData_ >> 8));
    out.push_back(static_cast<uint8_t>(lastWriteData_));
    out.push_back(static_cast<uint8_t>(lastWriteData_ >> 8));
    // Older CFA1/CFA2 records have only bit 0 set or clear.
    out.push_back((writeProtect_ ? 1 : 0) | (maskAtaReads_ ? 2 : 0));
    ata_.appendSnapshotState(out);
    out.insert(out.end(), rom_.begin(), rom_.end());
}

void CffaCard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    // Foreign/undersized blobs are ignored (a different card type sat in
    // this slot when the frame was recorded).
    // A v1 blob carries no EEPROM and leaves the live image alone.
    constexpr size_t kHead = 4 + 5 + pom2::AtaBlockDevice::kSnapshotBytes;
    if (data == nullptr || len < kHead) return;
    const bool v2 = std::memcmp(data, kCffaSnapMagicV2, 4) == 0;
    if (!v2 && std::memcmp(data, kCffaSnapMagic, 4) != 0) return;
    if (v2 && len < kHead + kRomBytes) return;
    size_t p = 4;
    lastReadData_  = static_cast<uint16_t>(data[p] | (data[p + 1] << 8)); p += 2;
    lastWriteData_ = static_cast<uint16_t>(data[p] | (data[p + 1] << 8)); p += 2;
    const uint8_t flags = data[p++];
    writeProtect_ = (flags & 1) != 0;
    maskAtaReads_ = (flags & 2) != 0;
    ata_.loadSnapshotState(data + p, pom2::AtaBlockDevice::kSnapshotBytes);
    p += pom2::AtaBlockDevice::kSnapshotBytes;
    if (v2) std::memcpy(rom_.data(), data + p, kRomBytes);
}

} // namespace pom2
