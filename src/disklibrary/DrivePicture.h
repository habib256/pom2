// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace pom2 {
enum class DrivePictureKind { DiskII, Floppy35, HardDisk, Generic };
struct DrivePicture {
    DrivePictureKind kind = DrivePictureKind::Generic;
    int slot = -1, bay = 0;
    std::string label, path;
    bool loaded = false, busy = false;
    bool writeProtected = false;
    unsigned int texture = 0;
    float pictureAspect = 0.62f;
    /// The disks of the archive the loaded one came from (MediaSource's
    /// mediaSetOf), itself included, with the names to show; empty or one
    /// entry when there is nothing to change to.
    std::vector<std::string> diskSet, diskSetNames;
    uint32_t lastUseAge = std::numeric_limits<uint32_t>::max();
};
}
