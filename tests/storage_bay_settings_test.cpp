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

#include "EmulationController.h"
#include "ProDOSHardDiskCard.h"
#include "Settings.h"
#include "SlotBus.h"
#include "SmartPort35Unit.h"
#include "SmartPortCard.h"
#include "SmartPortHdvUnit.h"
#include "StorageCoordinator.h"
#include "TestTempPath.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

// A host-folder volume must not overwrite the user's hdv_path, through the
// COMMAND path (moved here from storage_rebuild_persist, which no longer
// links the controller — TODO G5-4). The Slot Config media column wrote the
// bay keys itself, with none of the coordinator's guards: ticking
// "Write-back" on a synthesised `[host folder] …` volume replaced `hdv_path`
// with the sentinel, and the next launch tried to mount a path that is not a
// file. The guarded setters refuse to touch the key for exactly this case.
void testHostFolderLeavesHdvPathAlone()
{
    const std::string image =
        (std::filesystem::temp_directory_path() / "pom2_hostfolder_guard.hdv").string();
    {
        std::vector<char> bytes(2 * 512, 0);
        std::ofstream f(image, std::ios::binary);
        f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    EmulationController controller;
    pom2::StorageCoordinator coord;
    pom2::Settings settings;
    settings.setReadOnly(true);
    settings.setString("hdv_path", image);
    settings.setBool("hdv_writeback", false);
    {
        auto state = controller.lockState();
        state.memory().slotBus().plug(
            7, std::make_unique<ProDOSHardDiskCard>(7));
    }
    std::vector<std::uint8_t> bytes(2 * 512, 0);
    assert(coord.mountBlockBytes(controller, settings, 7, std::move(bytes),
                                 "[host folder] /tmp/pom2_host",
                                 "/tmp/pom2_host").ok);
    assert(settings.getString("hdv_path", "") == image &&
           "mounting a host folder leaves hdv_path alone");
    assert(coord.setMediaBayWriteBack(controller, settings, 7, 0, true).ok);
    assert(settings.getString("hdv_path", "") == image &&
           "toggling write-back on a host folder leaves hdv_path alone");
    assert(!settings.getBool("hdv_writeback", false) &&
           "…and leaves hdv_writeback alone too");
    std::error_code ec;
    std::filesystem::remove(image, ec);
    std::puts("  ok: a host-folder volume leaves hdv_path alone (commands)");
}

// `--prodos-folder` on the fresh-install //e: slot 5 holds a SmartPort card
// and no slot is free for an HDV card, so the folder takes an EMPTY unit of
// the SmartPort card as an HDV. It never replaces a disk there, and the
// synthetic label is never saved as that unit's path.
void testHostFolderOnSmartPortBay()
{
    EmulationController controller;
    pom2::StorageCoordinator coord;
    pom2::Settings settings;
    settings.setReadOnly(true);
    pom2::SmartPortCard* card = nullptr;
    {
        auto state = controller.lockState();
        auto made = std::make_unique<pom2::SmartPortCard>(5);
        card = made.get();
        state.memory().slotBus().plug(5, std::move(made));
    }
    std::vector<std::uint8_t> bytes(280 * 512, 0);
    const auto r = coord.mountBlockBytes(controller, settings, 5, bytes,
                                         "[host folder] /tmp/pom2_host_sp",
                                         "/tmp/pom2_host_sp", 1);
    assert(r.ok && "a host folder mounts on an empty SmartPort unit");
    {
        auto state = controller.lockState();
        const auto* unit = card->unit(1);
        assert(unit && unit->isLoaded() &&
               unit->kindKey() == pom2::SmartPortHdvUnit::kKindKey);
        assert(unit->blockCount() == 280);
    }
    assert(settings.getString("smartport_slot5_unit1_path", "").empty() &&
           "the synthetic label is not a path to restore");
    const auto again = coord.mountBlockBytes(controller, settings, 5, bytes,
                                             "[host folder] /tmp/other",
                                             "/tmp/other", 1);
    assert(!again.ok && "a host folder never replaces a disk in the unit");

    // An empty 3.5" unit (the fresh-install //e's slot 5) is only LENT to
    // the folder: the kind the settings keep stays 3.5", so ejecting the
    // folder can no longer save `_type=hdv` over the user's unit, and a
    // failed mount puts the 3.5" unit back instead of wiping the bay.
    const std::string k35(pom2::SmartPort35Unit::kKindKey);
    {
        auto state = controller.lockState();
        card->setBayType(2, k35);
        card->setBayType(3, k35);
    }
    const auto lent = coord.mountBlockBytes(controller, settings, 5, bytes,
                                            "[host folder] /tmp/pom2_lent",
                                            "/tmp/pom2_lent", 2);
    assert(lent.ok);
    {
        auto state = controller.lockState();
        assert(card->unit(2)->kindKey() == pom2::SmartPortHdvUnit::kKindKey);
        assert(card->persistedBayKind(2) == k35 &&
               "the settings keep the lent bay's own 3.5\" kind");
    }
    const auto bad = coord.mountBlockBytes(controller, settings, 5,
                                           std::vector<std::uint8_t>(100, 0),
                                           "[host folder] /tmp/pom2_bad",
                                           "/tmp/pom2_bad", 3);
    assert(!bad.ok && "a 100-byte volume is not mountable");
    {
        auto state = controller.lockState();
        assert(card->unit(3) && card->unit(3)->kindKey() == k35 &&
               "a failed host-folder mount restores the bay's 3.5\" unit");
        card->setBayType(2, k35);    // a user type change ends the loan
        assert(card->persistedBayKind(2) == k35 && !card->unit(2)->isLoaded());
    }
    std::puts("  ok: a host folder mounts on an empty SmartPort unit");

    // The folder ejected, an image FILE in the lent unit: the keys name an
    // HDV. `_type=35` beside the .hdv path failed to mount at the next launch.
    // Through Slot Config's column (0) and the SmartPort panel (1).
    const std::string hdv = pom2test::tempPath("pom2-lent.hdv");
    { std::ofstream f(hdv, std::ios::binary); const std::vector<char> zero(280 * 512); f.write(zero.data(), std::streamsize(zero.size())); }
    for (int panel : {0, 1}) {
        { auto state = controller.lockState(); card->setBayType(2, k35); }
        assert(coord.mountBlockBytes(controller, settings, 5, bytes,
                                     "[host folder] /tmp/pom2_lent", "/tmp/pom2_lent", 2).ok);
        assert(coord.ejectMediaBay(controller, settings, 5, 2).ok);
        assert(settings.getString("smartport_slot5_unit2_type", "") == k35);
        if (panel) {
            pom2::SmartPort_ImGui::Result command{};
            command.units[2].mountPath = hdv;
            coord.applySmartPortPanel(controller, settings, 5, command);
        } else {
            assert(coord.mountMediaBay(controller, settings, 5, 2, hdv).ok);
        }
        assert(settings.getString("smartport_slot5_unit2_path", "") == hdv);
        assert(settings.getString("smartport_slot5_unit2_type", "") == "hdv" &&
               "a lent unit's old type was saved beside an HDV path");
        assert(coord.ejectMediaBay(controller, settings, 5, 2).ok);
    }
    std::filesystem::remove(hdv);
    std::puts("  ok: an image in a unit lent to a host folder is saved as an HDV");
}

// A SmartPort unit past the card's count keeps its disk (setUnitCount), and
// Eject All saves AND ejects it.
void testEjectAllReachesHiddenUnits()
{
    EmulationController controller;
    pom2::StorageCoordinator storage;
    pom2::Settings settings;
    settings.setReadOnly(true);
    const std::string hdv = pom2test::tempPath("pom2-hidden.hdv");
    { std::ofstream f(hdv, std::ios::binary); const std::vector<char> zero(280 * 512); f.write(zero.data(), std::streamsize(zero.size())); }
    pom2::SmartPortCard* card = nullptr;
    {
        auto state = controller.lockState();
        auto made = std::make_unique<pom2::SmartPortCard>(5);
        card = made.get();
        card->setUnitCount(4);
        card->setBayType(3, "hdv");
        state.memory().slotBus().plug(5, std::move(made));
    }
    assert(storage.mountMediaBay(controller, settings, 5, 3, hdv).ok);
    {
        auto state = controller.lockState();
        card->setUnitCount(2);
        assert(card->bayInfo(3).loaded);
    }
    const auto all = storage.ejectAllMedia(controller, settings);
    assert(all.failures.empty() && all.changed);
    assert(!card->bayInfo(3).loaded && "Eject All left a disk in a unit past the count");
    std::filesystem::remove(hdv);
    std::puts("  ok: Eject All reaches a unit past the card's count");
}

void testSmartPortPanelSettings()
{
    EmulationController controller;
    pom2::StorageCoordinator storage;
    pom2::Settings settings;
    settings.setReadOnly(true);
    {
        auto state = controller.lockState();
        state.memory().slotBus().plug(5, std::make_unique<pom2::SmartPortCard>(5));
    }
    assert(storage.setMediaBayType(controller, settings, 5, 0, "hdv").ok);
    // Persist the card's effective count together with a per-unit boolean.
    pom2::SmartPort_ImGui::Result command{};
    command.setUnitCount = 5;
    command.units[0].writeBackChanged = true;
    command.units[0].writeBackOn = true;
    settings.setBool("smartport_slot5_unit0_writeback", false);
    storage.applySmartPortPanel(controller, settings, 5, command);
    const auto panel = storage.captureSmartPortPanel(controller);
    assert(panel.slot == 5 && panel.unitCount == 6);
    assert(settings.getString("smartport_slot5_units") == "6");
    assert(settings.getBool("smartport_slot5_unit0_writeback", false));
}

} // namespace

int main()
{
    testHostFolderLeavesHdvPathAlone();
    testHostFolderOnSmartPortBay();
    testSmartPortPanelSettings();
    testEjectAllReachesHiddenUnits();
}
