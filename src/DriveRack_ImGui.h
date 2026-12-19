// POM2 — GPL-3.0-or-later
#ifndef POM2_DRIVE_RACK_IMGUI_H
#define POM2_DRIVE_RACK_IMGUI_H

#include "disklibrary/DrivePicture.h"
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace pom2 {
// Value-only renderer: no machine access, file I/O or texture ownership.
struct DriveRackAction {
    enum class Type { Eject, ToggleWrite, Insert, Mount, Swap };
    Type type;
    std::size_t driveIndex;
    std::string path;
};
struct DriveRackHit {
    DrivePicture drive;
    float x0, y0, x1, y1;
};
struct DriveRackResult {
    bool manage = false;
    std::vector<DriveRackHit> hits;
    std::vector<DriveRackAction> actions;
};
DriveRackResult renderDriveRack(bool& open, const std::vector<DrivePicture>& drives);
} // namespace pom2
#endif
