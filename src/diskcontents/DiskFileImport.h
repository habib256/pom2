// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "MediaAutosave.h"

namespace pom2 {

struct DiskFileImport {
    std::string imagePath;
    std::string guestPath;
    std::string note;
    std::vector<uint8_t> image;
    MediaFileStamp original;
    bool replacesFile = false;

    static bool supports(const std::string& path);
    bool prepare(const std::string& path, const std::string& filesystem,
                 const std::string& directory, const std::string& hostFile, std::string& error);
    bool commit(bool replace, std::string& error) const;

private:
    std::filesystem::path target_;
};

} // namespace pom2
