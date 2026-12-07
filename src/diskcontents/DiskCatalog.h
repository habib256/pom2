// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "Dos33DiskFs.h"
#include "ProDOSDiskFs.h"

#include <variant>

namespace pom2 {

class DiskCatalog {
public:
    struct File {
        std::string path;
        uint32_t size = 0;
        uint16_t aux = 0;
        uint8_t type = 0;
        uint8_t access = 0;
        bool directory = false;
    };
    enum class Change { Added, Removed, Modified };
    struct Difference { Change kind; std::string path; std::string reason; };

    static bool supportsPath(const std::string& path);
    bool open(const std::string& path, std::string& error);
    const std::vector<File>& files() const { return files_; }
    const std::string& volume() const { return volume_; }
    bool isProDOS() const { return opened_ && std::holds_alternative<prodosfs::ProDOSDisk>(disk_); }
    const std::vector<uint8_t>* prodosBlocks() const;
    bool read(const std::string& path, std::vector<uint8_t>& bytes, std::string& error) const;
    bool compare(const DiskCatalog& after, std::vector<Difference>& changes, std::string& error) const;

private:
    std::variant<prodosfs::ProDOSDisk, dos33fs::Dos33Disk> disk_;
    std::string volume_;
    std::vector<File> files_;
    bool opened_ = false;
};

}
