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

#include "NewDiskette.h"

#include "DiskBuilder.h"
#include "DisketteFile.h"
#include "DiskImage.h"
#include "ProDOSDiskFs.h"

#include <algorithm>
#include <cctype>

namespace pom2 {

std::string createDiskette(DisketteFormat format, const std::string& requested,
                           const std::string& root, std::time_t now, std::string& error)
{
    error.clear();
    if (!requested.empty()) {
        if (format != DisketteFormat::Unformatted) {
            error = "only an unformatted diskette accepts a custom path";
            return {};
        }
        // The file is always a raw 143 360-byte 16-sector image, whatever it
        // is called, so a name that promises another container is a lie the
        // user finds later: another tool rejects the "WOZ", a `.d13` comes
        // up 16-sector, a `.hdv` is routed to the hard-disk card by every
        // classifier (bug hunt 2026-09-16). Only the names that ARE this.
        std::string ext = pom2::utf8(pom2::fsPath(requested).extension());
        for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext != ".dsk" && ext != ".do" && ext != ".po") {
            error = requested + ": a blank diskette is a 16-sector image — name it "
                            ".dsk, .do or .po";
            return {};
        }
    }

    std::vector<uint8_t> bytes;
    const char* prefix = "blank-";
    const char* extension = ".dsk";
    switch (format) {
    case DisketteFormat::Unformatted:
        bytes.resize(DiskImage::kBytesPerImage);
        break;
    case DisketteFormat::Dos33:
        prefix = "dos33-";
        bytes = diskbuild::blankDos33();
        break;
    case DisketteFormat::ProDOS: {
        prefix = "prodos-";
        extension = ".po";
        bytes = prodosfs::ProDOSDisk::format(280, "BLANK", error);
        if (bytes.empty()) return {};
        const auto boot = diskbuild::notBootableSector();
        if (boot.size() > bytes.size()) {
            error = "invalid ProDOS boot sector";
            return {};
        }
        std::copy(boot.begin(), boot.end(), bytes.begin());
        break;
    }
    }
    if (bytes.size() != DiskImage::kBytesPerImage) {
        error = "could not build the disk";
        return {};
    }
    bool exists = false;
    if (!requested.empty())
        return writeNewDisketteFile(requested, bytes, exists, error) ? requested : std::string{};

    std::tm tmv{};
#if defined(_WIN32)
    localtime_s(&tmv, &now);
#else
    localtime_r(&now, &tmv);
#endif
    char stamp[32];
    std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tmv);
    const std::string stem = root + "/" + prefix + stamp;
    for (int n = 0; n < 100; ++n) {
        const auto path = stem + (n ? "-" + std::to_string(n) : "") + extension;
        if (writeNewDisketteFile(path, bytes, exists, error)) return path;
        if (!exists) return {};
    }
    error = "could not find a free name in " + root;
    return {};
}

} // namespace pom2
