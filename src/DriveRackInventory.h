// POM2 — GPL-3.0-or-later
#pragma once

#include "disklibrary/DrivePicture.h"
#include <vector>

class EmulationController;

namespace pom2 {
class StorageCoordinator;
struct MediaBayInfo;
enum class SystemProfile;

DrivePictureKind rackBayKind(const MediaBayInfo& info);

// Snapshot only. No artwork, archive lookups or retained device pointers.
std::vector<DrivePicture> captureDriveRack(EmulationController& controller,
                                           StorageCoordinator& storage,
                                           SystemProfile profile, bool measureUsage = false);
} // namespace pom2
