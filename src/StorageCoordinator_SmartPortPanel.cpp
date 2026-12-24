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

#include "StorageCoordinator_Internal.h"
#include "EmulationController.h"
#include "MediaMount.h"
#include "MediaWritePolicy.h"
#include "Settings.h"
#include "SlotBus.h"
#include "SmartPortCard.h"
#include "SmartPortUnit.h"

#include <utility>

namespace pom2 {

using namespace storage_detail;

namespace {

SmartPortCard* smartPortAt(SlotBus& bus, int requestedSlot = -1)
{
    if (requestedSlot >= 1 && requestedSlot < SlotBus::kSlotCount)
        return dynamic_cast<SmartPortCard*>(bus.peripheral(requestedSlot));
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
        if (auto* card = dynamic_cast<SmartPortCard*>(bus.peripheral(slot)))
            return card;
    }
    return nullptr;
}

} // namespace

SmartPort_ImGui::CardSnapshot
StorageCoordinator::captureSmartPortPanel(
    EmulationController& controller) const
{
    SmartPort_ImGui::CardSnapshot snapshot;
    auto state = controller.lockState();
    auto& bus = state.memory().slotBus();
    const auto* card = smartPortAt(bus);
    if (!card) return snapshot;

    snapshot.plugged = true;
    snapshot.slot = card->getSlot();
    snapshot.unitCount = card->unitCount();
    snapshot.superDrive = card->isSuperDriveMode(); snapshot.iicRom255 = state.memory().isIIcRom255();
    static_assert(SmartPort_ImGui::kMaxUnits == SmartPortCard::kMaxUnits, "the panel mirrors the card's bays");
    for (std::size_t unitIndex = 0;
         unitIndex < snapshot.units.size(); ++unitIndex) {
        const SmartPortUnit* unit = card->unit(unitIndex);
        auto& unitSnapshot = snapshot.units[unitIndex];
        if (!unit) continue;
        unitSnapshot.kind = std::string(unit->kindKey());
        unitSnapshot.kindLabel = std::string(unit->kindLabel());
        unitSnapshot.path = unit->path();
        unitSnapshot.lastError = unit->lastError();
        unitSnapshot.integrityWarning = unit->integrityWarning();
        unitSnapshot.blockCount = unit->blockCount();
        unitSnapshot.loaded = unit->isLoaded();
        unitSnapshot.writeProtected = unit->isWriteProtected();
        unitSnapshot.fileWriteProtected = unit->isFileWriteProtected();
        unitSnapshot.writeBackEnabled = unit->isWriteBackEnabled();
        if (auto* b = unit->blockBacking()) {
            unitSnapshot.hostFolder = b->isSynthVolume();
            if (unitSnapshot.hostFolder) unitSnapshot.writeBackEnabled = b->folderSync();
            unitSnapshot.persistenceState = b->persistenceState();
            unitSnapshot.persistenceError = b->persistenceError();
        }
    }
    return snapshot;
}

