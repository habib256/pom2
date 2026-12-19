// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "DiskSlotClass.h"
#include "StorageCoordinator.h"

namespace pom2 {
class SlotProvisioningCoordinator;
enum class SystemProfile;

namespace mediaboot {
// Borrowed on the UI thread, where the slot topology is stable.
DiskIICard* preferredDiskII(const StorageCoordinator::Topology& topology);

struct MountResult : StorageCoordinator::MediaCommandResult {
    int slot = -1; // -1 is the onboard Sony on a successful //c Plus mount
    int bay = 0;
    bool dedicatedBlock = false;
};

// Library mounts use existing hardware only. Boot requests may provision
// session-only hardware and return the exact device to boot.
MountResult mountHdv(EmulationController&, StorageCoordinator&, Settings&, SystemProfile,
                     const std::string& path);
MountResult prepareBoot(EmulationController&, StorageCoordinator&, SlotProvisioningCoordinator&,
                        Settings&, SystemProfile, DiskSlotClass, const std::string& path);
} // namespace mediaboot
} // namespace pom2
