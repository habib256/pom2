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

#include "SlotCardFactory.h"

#include "CffaCard.h"
#include "ApplicardCard.h"
#include "Ccs7710Card.h"
#include "PassportMidiCard.h"
#include "Dan2Card.h"
#include "scsi/AppleScsiCard.h"
#include "Cffa3000Card.h"
#include "CpuClock.h"
#include "DiskIICard.h"
#include "AppleParallelCard.h"
#include "GrapplerCard.h"
#include "GrapplerClassicCard.h"
#include "LironCard.h"
#include "MouseCard.h"
#include "MouseCardAppleWin.h"
#include "IIcMouse.h"
#include "ProDOSHardDiskCard.h"
#include "ResourcePaths.h"
#include "WorkstationCard.h"
#include "SlotPeripheral.h"
#include "SmartPortCard.h"
#include "SlinkyCard.h"
#include "SuperSerialCard.h"
#include "VidexUltratermCard.h"
#include "VidexVideotermCard.h"
#include "VidHDCard.h"
#include "SnesMaxCard.h"
#include "AlfMusicCard.h"
#include "MountainMusicSystem.h"
#include "AlsCpmCard.h"
#include "ClockCard.h"
#include "EchoPlusCard.h"
#include "EchoPlusTMS5220Card.h"
#include "EzColorCard.h"
#include "FourPlayCard.h"
#include "FujiNetCardFactory.h"
#include "LeChatMauveCard.h"
#include "Mockingboard.h"
#include "PhasorCard.h"
#include "PorteParoleCard.h"
#include "PrinterCard.h"
#include "SamCard.h"
#include "SaturnCard.h"
#include "Settings.h"
#include "SoftCardIICard.h"
#include "SoftCardZ80.h"
#include "TranswarpCard.h"
#include "UthernetCard.h"
#include "UthernetIICard.h"
#include "Utf8Path.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace pom2 {
namespace {

std::string productionResource(std::string_view resource)
{
    return findResource(std::string(resource));
}

// A card ROM is read BOUNDED: at most the size the card expects plus one
// byte, so an oversized file is still seen as oversized (and refused by the
// card's own size check) without its whole length being pulled in. The
// factory runs under `stateMutex` on a slot rebuild, and four loaders used
// to slurp the file to its end before looking at the size — a multi-gigabyte
// file dropped in roms/ under a card's name froze the machine and the
// window for the read (bug hunt 2026-11-18 round 2).
std::vector<uint8_t> readUpTo(const std::string& path, std::size_t max)
{
    std::vector<uint8_t> b;
    if (path.empty()) return b;
    std::ifstream f(pom2::fsPath(path), std::ios::binary);
    b.resize(max + 1);   // one byte over: an oversized file is refused
    f.read(reinterpret_cast<char*>(b.data()),
           static_cast<std::streamsize>(b.size()));
    b.resize(static_cast<std::size_t>(f.gcount()));
    return b;
}

} // namespace

SlotCardFactory::SlotCardFactory(ResourceLocator locator)
    : locate_(locator ? std::move(locator) : ResourceLocator(productionResource))
{
}

std::vector<uint8_t> SlotCardFactory::readVideotermCharacterRom(const std::string& path)
{
    std::error_code ec;
    if (path.empty() || !std::filesystem::is_regular_file(fsPath(path), ec)) return {};
    auto bytes = readUpTo(path, VidexVideotermCard::kCharSetBytes);
    if (bytes.size() != VidexVideotermCard::kCharSetBytes) bytes.clear();
    return bytes;
}

SlotCardFactory::Result SlotCardFactory::createMouse(
    const Request& request) const
{
    Result result;
    result.requestedKey = request.key;
    result.actualKey = "mouse";

    const std::string slotRom = locate_("roms/mouse_341-0270-c.bin");
    const std::string mcuRom = locate_("roms/mouse_341-0269.bin");
    if (slotRom.empty() || mcuRom.empty()) {
        result.status = "ROMs missing (need roms/mouse_341-0270-c.bin and "
                        "roms/mouse_341-0269.bin)";
        result.warningCategory = "Mouse";
        result.warning = "Mouse Card requested in slot " +
            std::to_string(request.slot) + " but " + result.status +
            " — leaving slot empty";
        return result;
    }

    auto card = std::make_unique<MouseCard>(request.slot);
    if (!card->loadRoms(slotRom, mcuRom)) {
        result.status = "ROM load failed (size mismatch?)";
        result.warningCategory = "Mouse";
        result.warning = "Mouse Card ROM load failed in slot " +
                         std::to_string(request.slot);
        return result;
    }

    result.resourcePath = slotRom;
    result.status = "loaded: " + slotRom + " + " + mcuRom;
    result.card = std::move(card);
    return result;
}

