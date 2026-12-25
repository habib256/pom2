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

#include "SlotProvisioningCoordinator.h"
#include "MediaWritePolicy.h"

#include "CffaCard.h"
#include "EmulationController.h"
#include "FloppySoundDevice.h"
#include "Logger.h"
#include "ProDOSHardDiskCard.h"
#include "Settings.h"
#include "SlotBus.h"
#include "SlotCardFactory.h"
#include "SmartPortCard.h"
#include "StorageCoordinator.h"
#include "SystemProfile.h"

#include <utility>

namespace pom2 {
namespace {

SlotProvisioningCoordinator::Result existingBootTarget(int slot, SystemProfile profile)
{
    SlotProvisioningCoordinator::Result result;
    if (slot == 3 && profileConfig(profile).iieMode) {
        result.error = "slot 3 storage firmware is masked at reset on this profile; move the controller to another slot";
    } else result.slot = slot;
    return result;
}

} // namespace

int findFreeSlot(const SlotBus& bus, int preferred, bool iieClass)
{
    if (preferred >= 1 && preferred < SlotBus::kSlotCount &&
        !bus.isPlugged(preferred)) {
        return preferred;
    }
    for (int slot = SlotBus::kSlotCount - 1; slot >= 1; --slot) {
        // Slot 3 is not a free slot on a //e-class machine: [B] Sather, Understanding
        // the Apple IIe pp. 5-23, 5-28 (OCR), with SLOTC3ROM off (the reset default)
        // the motherboard owns $C300-$C3FF. The card has no $Cn00 page the guest can
        // reach, so bootFromSlot(N) fails its Appx-C signature check. Slot Config warns
        // for a hand-plugged card (SlotCardPicker.cpp, slots::Slot3Warning) — and on the
        // shipped default map slot 3 is the ONLY free one, so every
        // `POM2 game.hdv` on a fresh install auto-plugged into a dead slot
        // and then blamed the image. Refusing is the honest answer.
        if (slot == 3 && iieClass) continue;
        if (!bus.isPlugged(slot)) return slot;
    }
    return -1;
}

SlotProvisioningCoordinator::SlotProvisioningCoordinator(
    SlotCardFactory& factory, StorageCoordinator& storage)
    : factory_(factory), storage_(storage)
{
}

SlotProvisioningCoordinator::Result
SlotProvisioningCoordinator::ensureHdvBootTarget(
    EmulationController& controller, const Settings& settings,
    SystemProfile profile)
{
    Result result;
    auto state = controller.lockState();
    auto& bus = state.memory().slotBus();
    const auto cards = storage_.topology(bus);

    // //c-class firmware can boot only the built-in SmartPort. Physical HDV
    // and CFFA cards are masked by forced INTCXROM on those profiles.
    const bool smartPortOnly =
        profile == SystemProfile::AppleIIc ||
        profile == SystemProfile::AppleIIcPlus ||
        profile == SystemProfile::AppleIIcPAL;
    if (smartPortOnly) {
        if (dynamic_cast<SmartPortCard*>(bus.peripheral(5))) {
            result.slot = 5;
            return result;
        }
        result.error = "this profile has no bootable SmartPort target";
        return result;
    }

    if (cards.primaryCffa) {
        return existingBootTarget(cards.primaryCffa->getSlot(), profile);
    }
    if (cards.primaryHdv) {
        return existingBootTarget(cards.primaryHdv->getSlot(), profile);
    }
    if (cards.primarySmartPort) {
        return existingBootTarget(cards.primarySmartPort->getSlot(), profile);
    }
    // A Liron's chain carries hard disks too (2026-09-11), and so do a DAN ][
    // and an Apple SCSI card: the card the user plugged is the target, not a
    // second one conjured beside it.
    if (const int plugged = StorageCoordinator::hardDiskBaySlot(bus); plugged >= 0) {
        return existingBootTarget(plugged, profile);
    }

    const int slot = findFreeSlot(bus, 7, profileConfig(profile).iieMode);
    if (slot < 0) {
        result.error = "no free slot for an HDV card";
        return result;
    }

    SlotCardFactory::Request request;
    request.key = "hdv";
    request.slot = slot;
    request.profile = profile;
    auto made = factory_.create(request);
    auto* card = dynamic_cast<ProDOSHardDiskCard*>(made.card.get());
    if (!card) {
        result.error = made.warning.empty()
            ? "HDV card construction failed" : std::move(made.warning);
        return result;
    }
    // The notch on the image decides (MediaNotch.h); the flag is the process
    // default only. A `hdv_writeback=false` saved by a release up to v0.9.0
    // is never migrated while the plan holds no HDV card, and handed to this
    // one-shot card it dropped every guest write — ProDOS still sees a
    // writable device (bug hunt 2026-12-19).
    (void)settings;
    card->setWriteBackEnabled(pom2::mediaWritableByDefault());
    bus.plug(slot, std::move(made.card));
    storage_.markAutoProvisionedHdv(slot);

    result.slot = slot;
    result.added = true;
    log().info("Slots",
        "auto-plugged ProDOS HDV card in slot " + std::to_string(slot) +
        " (saved slot config unchanged)");
    return result;
}

SlotProvisioningCoordinator::Result
SlotProvisioningCoordinator::ensureSmartPortBootTarget(
    EmulationController& controller, SystemProfile profile)
{
    // Two phases, as a mount: the card is BUILT with the lock released (the
    // factory probes the ROM folders and reads liron.rom), then plugged
    // under it after the slot was checked again. Built under the lock, the
    // read ran with the machine running (bug hunt 2026-12-20).
    const auto pick = [&](SlotBus& bus, Result& result) -> int {
        const auto cards = storage_.topology(bus);
        if (profileConfig(profile).noPhysicalSlots) {
            if (dynamic_cast<SmartPortCard*>(bus.peripheral(5))) result.slot = 5;
            else result.error = "this profile has no physical slot for SmartPort";
            return -1;
        }
        if (cards.primarySmartPort) {
            result = existingBootTarget(cards.primarySmartPort->getSlot(), profile);
            return -1;
        }
        const int slot = findFreeSlot(bus, 5, profileConfig(profile).iieMode);
        if (slot < 0) result.error = "no free slot for a SmartPort card";
        return slot;
    };
    Result result;
    int slot = -1;
    {
        auto state = controller.lockState();
        slot = pick(state.memory().slotBus(), result);
    }
    if (slot < 0) return result;

    SlotCardFactory::Request request;
    request.key = "smartport35";
    request.slot = slot;
    request.profile = profile;
    auto made = factory_.create(request);
    auto* card = dynamic_cast<SmartPortCard*>(made.card.get());
    if (!card) {
        result.error = made.warning.empty()
            ? "SmartPort card construction failed" : std::move(made.warning);
        return result;
    }
    card->setFloppySound(&controller.floppySound35());

    auto state = controller.lockState();
    auto& bus = state.memory().slotBus();
    // The bus may have changed while the card was built: decide again, and
    // plug only into the slot the card was made for.
    Result again;
    if (pick(bus, again) != slot) {
        if (again.slot < 0 && again.error.empty()) again.error = "the slots changed: try again";
        return again;
    }
    bus.plug(slot, std::move(made.card));
    storage_.markAutoProvisionedSmartPort(slot);

    result.slot = slot;
    result.added = true;
    log().info("Slots",
        "auto-plugged SmartPort card in slot " + std::to_string(slot) +
        " (saved slot config unchanged)");
    return result;
}

bool SlotProvisioningCoordinator::isSessionOnlySlot(int slot) const noexcept
{
    return slot == storage_.autoProvisionedHdvSlot() ||
           slot == storage_.autoProvisionedSmartPortSlot();
}

void SlotProvisioningCoordinator::resetSessionTracking() noexcept
{
    storage_.clearAutoProvisioned();
}

} // namespace pom2