StorageCoordinator::PanelCommandStatus
StorageCoordinator::applySmartPortPanel(
    EmulationController& controller, Settings& settings, int slot,
    const SmartPort_ImGui::Result& command) const
{
    PanelCommandStatus status;
    std::vector<SettingUpdate> settingUpdates;
    const std::string slotKey = "smartport_slot" + std::to_string(slot);
    // The auto-plugged card is session-only and writes no keys, here either
    // (every other writer goes through appendMediaBaySettingUpdates).
    const bool persists = slot != autoSmartPortSlot_;

    // Mounts are collected under the lock and performed after it: an HDV is up
    // to 32 MiB and this panel runs every frame with the CPU worker live, so
    // reading the image inline froze the machine and the window together.
    struct PendingMount {
        std::size_t    unitIndex = 0;
        SmartPortUnit* unit      = nullptr;
        std::string    path;
        std::string    base;
    };
    std::vector<PendingMount> pendingMounts;
    std::vector<std::size_t>  pendingEjects;
    // A type swap or a clear ("(empty)"): the kind, empty for a clear.
    struct PendingType {
        std::size_t unitIndex = 0;
        std::string kind;
    };
    std::vector<PendingType> pendingTypes;
    // Every change of what is IN a bay — a type swap, a clear, an eject, a
    // mount — clears the rewind ring (CLAUDE.md, and
    // `invalidateRewindForMediaChange` above: SmartPortCard/SmartPortUnit
    // have no media-identity check on snapshot restore, bug hunt 4 #8)
    // through the command that runs it after the critical section below:
    // `setMediaBayType`, `ejectMediaBay`, `pom2::mountSmartPortUnit`.

    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        auto* card = smartPortAt(bus, slot);
        if (!card) return status;

        // The unit count (an even 2 to 14) — A2retroNET's `number=`. Persisted per
        // slot; the guest sees the change at its next SmartPort STATUS.
        if (command.setUnitCount) {
            card->setUnitCount(command.setUnitCount);
            if (persists)
                appendStringSetting(settingUpdates, slotKey + "_units",
                                    std::to_string(card->unitCount()));
            status.message = "SmartPort: " + std::to_string(card->unitCount()) +
                             " units (ProDOS 8 2.4+ remaps units 2+ onto empty slots)";
            status.visibleSeconds = 4.0;
        }

        for (std::size_t unitIndex = 0;
             unitIndex < command.units.size(); ++unitIndex) {
            const auto& action = command.units[unitIndex];
            const std::string base = slotKey + "_unit" +
                                     std::to_string(unitIndex);

            if (action.clearType || !action.setType.empty()) {
                // Deferred, like the ejects below. Replacing the unit first
                // saves its unsaved writes — explicitly, a failed save
                // refusing the swap (the destructor's flush discards its
                // result, and a failed write-back once took the guest's only
                // copy while the panel said "type = hdv": bug hunt 4 #3).
                // That save, up to a 32 MiB HDV, ran HERE, inside the state
                // lock, with the CPU worker and the painter stopped (CLAUDE.md:
                // never hold stateMutex across file I/O; bug hunt
                // 2026-12-17). `setMediaBayType` is the three-phase form of
                // the same swap: it saves unlocked, refuses the swap with the
                // medium still mounted when the save fails, persists the
                // bay's keys and clears the rewind ring.
                pendingTypes.push_back(
                    {unitIndex, action.clearType ? std::string() : action.setType});
                continue;
            }

            SmartPortUnit* unit = card->unit(unitIndex);
            if (!unit) continue;

            if (action.writeBackChanged) {
                unit->setWriteBackEnabled(action.writeBackOn);
                if (persists)
                    appendBoolSetting(settingUpdates, base + "_writeback",
                                      pom2::persistedWriteBack(action.writeBackOn));
                status.message = "SmartPort unit " +
                    std::to_string(unitIndex) + ": write-back " +
                    (action.writeBackOn ? "ON" : "OFF");
                status.visibleSeconds = 3.0;
            }
            if (!action.mountPath.empty()) {
                // Deferred, not mounted here: mountSmartPortUnit takes
                // stateMutex itself for phase 2, and stateMutex is
                // non-recursive — doing it inside this scope would deadlock.
                pendingMounts.push_back(
                    {unitIndex, unit, action.mountPath, base});
            }
            if (action.eject) {
                // Deferred, like the mounts below: `unit->eject()` writes the
                // whole image back — 155 ms of stateMutex for a dirty 32 MiB
                // HDV unit, the CPU worker and the paint thread both stopped
                // (CLAUDE.md). `ejectMediaBay` is the three-phase form of the
                // same operation (2 ms under the lock, measured on the same
                // image) and it re-resolves the card by slot, so it is safe
                // to run once this critical section has been released. It
                // persists `_path`/`_type`/`_writeback` itself and clears the
                // rewind ring, so nothing is remembered here.
                pendingEjects.push_back(unitIndex);
            }
        }
    }

    // The deferred type swaps and clears, with no lock held: setMediaBayType
    // takes the state lock itself (non-recursive), re-resolves the card by
    // slot and saves the outgoing unit between its two locked phases.
    for (const auto& swap : pendingTypes) {
        const auto typed = setMediaBayType(controller, settings, slot,
                                           static_cast<int>(swap.unitIndex),
                                           swap.kind);
        const std::string unitName =
            "SmartPort unit " + std::to_string(swap.unitIndex);
        status.message = typed.ok
            ? unitName + (swap.kind.empty() ? std::string(": cleared")
                                            : ": type = " + swap.kind)
            : unitName + ": " + typed.error + " — type unchanged";
        status.visibleSeconds = typed.ok ? 3.0 : 5.0;
    }

    // The deferred ejects, with no lock held. Same non-recursive-lock reason
    // as the mounts below.
    for (std::size_t unitIndex : pendingEjects) {
        const auto ejected = ejectMediaBay(controller, settings, slot,
                                           static_cast<int>(unitIndex));
        status.message = "SmartPort unit " + std::to_string(unitIndex) +
            (ejected.ok ? ": ejected" : ": eject failed: " + ejected.error);
        status.visibleSeconds = 4.0;
    }

    // Two phases, both outside the scope above: the read runs with no lock
    // held, the swap takes stateMutex on its own. The unit pointers stay valid
    // across the gap because the unit table is UI-thread-confined and this is
    // the UI thread (same contract as pom2::mountDiskII — MediaMount.h).
    for (auto& mount : pendingMounts) {
        std::string mountError;
        // The outgoing save first, unlocked, like every other mount: the adopt
        // below did it under stateMutex (76 ms, 32 MiB HDV; bug hunt 2026-11-01).
        if (!flushOutgoingBay(controller, slot, int(mount.unitIndex), mountError)) {
            status.message = "SmartPort unit " + std::to_string(mount.unitIndex) +
                             ": mount refused: " + mountError;
            status.visibleSeconds = 5.0;
            continue;
        }
        if (mountSmartPortUnit(controller, *mount.unit, mount.path,
                               mountError)) {
            if (persists) {
                // The type with the path: a unit lent to a host folder keeps
                // its old `_type` in the settings (persistedBayKind).
                appendStringSetting(settingUpdates, mount.base + "_type",
                                    std::string(mount.unit->kindKey()));
                appendStringSetting(settingUpdates, mount.base + "_path", mount.path);
            }
            status.message = "SmartPort unit " +
                std::to_string(mount.unitIndex) + ": mounted " + mount.path;
        } else {
            status.message = "SmartPort unit " +
                std::to_string(mount.unitIndex) + ": mount failed: " +
                mountError;
        }
        status.visibleSeconds = 4.0;
    }

    // Settings storage is deliberately outside the machine critical section.
    saveSettingUpdates(settings, settingUpdates);
    return status;
}

} // namespace pom2
