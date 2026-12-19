// SPDX-License-Identifier: GPL-3.0-or-later
#include "MediaPanel.h"
#include "DiskIICard.h"
#include "EmulationController.h"
#include "LironCard.h"
#include "MediaPanelPaths.h"
#include "Memory.h"
#include "ProDOSHardDiskCard.h"
#include "SlotBus.h"
#include "SlotCardCatalog.h"
#include "SlotConfigurationCoordinator.h"
#include "SmartPortCard.h"
#include "SmartPort35Unit.h"
#include "SmartPortHdvUnit.h"
#include "SystemProfile.h"
#include <algorithm>

namespace pom2::mediapanel {
namespace {
void captureSmartPort(Card& card, SmartPortCard& port, bool rom255)
{
    // A SuperDrive limited to two units can retain further configured disks.
    for (std::size_t i = 0; i < SmartPortCard::kMaxUnits; ++i) {
        const auto* unit = port.unit(i);
        if (!unit || !unit->isLoaded()) continue;
        card.warnRom255 = rom255;
        if (i < static_cast<std::size_t>(port.unitCount())) continue;
        if (!card.unreachable.empty()) card.unreachable += ", ";
        card.unreachable += "unit " + std::to_string(i) + " (" + unit->path() + ")";
    }
}
} // namespace

std::vector<Card> capture(EmulationController& controller, const SlotConfigurationCoordinator& slots,
                          SystemProfile profile)
{
    const auto& config = profileConfig(profile);
    std::vector<Card> cards;
    auto state = controller.lockState();
    auto& bus = state.memory().slotBus();
    // Boot can provision cards absent from the plan, and a missing ROM
    // can leave a configured slot empty. Only the live bus is authoritative.
    const auto live = slots.captureLive(bus);
    for (int s : bootScanOrder(profile)) {
        auto* device = bus.peripheral(s);
        Card card;
        if (auto* media = dynamic_cast<MountableMediaCard*>(device)) {
            if (dynamic_cast<LironCard*>(device)) card.kind = Kind::Liron;
            if (dynamic_cast<ProDOSHardDiskCard*>(device)) card.kind = Kind::Hdv;
            if (auto* port = dynamic_cast<SmartPortCard*>(device))
                captureSmartPort(card, *port, state.memory().isIIcRom255());
            card.counts = media->bayCountChoices();
            const int count = std::min(media->bayCount(), MediaPanelPaths::maxBays);
            for (int i = 0; i < count; ++i) {
                auto& bay = card.bays.emplace_back();
                bay.info = media->bayInfo(i);
                if (bay.info.supportsTypeSelect) bay.types = media->bayTypeOptions(i);
            }
        } else if (auto* disk = dynamic_cast<DiskIICard*>(device)) {
            card.kind = Kind::DiskII;
            for (int i = 0; i < DiskIICard::kDriveCount; ++i) {
                auto& info = card.bays.emplace_back().info;
                info.loaded = disk->isDiskLoaded(i);
                info.path = disk->getDiskPath(i);
                info.writeProtected = disk->isFileWriteProtected(i) || !disk->isWriteBackEnabled();
                info.lastError = disk->getLastError(i);
            }
        } else continue;
        card.slot = s;
        card.heading = "Slot " + std::to_string(s) + "  /  " + cardLabelForKey(live.keys[s]);
        if (config.builtInSlots[s]) card.heading += "  (built-in)";
        cards.push_back(std::move(card));
    }
    return cards;
}
} // namespace pom2::mediapanel
