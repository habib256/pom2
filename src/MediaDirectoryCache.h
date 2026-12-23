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

#include <initializer_list>
#include <map>
#include <string>
#include <vector>

namespace pom2 {

class MediaDirectoryCache {
public:
    using Names = std::initializer_list<const char*>;
    struct Entry { std::string name, path; };
    struct Listing {
        std::string dir;
        std::vector<Entry> entries;
        double stamp = -1e9;
    };
    static constexpr double rescanSeconds = 2.0;

    // Each picker owns a stable key and searches the first existing directory.
    // Extensions are given in lower case and match a file's in any case.
    const Listing& listing(double now, const std::string& key, Names roots,
                           Names extensions, bool recursive);
    // The same for disk images: `extensionsCsv` is one of DiskSlotClass.h's
    // pom2::image_files lists, shared with the Browse filters.
    const Listing& images(double now, const std::string& key, Names roots,
                          const char* extensionsCsv, bool recursive);
    // Sony images can also live in the Disk II library. Skip empty roots.
    const Listing& disk35(double now, Names roots);

private:
    std::map<std::string, Listing> listings_;
    Listing sony_;
};

} // namespace pom2
