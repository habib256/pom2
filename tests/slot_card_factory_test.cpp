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

// SlotCardFactory ROM policy and deterministic resource-adapter contract.

#include "TestTempPath.h"
#include "CffaCard.h"
#include "Cffa3000Card.h"
#include "DiskIICard.h"
#include "GrapplerCard.h"
#include "MouseCard.h"
#include "Mockingboard.h"
#include "MouseCardAppleWin.h"
#include "ProDOSHardDiskCard.h"
#include "SlotCardFactory.h"
#include "Settings.h"
#include "Utf8Path.h"
#include "VidexVideotermCard.h"
#include "SmartPortCard.h"
#include "SmartPortHdvUnit.h"

#include <cassert>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

void writeSizedFile(const std::filesystem::path& path, std::size_t size,
                    std::uint8_t fill = 0)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    const std::vector<std::uint8_t> bytes(size, fill);
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    assert(out.good());
}

pom2::SlotCardFactory::Request request(std::string key, int slot = 4)
{
    pom2::SlotCardFactory::Request out;
    out.key = std::move(key);
    out.slot = slot;
    out.profile = pom2::SystemProfile::AppleIIe;
    return out;
}

} // namespace

int main()
{
    pom2::SlotCardFactory missing(
        [](std::string_view) { return std::string(); });

    // Apple's PROM is not embedded any more: without roms/disk2.rom the card
    // boots with POM2's own (DiskIIBootRom.h), and says so.
    const auto noPromDisk = missing.create(request("diskii", 6));
    const auto* noPromCard = dynamic_cast<DiskIICard*>(noPromDisk.card.get());
    assert(noPromCard && noPromCard->hasBootRom() && noPromCard->usingPom2BootRom());
    assert(noPromDisk.status.find("POM2 boot PROM") != std::string::npos);

    // The ROM-gated cards REFUSE the slot without their dump: no card, a
    // warning. The Abstraction Levels panel relies on it — it reads a card
    // as plugged only when the live bus holds one (pom2::slotPlanKeyLive),
    // because the slot plan keeps naming a refused card.
    for (const char* key : {"cffa", "slinky", "videoterm", "workstation",
                            "grappler1", "pic"}) {
        const auto refused = missing.create(request(key, 3));
        if (refused.card || refused.warning.empty()) {
            std::cerr << "FAIL: '" << key << "' without its ROM should leave "
                         "the slot empty with a warning\n";
            return 1;
        }
    }

    const auto missingCffa = missing.create(request("cffa"));
    // The CFFA ships two firmware builds and the factory picks by the CPU it
    // is told about. applyProfile used to ask AFTER re-plugging, i.e. the
    // outgoing machine's core — a //e → ][+ switch built the 65C02 firmware
    // (INC A / LDA (zp) / BRA = KIL on NMOS) onto a 6502. The pin here is
    // the choice itself; the ordering lives in applyProfile step 6b.
    {
        auto nmos = request("cffa", 7); nmos.cpuIsCmos = false;
        auto cmos = request("cffa", 7); cmos.cpuIsCmos = true;
        std::vector<std::string> probed;
        pom2::SlotCardFactory recorder([&](std::string_view resource) {
            probed.emplace_back(resource);
            return std::string();
        });
        (void)recorder.create(nmos);
        (void)recorder.create(cmos);
        const auto has = [&](const char* leaf) {
            for (const auto& p : probed) if (p.find(leaf) != std::string::npos) return true;
            return false;
        };
        assert(has("cffa20ee02.bin") && has("cffa20eec02.bin") &&
               "the CPU flag must select between the two CFFA firmware builds");
    }
    assert(!missingCffa);
    assert(missingCffa.warningCategory == "CFFA");

    const auto hdv = missing.create(request("hdv", 7));
    assert(dynamic_cast<ProDOSHardDiskCard*>(hdv.card.get()));

    const auto stubGrappler = missing.create(request("grappler", 1));
    assert(dynamic_cast<GrapplerCard*>(stubGrappler.card.get()));
    assert(!stubGrappler.warning.empty());

    const auto missingMouse = missing.create(request("mouse"));
    assert(!missingMouse);
    assert(missingMouse.status.find("ROMs missing") != std::string::npos);

    const auto unknown = missing.create(request("not-a-card"));
    assert(!unknown && unknown.warning.empty());

    const auto token = std::chrono::steady_clock::now()
                           .time_since_epoch().count();
    const auto temp = pom2test::tempDir() /
        ("pom2-slot-card-factory-" + std::to_string(token));
    std::filesystem::create_directories(temp);

    const auto panel = temp / "megaaudio-slot4.bin";
    pom2::SlotCardFactory panels([&](std::string_view name) {
        return name == "roms/megaaudio-slot4.bin" ? panel.string() : std::string();
    });
    writeSizedFile(panel, 2048, 0x60);
    auto ma = panels.create(request("megaaudio"));
    assert(ma.card && ma.card->takesC800() && ma.card->expansionRomRead(0) == 0x60);
    assert(!panels.create(request("megaaudio", 5)).card->takesC800());
    assert(!panels.create(request("mockingboard")).card->takesC800());
    assert(!panels.create(request("sam")).card->takesC800());
    assert(!panels.create(request("alf")).card->takesC800());
    assert(panels.create(request("megaaudio_sam")).card->takesC800());
    pom2::SlotCardFactory alfPanel([&](std::string_view name) {
        return name == "roms/megaaudio-alf-slot2.bin" ? panel.string() : std::string();
    });
    assert(alfPanel.create(request("alf", 2)).card->takesC800());
    pom2::Settings prefs;
    prefs.setBool("iic_psg_held_readback", true);
    auto four = request("mockingboard", 3);
    four.profile = pom2::SystemProfile::AppleIIc;
    four.settings = &prefs;
    auto internal = panels.create(four);
    assert(dynamic_cast<MockingboardCard*>(internal.card.get())->heldCoarseReadback());
    four.profile = pom2::SystemProfile::AppleIIe;
    auto slotted = panels.create(four);
    assert(!dynamic_cast<MockingboardCard*>(slotted.card.get())->heldCoarseReadback());
    for (auto size : {2047, 2049}) {
        writeSizedFile(panel, size);
        auto invalid = panels.create(request("megaaudio"));
        assert(invalid.card && !invalid.card->takesC800() && !invalid.warning.empty());
    }
    const auto diskRom = temp / "disk2.rom";
    const auto cffaRom = temp / "cffa20eec02.bin";
    const auto grapplerRom = temp / "grappler_plus.bin";
    const auto mouseSlotRom = temp / "mouse_slot.bin";
    const auto mouseMcuRom = temp / "mouse_mcu.bin";
    writeSizedFile(diskRom, 256);
    writeSizedFile(cffaRom, 4096);
    writeSizedFile(grapplerRom, 4096);
    writeSizedFile(mouseSlotRom, 2048);
    writeSizedFile(mouseMcuRom, 2048);

    const std::unordered_map<std::string, std::string> resources{
        {"roms/disk2.rom", diskRom.string()},
        {"roms/cffa20eec02.bin", cffaRom.string()},
        {"roms/grappler_plus.bin", grapplerRom.string()},
        {"roms/mouse_341-0270-c.bin", mouseSlotRom.string()},
        {"roms/mouse_341-0269.bin", mouseMcuRom.string()},
    };
    pom2::SlotCardFactory factory([&](std::string_view name) {
        const auto found = resources.find(std::string(name));
        return found == resources.end() ? std::string() : found->second;
    });

    const auto disk = factory.create(request("diskii", 6));
    assert(dynamic_cast<DiskIICard*>(disk.card.get()));
    assert(disk.resourcePath == diskRom.string());

    auto cffaRequest = request("cffa");
    cffaRequest.cpuIsCmos = true;
    const auto cffa = factory.create(cffaRequest);
    assert(dynamic_cast<pom2::CffaCard*>(cffa.card.get()));
    assert(cffa.resourcePath == cffaRom.string());
    // Only the 65C02 build installed and a 6502 asking: refused with a reason,
    // never plugged — that build's boot path is full of 65C02-only opcodes
    // (SlotCardFactory.cpp), and it used to be the 6502's fallback.
    {
        auto nmosOnlyC02 = request("cffa");
        nmosOnlyC02.cpuIsCmos = false;
        const auto refused = factory.create(nmosOnlyC02);
        if (refused.card || refused.warning.find("65C02") == std::string::npos) {
            std::cerr << "FAIL: a 6502 machine took the 65C02 CFFA build\n";
            return 1;
        }
    }

    const auto grappler = factory.create(request("grappler", 1));
    assert(dynamic_cast<GrapplerCard*>(grappler.card.get()));
    assert(grappler.warning.empty());

    const auto mouse = factory.create(request("mouse"));
    assert(dynamic_cast<MouseCard*>(mouse.card.get()));
    assert(mouse.actualKey == "mouse" && !mouse.fallback);

    const auto mouseAw = factory.create(request("mouseaw"));
    assert(dynamic_cast<MouseCardAppleWin*>(mouseAw.card.get()));
    assert(mouseAw.actualKey == "mouseaw" && !mouseAw.fallback);

    const auto smartPort = factory.create(request("smartport35", 5));
    assert(dynamic_cast<pom2::SmartPortCard*>(smartPort.card.get()));

    {
        const auto firmware = temp / "videoterm.bin";
        const auto stock = temp / "videoterm-stock.bin";
        const auto primary = temp / "videoterm-primary.bin";
        const auto alternate = temp / "videoterm-alternate.bin";
        const auto oversized = temp / "videoterm-oversized.bin";
        constexpr auto bytes = VidexVideotermCard::kCharSetBytes;
        writeSizedFile(firmware, VidexVideotermCard::kRomBytes);
        writeSizedFile(stock, bytes, 0x11);
        writeSizedFile(primary, bytes, 0x22);
        writeSizedFile(alternate, bytes, 0x33);
        writeSizedFile(oversized, bytes + 1);
        pom2::SlotCardFactory factoryWithVideoterm([&](std::string_view name) {
            if (name == "roms/videx_videoterm_v24_60hz.bin") return pom2::utf8(firmware);
            if (name == "roms/videx_videoterm_char_normal.bin") return pom2::utf8(stock);
            return std::string();
        });
        pom2::Settings settings;
        auto videoterm = request("videoterm", 3);
        videoterm.profile = pom2::SystemProfile::AppleIIPlus;
        videoterm.settings = &settings;
        const auto defaults = factoryWithVideoterm.create(videoterm);
        auto* defaultCard = dynamic_cast<VidexVideotermCard*>(defaults.card.get());
        assert(defaultCard && defaultCard->alternateIsDerived());

        settings.setString(pom2::kVideotermCharacterRomKeys[0], pom2::utf8(primary));
        settings.setString(pom2::kVideotermCharacterRomKeys[1], pom2::utf8(alternate));
        const auto custom = factoryWithVideoterm.create(videoterm);
        auto* customCard = dynamic_cast<VidexVideotermCard*>(custom.card.get());
        assert(customCard && !customCard->alternateIsDerived() && custom.warning.empty());
        std::vector<uint8_t> identity;
        customCard->appendSessionIdentity(identity);
        constexpr auto primaryOffset = 2 + VidexVideotermCard::kRomBytes;
        assert(identity.at(primaryOffset) == 0x22);
        assert(identity.at(primaryOffset + bytes) == 0x33);

        settings.setString(pom2::kVideotermCharacterRomKeys[0], pom2::utf8(oversized));
        const auto fallback = factoryWithVideoterm.create(videoterm);
        auto* fallbackCard = dynamic_cast<VidexVideotermCard*>(fallback.card.get());
        assert(fallbackCard && !fallback.warning.empty());
        std::vector<uint8_t> fallbackIdentity;
        fallbackCard->appendSessionIdentity(fallbackIdentity);
        assert(fallbackIdentity.at(primaryOffset) == 0x11);
        assert(fallbackIdentity.at(primaryOffset + bytes) == 0x33);
    }

    const auto cffa3 = missing.create(request("cffa3", 7));
    auto* cffa3Card = dynamic_cast<pom2::Cffa3000Card*>(cffa3.card.get());
    assert(cffa3Card && cffa3Card->unitCount() == 8);
    assert(cffa3Card->takesC800() && !cffa3Card->romLayoutError());
    const auto cffa3Image = temp / "cffa3-unit8.hdv";
    writeSizedFile(cffa3Image, 8 * 512);
    auto unit8 = std::make_unique<pom2::SmartPortHdvUnit>();
    assert(unit8->loadImage(cffa3Image.string()));
    cffa3Card->setUnit(7, std::move(unit8));
    assert(cffa3Card->smartPortBusUnitCount() == 8);
    auto* busUnit8 = cffa3Card->smartPortBusUnit(7);
    std::uint8_t block[512]{};
    assert(busUnit8 && busUnit8->readBlock(0, block));

    // A stateful fake makes the AppleWin probe fail once, then exposes the
    // same slot ROM to the faithful implementation. This deterministically
    // pins the fallback result without depending on host files.
    int slotRomLookups = 0;
    pom2::SlotCardFactory fallbackFactory([&](std::string_view name) {
        if (name == "roms/mouse_341-0270-c.bin") {
            ++slotRomLookups;
            return slotRomLookups == 1 ? std::string() : mouseSlotRom.string();
        }
        if (name == "roms/mouse_341-0269.bin") return mouseMcuRom.string();
        return std::string();
    });
    const auto fallbackMouse = fallbackFactory.create(request("mouseaw"));
    assert(dynamic_cast<MouseCard*>(fallbackMouse.card.get()));
    assert(fallbackMouse.requestedKey == "mouseaw");
    assert(fallbackMouse.actualKey == "mouse");
    assert(fallbackMouse.fallback);
    assert(!fallbackMouse.warning.empty());

    // A fallback dump is for a preferred one that does not LOAD, not only for
    // one that is absent: a truncated cffa20eec02.bin used to leave the slot
    // empty beside a valid cffa20ee02.bin (bug hunt 2026-11-18 round 2). Only
    // a 65C02 falls back, to the 6502 build: the 65C02 build is not a 6502's
    // fallback (its boot path uses 65C02-only opcodes — [C] both dumps traced
    // from $C700, 2026-12-22; SlotCardFactory.cpp). Until then this case
    // pinned the opposite direction, an NMOS request taking cffa20eec02.bin.
    {
        const auto truncated = temp / "cffa20eec02-truncated.bin";
        writeSizedFile(truncated, 1000);
        const auto good6502 = temp / "cffa20ee02.bin";
        writeSizedFile(good6502, 4096);
        pom2::SlotCardFactory twoCffa([&](std::string_view name) {
            if (name == "roms/cffa20eec02.bin") return truncated.string();
            if (name == "roms/cffa20ee02.bin") return good6502.string();
            return std::string();
        });
        auto cmos = request("cffa", 7);
        cmos.cpuIsCmos = true;           // prefers cffa20eec02.bin
        const auto got = twoCffa.create(cmos);
        assert(dynamic_cast<pom2::CffaCard*>(got.card.get()));
        assert(got.resourcePath == good6502.string());
        auto nmos = request("cffa", 7);
        nmos.cpuIsCmos = false;

        pom2::SlotCardFactory badCffa([&](std::string_view name) {
            return name.find("cffa20") != std::string_view::npos
                       ? truncated.string() : std::string();
        });
        const auto none = badCffa.create(nmos);
        assert(!none && none.warningCategory == "CFFA");
    }

    // A card ROM that is LONGER than the part is refused like a short one —
    // its head is not the firmware — and is read bounded, not to its end:
    // the CCS 7710 / DAN ][ / Applicard / UltraTerm loaders used to slurp
    // the whole file before looking at the size, and the Workstation Card
    // took the first 64 KiB of anything (bug hunt 2026-11-18 round 2).
    {
        const auto applicardOk  = temp / "applicard-2048.bin";
        const auto applicardBig = temp / "applicard-2049.bin";
        const auto dan2Big      = temp / "dan2-513.bin";
        const auto wsBig        = temp / "workstation-65537.bin";
        writeSizedFile(applicardOk, 2048);
        writeSizedFile(applicardBig, 2049);
        writeSizedFile(dan2Big, 513);
        writeSizedFile(wsBig, 0x10000 + 1);
        std::string applicardPath = applicardBig.string();
        pom2::SlotCardFactory sized([&](std::string_view name) {
            if (name == "roms/applicard_v9.bin") return applicardPath;
            if (name == "roms/dan2_eprom.bin") return dan2Big.string();
            if (name.find("341-0358") != std::string_view::npos) return wsBig.string();
            return std::string();
        });
        const auto bigApplicard = sized.create(request("applicard", 4));
        assert(!bigApplicard && !bigApplicard.warning.empty());
        applicardPath = applicardOk.string();
        const auto okApplicard = sized.create(request("applicard", 4));
        assert(okApplicard.card && okApplicard.resourcePath == applicardOk.string());

        const auto dan2 = sized.create(request("dan2", 7));
        assert(dan2.card && dan2.status.find("own firmware") != std::string::npos);

        const auto ws = sized.create(request("workstation", 4));
        assert(!ws && ws.warningCategory == "Workstation");
    }

    // The MusicSystem is two cards: each says so while the other is not in
    // the slot beside it, and neither is refused.
    {
        pom2::Settings settings;
        settings.setReadOnly(true);
        auto one = request("mcms1", 4), two = request("mcms2", 5);
        one.settings = two.settings = &settings;
        assert(missing.create(one).card && missing.create(one).warningCategory == "MusicSystem");
        const auto& cfg = pom2::profileConfig(one.profile);
        settings.setString(pom2::slotCardSettingKey(cfg, 4), "mcms1");
        settings.setString(pom2::slotCardSettingKey(cfg, 5), "mcms2");
        assert(missing.create(one).card && missing.create(one).warning.empty());
        assert(missing.create(two).card && missing.create(two).warning.empty());
        two.slot = 3;                                    // below card 1: the wrong side
        assert(!missing.create(two).warning.empty());
    }

    std::error_code ec;
    std::filesystem::remove_all(temp, ec);
    assert(!ec);

    std::cout << "slot card factory: OK\n";
    return 0;
}