SlotCardFactory::Result SlotCardFactory::create(const Request& request) const
{
    Result result;
    result.requestedKey = request.key;
    result.actualKey = request.key;
    const Settings defaults;
    const Settings& settings = request.settings ? *request.settings : defaults;

    if (request.key == "diskii") {
        auto card = std::make_unique<DiskIICard>(request.slot);
        const std::string bootRom = locate_("roms/disk2.rom");
        if (!bootRom.empty() && card->loadBootRom(bootRom)) {
            result.resourcePath = bootRom;
            result.status = "loaded: " + bootRom;
        } else {
            result.status = "POM2 boot PROM (no roms/disk2.rom)";
        }

        const std::string lssRom = locate_("roms/diskii_p6.rom");
        if (!lssRom.empty()) (void)card->loadLssRom(lssRom);
        const std::string boot13 = locate_("roms/disk2_13.rom");
        if (!boot13.empty()) (void)card->loadBootRom13(boot13);
        const std::string lss13 = locate_("roms/diskii_p6_13.rom");
        if (!lss13.empty()) (void)card->loadLssRom13(lss13);
        // The IWM-only $C0nE/$C0nF hooks exist for the //c and //c+ (the
        // profiles with no physical slots); a real wozfdc on a II/II+/IIe has
        // neither register. Bug hunt #3 M10.
        card->setIwmHost(profileConfig(request.profile).noPhysicalSlots);
        result.card = std::move(card);
        return result;
    }

    if (request.key == "scsi-revc") {
        using scsi::AppleScsiCard;
        const auto path = locate_(AppleScsiCard::kRomPath);
        std::array<uint8_t, 16384> rom{};
        const auto bytes = readUpTo(path, rom.size());
        if (bytes.size() != rom.size()) {
            result.status = "Requires 16 KiB firmware roms/341-0437-a.bin";
            result.warningCategory = "SCSI";
            result.warning = result.status;
            return result;
        }
        std::copy(bytes.begin(), bytes.end(), rom.begin());
        result.card = std::make_unique<AppleScsiCard>(rom);
        result.resourcePath = path;
        result.status = "loaded: " + path;
        return result;
    }

    if (request.key == "cffa") {
        // The 6502 build runs on a 65C02 (a superset), so it is the 65C02's
        // fallback; the reverse is not true. [C] Both dumps traced from the
        // $C700 boot entry through every reachable branch (2026-12-22): the
        // 6502 build uses no 65C02-only opcode, the 65C02 build 30 of them
        // (INC A at $C83D, LDA (zp) at $C8D1, JMP (abs,X) at $C903, BRA,
        // STZ, PHY/PLY…) — on an NMOS core each one is a KIL or a NOP of
        // the wrong length, and the boot hangs. So an NMOS machine refuses
        // the 65C02 build instead of falling back to it.
        const std::vector<std::string> candidates = request.cpuIsCmos
            ? std::vector<std::string>{"roms/cffa20eec02.bin", "roms/cffa20ee02.bin"}
            : std::vector<std::string>{"roms/cffa20ee02.bin"};
        // The other CPU's dump is a fallback for a preferred one that does
        // not LOAD, not only for one that is absent: a truncated
        // cffa20eec02.bin used to leave the slot empty beside a valid
        // cffa20ee02.bin (bug hunt 2026-11-18 round 2). loadRom checks the
        // size before it touches the card, so a refused file leaves nothing.
        auto card = std::make_unique<CffaCard>(request.slot);
        std::string rom;
        bool anyFound = false;
        for (const std::string& candidate : candidates) {
            const std::string p = locate_(candidate);
            if (p.empty()) continue;
            anyFound = true;
            if (card->loadRom(p)) { rom = p; break; }
        }
        if (rom.empty()) {
            result.warningCategory = "CFFA";
            if (!anyFound && !request.cpuIsCmos && !locate_("roms/cffa20eec02.bin").empty())
                result.warning = "Slot " + std::to_string(request.slot) +
                    ": only the 65C02 CFFA firmware (cffa20eec02.bin) is installed, "
                    "and this machine has a 6502 — install cffa20ee02.bin; slot left empty";
            else
                result.warning = anyFound
                    ? "CFFA firmware load failed in slot " + std::to_string(request.slot)
                    : "Slot " + std::to_string(request.slot) +
                      " requested CFFA but no firmware ROM "
                      "(roms/cffa20ee02.bin) — leaving slot empty";
            return result;
        }
        result.resourcePath = rom;
        result.status = "loaded: " + rom;
        result.card = std::move(card);
        return result;
    }

    if (request.key == "cffa3") {
        result.card = std::make_unique<Cffa3000Card>(request.slot);
        result.status = "SmartPort block service (8 units)";
        return result;
    }

    if (request.key == "hdv") {
        result.card = std::make_unique<ProDOSHardDiskCard>(request.slot);
        return result;
    }

    if (request.key == "grappler") {
        auto card = std::make_unique<GrapplerCard>(request.slot);
        for (const std::string_view candidate : {
                 "roms/grappler_plus.bin", "roms/grappler+.bin",
                 "roms/grappler.bin"}) {
            const std::string rom = locate_(candidate);
            if (!rom.empty() && card->loadRom(rom)) {
                result.resourcePath = rom;
                break;
            }
        }
        // S1 printer-type DIP. Default = Apple Dot Matrix / ImageWriter: POM2's printer
        // IS an ImageWriter II, and the Epson default of [D] MAME grappler.cpp:500 @ mame0289
        // makes the firmware emit Epson escape codes that this printer
        // renders as garbage (same as flipping the switches wrong on a
        // real desk).
        card->setPrinterType(static_cast<GrapplerCard::PrinterType>(
            settings.getInt("grappler_printer_type",
                static_cast<int>(GrapplerCard::PrinterType::AppleDotMatrix))));
        card->setMsbSoftwareControl(
            settings.getBool("grappler_msb_software", true));
        if (!card->isRomLoaded()) {
            result.warningCategory = "Grappler";
            result.warning = "Grappler+ plugged in slot " +
                std::to_string(request.slot) +
                " without a 4 KB ROM dump (roms/grappler_plus.bin) — "
                "graphics dump commands unavailable, PR#n still works";
        }
        result.card = std::move(card);
        return result;
    }

    if (request.key == "grappler1" || request.key == "pic") {
        // ROM-gated like the CFFA: without its firmware each is a dead $Cn
        // page a detection routine would still find, so the slot stays empty.
        const bool pic = request.key == "pic";
        const std::string rom = locate_(pic ? "roms/341-0057.bin"
                                            : "roms/grappler_eps-1.bin");
        std::vector<uint8_t> bytes;
        if (!rom.empty()) {
            std::ifstream f(pom2::fsPath(rom), std::ios::binary);
            bytes.resize(pic ? AppleParallelCard::kPromBytes + 1
                             : GrapplerClassicCard::kRomBytes + 1);
            f.read(reinterpret_cast<char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
            bytes.resize(static_cast<std::size_t>(f.gcount()));
        }
        std::unique_ptr<SlotPeripheral> card;
        if (pic) {
            auto c = std::make_unique<AppleParallelCard>(request.slot);
            if (c->loadProm(bytes)) card = std::move(c);
        } else {
            auto c = std::make_unique<GrapplerClassicCard>(request.slot);
            if (c->loadRom(bytes)) card = std::move(c);
        }
        if (!card) {
            result.warningCategory = pic ? "PIC" : "Grappler";
            result.warning = std::string(pic ? "Apple Parallel Interface"
                                             : "Grappler (1981)") +
                " requested in slot " + std::to_string(request.slot) +
                " but its ROM (" + (pic ? "roms/341-0057.bin, 512 B"
                                        : "roms/grappler_eps-1.bin, 2 KB") +
                ") is missing or the wrong size — slot left empty";
            return result;
        }
        result.resourcePath = rom;
        result.status = "loaded: " + rom;
        card->onReset();
        result.card = std::move(card);
        return result;
    }

    if (request.key == "videoterm") {
        // Videx Videoterm. ROM-gated like the Grappler and the PIC: the
        // firmware and the normal character set ARE the card — without them
        // PR#3 jumps into $FF and the 80 columns have no glyphs. The 2 KB clone dump
        // ([D] MAME a2videoterm.cpp:46-49 @ mame0289: BIOS 0, 60 Hz) is preferred, the
        // 1 KB Videx v2.4 (BIOS 1, 50 Hz) is the fallback. The alternate (inverse) set is
        // optional: [C] the dump is ~normal but for its last byte ($7FF: $02, not $FF).
        auto card = std::make_unique<VidexVideotermCard>(request.slot);
        std::string fwPath;
        for (const std::string_view candidate : {
                 "roms/videx_videoterm_v24_60hz.bin",
                 "roms/videx_videoterm_v24_50hz.bin"}) {
            const std::string p = locate_(candidate);
            if (!p.empty() &&
                card->loadFirmware(readUpTo(p, VidexVideotermCard::kRomBytes))) {
                fwPath = p;
                break;
            }
        }
        std::array<std::string, 2> charPaths = {
            locate_("roms/videx_videoterm_char_normal.bin"),
            locate_("roms/videx_videoterm_char_inverse.bin")
        };
        std::array<std::vector<uint8_t>, 2> charBytes;
        for (std::size_t socket = 0; socket < charPaths.size(); ++socket) {
            const auto custom = request.settings
                ? request.settings->getString(kVideotermCharacterRomKeys[socket], "")
                : std::string{};
            if (!custom.empty()) {
                charBytes[socket] = readVideotermCharacterRom(custom);
                if (!charBytes[socket].empty()) {
                    charPaths[socket] = custom;
                    continue;
                }
                result.warningCategory = "Videoterm";
                if (!result.warning.empty()) result.warning += "\n";
                result.warning += "Could not read the 2 KiB character ROM " + custom +
                                  ". Using the stock set for this socket.";
            }
            charBytes[socket] = readVideotermCharacterRom(charPaths[socket]);
        }
        const bool charsOk = card->loadCharRoms(charBytes[0], charBytes[1]);
        if (fwPath.empty() || !charsOk) {
            result.warningCategory = "Videoterm";
            result.warning = "Videx Videoterm requested in slot " +
                std::to_string(request.slot) + " but " +
                (fwPath.empty()
                     ? "its firmware (roms/videx_videoterm_v24_60hz.bin, 2 KB, "
                       "or roms/videx_videoterm_v24_50hz.bin, 1 KB)"
                     : "its character ROM (roms/videx_videoterm_char_normal.bin, 2 KB)") +
                " is missing or the wrong size — slot left empty";
            return result;
        }
        result.resourcePath = fwPath;
        result.status = "loaded: " + fwPath + " + " + charPaths[0] +
            (card->alternateIsDerived() ? std::string(" (inverse set derived)")
                                        : " + " + charPaths[1]);
        card->onReset();
        result.card = std::move(card);
        return result;
    }

    if (request.key == "ccs7710") {
        // CCS 7710: never refused — without CCS's PROMs it serves POM2's
        // own firmware page (Ccs7710Card.h).
        auto card = std::make_unique<Ccs7710Card>(request.slot);
        // 256 bytes each (Ccs7710Card::loadProms).
        auto read = [&](const char* rel) { return readUpTo(locate_(rel), 256); };
        if (card->loadProms(read(Ccs7710Card::kPromHiPath), read(Ccs7710Card::kPromLoPath)))
            result.status = std::string("loaded: ") + Ccs7710Card::kPromHiPath + " + " + Ccs7710Card::kPromLoPath;
        else
            result.status = "POM2's own firmware page";
        // `ccs7710_firmware` = "pom2" keeps POM2's page beside the PROMs.
        if (settings.getString("ccs7710_firmware", "ccs") == "pom2") {
            card->useOwnFirmware();
            result.status = "POM2's own firmware page";
        }
        result.card = std::move(card);
        return result;
    }

    if (request.key == "dan2") {
        // DAN ][: never refused — without the card's EPROM it serves POM2's
        // own page (Dan2Card.h). Its SD images mount through the media bays.
        auto card = std::make_unique<Dan2Card>(request.slot);
        // 512 bytes (Dan2Card::loadEprom).
        if (card->loadEprom(readUpTo(locate_(Dan2Card::kEpromPath), 512)))
            result.status = std::string("loaded: ") + Dan2Card::kEpromPath;
        else
            result.status = "POM2's own firmware page";
        // `dan2_firmware` = "pom2" keeps POM2's page beside the EPROM.
        if (settings.getString("dan2_firmware", "eprom") == "pom2") {
            card->useOwnFirmware();
            result.status = "POM2's own firmware page";
        }
        result.card = std::move(card);
        return result;
    }

    if (request.key == "applicard") {
        // PCPI Appli-Card. ROM-gated: the Z80 boots from its 2 KB ROM and has
        // nothing else to run (ApplicardCard.h).
        const std::string rom = locate_(ApplicardCard::kRomPath);
        const std::vector<uint8_t> bytes = readUpTo(rom, ApplicardCard::kRomBytes);
        auto card = std::make_unique<ApplicardCard>();
        if (!card->loadRom(bytes)) {
            result.warningCategory = "Applicard";
            result.warning = "PCPI Applicard requested in slot " +
                std::to_string(request.slot) + " but " + ApplicardCard::kRomPath +
                " (2 KB) is missing or the wrong size — slot left empty";
            return result;
        }
        result.resourcePath = rom;
        result.status = "loaded: " + rom;
        result.card = std::move(card);
        return result;
    }

    if (request.key == "ultraterm") {
        // Videx UltraTerm. ROM-gated like the Videoterm. A //e-class machine
        // takes the enhanced-//e set (MouseText glyphs) when it is present,
        // MAME's a2ultrme; everything else the original a2ulttrm.
        auto card = std::make_unique<VidexUltratermCard>(request.slot);
        std::string fw, chars;
        const bool iie = profileConfig(request.profile).iieMode;
        const std::pair<const char*, const char*> sets[] = {
            { VidexUltratermCard::kRomPathEnh, VidexUltratermCard::kCharPathEnh },
            { VidexUltratermCard::kRomPath,    VidexUltratermCard::kCharPath },
        };
        for (std::size_t i = iie ? 0 : 1; i < 2; ++i) {
            const std::string f = locate_(sets[i].first), c = locate_(sets[i].second);
            if (!f.empty() && !c.empty() && card->loadRoms(readUpTo(f, VidexUltratermCard::kRomBytes),
                               readUpTo(c, VidexUltratermCard::kCharBytes))) {
                fw = f;
                chars = c;
                break;
            }
        }
        if (fw.empty()) {
            result.warningCategory = "UltraTerm";
            result.warning = "Videx UltraTerm requested in slot " +
                std::to_string(request.slot) + " but its firmware and character ROM (" +
                VidexUltratermCard::kRomPath + ", " + VidexUltratermCard::kCharPath +
                ", 4 KB each) are missing or the wrong size — slot left empty";
            return result;
        }
        result.resourcePath = fw;
        result.status = "loaded: " + fw + " + " + chars;
        card->onReset();
        result.card = std::move(card);
        return result;
    }

    if (request.key == "snesmax") {
        result.card = std::make_unique<SnesMaxCard>(request.slot);
        return result;
    }
    if (request.key == "passportmidi") {
        result.card = std::make_unique<pom2::PassportMidiCard>(request.slot);
        result.status = "no ROM needed";
        return result;
    }
    if (request.key == "vidhd") {
        // VidHD: no ROM to load (the detection bytes are hard-wired,
        // VidHDCard.h). Its picture reaches the monitor through the
        // display's CardVideoSource seam, wired by the caller.
        auto card = std::make_unique<VidHDCard>(request.slot);
        card->onReset();
        // The Control Panel's preferences: POM2's, not the machine's
        // (VidHDPreferences.h). The panel moves them live afterwards.
        if (request.settings) card->setPreferences(pom2::vidhd::loadPreferences(*request.settings));
        result.status = "no ROM needed";
        result.card = std::move(card);
        return result;
    }

    if (request.key == "slinky") {
        // Apple Memory Expansion Card. ROM-gated like the CFFA: the 341-0344A
        // firmware IS the RAM-disk driver, and a card without it would be a
        // $Cn page ProDOS finds and cannot use (SlinkyCard.h).
        const std::string rom = locate_(SlinkyCard::kRomPath);
        std::vector<uint8_t> bytes;
        if (!rom.empty()) {
            std::ifstream f(pom2::fsPath(rom), std::ios::binary);
            bytes.resize(SlinkyCard::kRomBytes + 1);
            f.read(reinterpret_cast<char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
            bytes.resize(static_cast<std::size_t>(f.gcount()));
        }
        auto card = std::make_unique<SlinkyCard>(request.slot);
        if (!card->loadRom(bytes)) {
            result.warningCategory = "Slinky";
            result.warning = "Memory Expansion card requested in slot " +
                std::to_string(request.slot) + " but " +
                SlinkyCard::kRomPath + " (4 KB) is missing or the wrong size"
                " — slot left empty";
            return result;
        }
        result.resourcePath = rom;
        result.status = "loaded: " + rom;
        result.card = std::move(card);
        return result;
    }

    if (request.key == "workstation") {
        // Apple II Workstation Card. Hard ROM gate, unlike the Grappler: the
        // card is a coprocessor, so without its firmware there is nothing for
        // its 65C02 to run and a plugged card would be a dead $Cn00 page the
        // guest could still find. Better to refuse.
        auto card = std::make_unique<WorkstationCard>(request.slot);
        for (const std::string_view candidate : {
                 "roms/341-0358-A.bin", "roms/341-0358-a.bin"}) {
            const std::string rom = locate_(candidate);
            if (!rom.empty() && card->loadRom(rom)) {
                result.resourcePath = rom;
                break;
            }
        }
        if (!card->romLoaded()) {
            result.warningCategory = "Workstation";
            result.warning = "Apple II Workstation Card requested in slot " +
                std::to_string(request.slot) +
                " but roms/341-0358-A.bin (64 KiB) is missing — slot left empty";
            return result;   // no card: the gate is deliberate
        }
        result.card = std::move(card);
        return result;
    }

    if (request.key == "smartport35" || request.key == "superdrive") {
        if (request.key == "superdrive" && !superDriveFitsProfile(request.profile)) {
            result.warningCategory = "SuperDrive";
            result.warning = "Apple II 3.5 Disk Controller Card (SuperDrive) "
                             "requires an Apple IIe profile";
            return result;
        }
        auto card = std::make_unique<SmartPortCard>(request.slot);
        card->setSuperDriveMode(request.key == "superdrive");
        // A new SuperDrive card is a two-drive card (SmartPortCard::
        // setUnitCount clamps; the default count is the SmartPort card's 8).
        if (request.key == "superdrive") card->setUnitCount(2);
        card->setSmartPortClass(!profileConfig(request.profile).noPhysicalSlots);
        if (request.key == "smartport35" &&
            !profileConfig(request.profile).noPhysicalSlots) {
            const std::string rom = locate_("roms/liron.rom");
            if (!rom.empty()) {
                card->loadLironRom(rom);
                result.resourcePath = rom;
            }
        }
        result.card = std::move(card);
        return result;
    }

    // No profile gate, and none is owed: [B] the UniDisk 3.5 Owner's Manual
    // (1984) names the Apple II, II Plus and IIe for this card, 64 KB of RAM
    // being the one requirement, and [C] its firmware is NMOS-only code
    // (LironCard.h), so a ][ or ][+'s 6502 runs it.
    if (request.key == "liron") {
        auto card = std::make_unique<pom2::LironCard>(request.slot);
        // The dump through the locator, like every other card's: the card's
        // own constructor probes roms/ itself, and a locator that says "not
        // here" (or names a different file) must win over that probe.
        const std::string rom = locate_("roms/liron.rom");
        const std::vector<uint8_t> bytes = readUpTo(rom, 4096);
        if (rom.empty() || !card->installRom(bytes)) {
            result.warningCategory = "rom";
            result.warning = "Liron card requested for slot " +
                std::to_string(request.slot) + " but " +
                (rom.empty() ? std::string("roms/liron.rom not found")
                             : rom + " is not a 4 KB dump") +
                " — slot left empty";
            return result;   // no synthetic fallback: that card is smartport35
        }
        result.resourcePath = rom;
        result.status = "loaded: " + rom;
        result.card = std::move(card);
        return result;
    }

    if (request.key == "mouse") return createMouse(request);

    if (request.key == "iicmouse") {
        if (!profileConfig(request.profile).noPhysicalSlots || request.slot != 4) return result;
        result.card = std::make_unique<IIcMouse>(
            request.profile == SystemProfile::AppleIIcPlus ? 7 : 4);
        result.status = "native //c IOU mouse (system ROM)";
        return result;
    }

    if (request.key == "mouseaw") {
        const std::string slotRom = locate_("roms/mouse_341-0270-c.bin");
        if (!slotRom.empty()) {
            auto card = std::make_unique<MouseCardAppleWin>(request.slot);
            if (card->loadRom(slotRom)) {
                card->setIicHost(profileConfig(request.profile).noPhysicalSlots);
                const auto& timing = pom2VideoTiming(
                    profileConfig(request.profile).videoStandard);
                card->setVblCycles(
                    timing.scanlinesPerFrame * timing.cyclesPerScanline);
                result.resourcePath = slotRom;
                result.status = "loaded: " + slotRom;
                result.card = std::move(card);
                return result;
            }
        }

        Request fallbackRequest = request;
        fallbackRequest.key = "mouse";
        result = createMouse(fallbackRequest);
        result.requestedKey = request.key;
        result.fallback = true;
        const std::string reason = slotRom.empty()
            ? "roms/mouse_341-0270-c.bin not found"
            : "AppleWin HLE ROM load failed";
        const std::string fallbackWarning =
            "Mouse (AppleWin HLE) requested in slot " +
            std::to_string(request.slot) + " but " + reason +
            " — falling back to MC68705 \"mouse\" card";
        if (result.warning.empty()) {
            result.warningCategory = "MouseAW";
            result.warning = fallbackWarning;
        } else {
            result.warning = fallbackWarning + "; " + result.warning;
            result.warningCategory = "MouseAW";
        }
        return result;
    }

    if (Result more = createConfigured(request, settings); more.card || !more.warning.empty())
        return more;
    return result;
}

SlotCardFactory::Result SlotCardFactory::createConfigured(
    const Request& request, const Settings& settings) const
{
    // The cards Slot Config used to construct by hand (MainWindow_SlotConfig
    // .cpp, before 2026-11-30): built HERE, with the configuration their
    // settings give them, so the session ratchet (`session_catalog`) builds
    // the very card the application does and cannot drift from it.
    Result result;
    result.requestedKey = request.key;
    result.actualKey = request.key;
    const std::string& key = request.key;
    const int s = request.slot;
    std::unique_ptr<SlotPeripheral> card;

    auto attachPanel = [&](MegaAudioSlot& device) {
        if (profileConfig(request.profile).noPhysicalSlots) return;
        // The ALF catalog entry also represents an original Apple Music II.
        // Require an explicit ALF dump name to leave that card alone.
        const std::string prefix = key == "alf" ? "roms/megaaudio-alf-slot" : "roms/megaaudio-slot";
        const auto path = locate_(prefix + std::to_string(s) + ".bin");
        if (path.empty()) return;
        if (device.installPanelRom(readUpTo(path, MegaAudioSlot::kPanelBytes))) {
            result.resourcePath = path;
            result.status = "MEGA Audio with local $C800 panel ROM";
        } else {
            result.warningCategory = "MEGA Audio";
            result.warning = "Panel ROM ignored: expected exactly 2048 bytes.";
        }
    };
    if (key == "printer")       card = std::make_unique<PrinterCard>(s);
    else if (key == "clock")    card = std::make_unique<ClockCard>(s);
    // Microsoft SoftCard and the ALS CP/M Card: no ROM (the hardware has
    // none). Bus masters — the composer gives them the Memory and the 6502.
    else if (key == "softcard") card = std::make_unique<SoftCardZ80>();
    else if (key == "alscpm")   card = std::make_unique<AlsCpmCard>();
    // SoftCard II: its Z80 runs on its own RAM behind the card's latch.
    else if (key == "softcard2") card = std::make_unique<SoftCardIICard>();
    // Saturn 128K: drives the bus INH line; the composer gives it Memory.
    else if (key == "saturn")   card = std::make_unique<SaturnCard>();
    else if (key == "4play")    card = std::make_unique<FourPlayCard>(s);
    else if (key == "phasor")   card = std::make_unique<PhasorCard>(s);
    else if (key == "echoplus") card = std::make_unique<EchoPlusCard>(s);
    else if (key == "echoplus_tms") card = std::make_unique<EchoPlusTMS5220Card>(s);
    else if (key == "sam")      card = std::make_unique<SamCard>(s, SamCard::Variant::Sam);
    else if (key == "megaaudio_sam") {
        auto sam = std::make_unique<SamCard>(s, SamCard::Variant::MegaAudio);
        attachPanel(*sam);
        card = std::move(sam);
    } else if (key == "alf") {
        auto alf = std::make_unique<AlfMusicCard>(s);
        attachPanel(*alf);
        card = std::move(alf);
    }
    else if (key == "mcms1" || key == "mcms2") {
        // A pair on one ribbon cable: either card alone is inert, and
        // nothing on the bus would say so.
        const bool first = key == "mcms1";
        const int other = first ? s + 1 : s - 1;
        const std::string neighbour = other < 1 || other > 7 ? std::string()
            : settings.getString(slotCardSettingKey(profileConfig(request.profile), other), "");
        if (neighbour != (first ? "mcms2" : "mcms1")) {
            result.warningCategory = "MusicSystem";
            result.warning = "The MusicSystem is two cards in consecutive slots, card 1 in the "
                             "lower one: no sound until both are plugged.";
        }
        if (first) card = std::make_unique<MusicSystemCard1>();
        else       card = std::make_unique<MusicSystemCard2>();
    }
    else if (key == "porteparole") card = std::make_unique<PorteParoleCard>(s);
    // The network cards: their host side (backend, sockets, transport) is
    // the composer's — NetworkCardSettings.h, shared with a session load.
    else if (key == "uthernet")  card = std::make_unique<UthernetCard>(s);
    else if (key == "uthernet2") card = std::make_unique<UthernetIICard>(s);
    else if (key == "fujinet")
        card = makeFujiNetCard(s, settings.getBool("uthernet_allow_loopback", false));
    else if (key == "ezcolor") {
        auto ez = std::make_unique<EzColorCard>();
        // Jumper JP2: where /INT goes (irq | nmi | open; EzColorCard.h).
        ez->setInterruptWiring(EzColorCard::parseInterruptWiring(
            settings.getString("ezcolor_interrupt", "nmi")));
        card = std::move(ez);
    } else if (key == "mockingboard" || key == "mockingboard_i" || key == "mockingboard_c" || key == "megaaudio") {
        const auto variant = key == "mockingboard_i" ? MockingboardCard::Variant::SoundI
                           : key == "mockingboard_c" ? MockingboardCard::Variant::SoundII
                           : key == "megaaudio"      ? MockingboardCard::Variant::MegaAudio
                                                     : MockingboardCard::Variant::AC;
        auto mb = std::make_unique<MockingboardCard>(s, variant);
        if (variant == MockingboardCard::Variant::MegaAudio) attachPanel(*mb);
        if (variant == MockingboardCard::Variant::SoundI && !mb->loadSc01a(locate_("roms/sc01a.bin"))) {
            result.warningCategory = "Mockingboard";
            result.warning = "Speech unavailable. Install sc01a.bin in ROM Status.";
        }
        // Seated on a //c's internal expansion connector (virtual slot 3 of
        // a slotless profile) this is the Mockingboard 4c / 4c+: ONE 6522
        // behind both halves of $C400-$C4FF and two AY-3-8912s — [A] mb-audit
        // issues #39 and #22; the evidence is at
        // `MockingboardCard::setMockingboard4c`. Every slot Mockingboard
        // carries two 6522s and 8913s (the default).
        if (isIicExpansionConnector(profileConfig(request.profile), s)) {
            mb->setMockingboard4c(true);
            if (mb->isMockingboard4c() && settings.getBool("iic_psg_held_readback", false))
                mb->setAyChip(Ay3_8910::Chip::HeldCoarse);
        }
        card = std::move(mb);
    } else if (key == "chatmauve") {
        // Which Chat Mauve: a //c-class machine has the rear DB-15 adapter
        // and nothing else — there the model is hardware, not a setting.
        // Slotted profiles read `chatmauve_variant` (feline | iic | eve |
        // rvb | video7; the Slot Config window's "model" combo, or the Chat
        // Mauve panel), the Féline by default.
        using Variant = LeChatMauveCard::Variant;
        Variant variant = Variant::Feline;
        if (profileConfig(request.profile).noPhysicalSlots) {
            variant = Variant::IIcAdapter;
        } else {
            Variant parsed;
            if (LeChatMauveCard::parseVariant(settings.getString("chatmauve_variant", ""), parsed))
                variant = parsed;
        }
        // The RVB Graph works in slot 7 only; a saved one elsewhere is built
        // as the Féline, said in the log, and the setting kept (see
        // LeChatMauveCard::variantForSlot).
        if (const Variant fit = LeChatMauveCard::variantForSlot(variant, s); fit != variant) {
            result.warningCategory = "Slots";
            result.warning = "Slot " + std::to_string(s) + ": the " +
                LeChatMauveCard::variantLabel(variant) + " works in slot " +
                std::to_string(LeChatMauveCard::kRvbGraphSlot) +
                " only (SYNC and COLOR REF reach no other slot); plugged as the " +
                LeChatMauveCard::variantLabel(fit) +
                ". The saved model is kept: move the card to slot 7 to get it back.";
            variant = fit;
        }
        auto rgb = std::make_unique<LeChatMauveCard>(s, variant);
        rgb->setInvertBit7(settings.getBool("chatmauve_invert_bit7", false));
        // The Video-7's DIP switches (its text colour): configuration, in the
        // session identity like every card's switches.
        rgb->setVideo7TextColour(LeChatMauveCard::parseVideo7TextColour(
            settings.getString("chatmauve_video7_text", "white")));
        card = std::move(rgb);
    } else if (key == "transwarp") {
        // TransWarp accelerator. Its ROM shadow is ROM-gated; the
        // acceleration itself works without the dump, so a missing ROM is a
        // warning, not a refusal to plug.
        auto tw = std::make_unique<TranswarpCard>(s);
        tw->setDsw1(static_cast<uint8_t>(settings.getInt(
            "transwarp_dsw1", TranswarpCard::kDsw1Default)));
        tw->setDsw2(static_cast<uint8_t>(settings.getInt(
            "transwarp_dsw2", TranswarpCard::kDsw2Default)));
        // Both spellings, because RomCatalog advertises both.
        std::string rom;
        for (const std::string_view candidate : {
                 std::string_view(TranswarpCard::kRomPath),
                 std::string_view("roms/ae transwarp rom v1.4.bin")}) {
            const std::string p = locate_(candidate);
            if (!p.empty() && tw->setRom(readUpTo(p, TranswarpCard::kRomSize))) {
                rom = p;
                break;
            }
        }
        if (rom.empty()) {
            result.warningCategory = "TransWarp";
            result.warning = std::string("no ") + TranswarpCard::kRomPath +
                " — the card accelerates but will not shadow $F000-$FFFF "
                "(dump: 4096 bytes, CRC32 afe37f55)";
        } else {
            result.resourcePath = rom;
            result.status = "loaded: " + rom;
        }
        card = std::move(tw);
    } else if (key == "ssc") {
        // The Super Serial Card's configuration. Its host side — transport,
        // keyboard bridge, listener — and the raw-mode key's legacy
        // fallback (which asks the BUS which card is the primary one) stay
        // with the composer.
        auto ssc = std::make_unique<SuperSerialCard>(s);
        const std::string sk = "_slot" + std::to_string(s);
        // A slotted machine gets the real card: Apple's EPROM when roms/ has
        // it, and the SW1:5-6 mode switches, which default to printer mode
        // in slot 1 (the printer-port convention) and communications
        // elsewhere. A //c's ports are built in — system-ROM firmware, no
        // switches.
        const bool builtIn = profileConfig(request.profile).noPhysicalSlots;
        ssc->setBuiltInPort(builtIn);
        if (!builtIn) {
            const std::string fw = loadSuperSerialFirmware(*ssc, request.profile);
            if (!fw.empty()) {
                result.resourcePath = fw;
                result.status = "Apple firmware " + fw;
            }
            ssc->setMode(s == 1 ? SuperSerialCard::Mode::Printer
                                : SuperSerialCard::Mode::Communications);
            // The whole banks, once the user has set them (the Super Serial panel, or `--printer-port` / `/printer-port` saved at quit).
            const int dsw1 = settings.getInt("ssc_dsw1" + sk, -1);
            const int dsw2 = settings.getInt("ssc_dsw2" + sk, -1);
            if (dsw1 >= 0 && dsw1 <= 0xFF && dsw2 >= 0 && dsw2 <= 0xFF)
                ssc->setDipSwitches(static_cast<uint8_t>(dsw1), static_cast<uint8_t>(dsw2));
        }
        SuperSerialCard::Cable cable = SuperSerialCard::Cable::Auto;
        if (SuperSerialCard::parseCableKey(settings.getString("ssc_cable" + sk, "auto"), cable))
            ssc->setCable(cable);
        // Printer tap: defaults ON for a card in printer mode — on a //c,
        // for slot 1, the port it hard-wires to the printer — so PR#n lands
        // on the ImageWriter with zero configuration.
        const bool tapDefault = builtIn ? (s == 1)
                                        : (ssc->mode() == SuperSerialCard::Mode::Printer);
        ssc->setPrinterTap(settings.getBool("ssc_printer_tap" + sk, tapDefault));
        card = std::move(ssc);
    }

    result.card = std::move(card);
    return result;
}

std::string SlotCardFactory::loadSuperSerialFirmware(
    SuperSerialCard& card, SystemProfile profile) const
{
    if (profileConfig(profile).noPhysicalSlots) return {};
    for (const std::string_view candidate : {
             "roms/ssc_341-0065-a.bin", "roms/341-0065-a.bin",
             "roms/SSC.rom"}) {
        const std::string rom = locate_(candidate);
        if (rom.empty()) continue;
        // One byte past the size, so a larger file is refused, not truncated.
        std::ifstream f(pom2::fsPath(rom), std::ios::binary);
        std::vector<uint8_t> bytes(SuperSerialCard::kFirmwareBytes + 1);
        f.read(reinterpret_cast<char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
        bytes.resize(static_cast<std::size_t>(f.gcount()));
        if (card.loadFirmware(bytes)) return rom;
    }
    return {};
}

} // namespace pom2
