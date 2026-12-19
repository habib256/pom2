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

#pragma once

#include "FloppyEmuDevice.h"
#include "MediaDirectoryCache.h"

#include <string>
#include <vector>

namespace pom2 {

/// Keep the visible rows and the selection on the same directory snapshot.
class FloppyBrowserCache {
public:
    struct Snapshot {
        std::vector<FloppyEmuDevice::Entry> listing;
        FloppyEmuDevice::Favorites fav;
    };

    const Snapshot& read(const FloppyEmuDevice& device, double now)
    {
        if (!valid_ || root_ != device.sdRoot() || dir_ != device.currentDir() ||
            mode_ != device.mode() || now < stamp_ ||
            now - stamp_ >= MediaDirectoryCache::rescanSeconds) {
            valid_ = false;
            snapshot_ = {device.listing(), device.favorites()};
            root_ = device.sdRoot();
            dir_ = device.currentDir();
            mode_ = device.mode();
            stamp_ = now;
            valid_ = true;
        }
        return snapshot_;
    }

    void invalidate() { valid_ = false; }

private:
    Snapshot snapshot_;
    std::string root_, dir_;
    FloppyEmuMode mode_{};
    double stamp_ = 0;
    bool valid_ = false;
};

} // namespace pom2
