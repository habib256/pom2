// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "Dos33DiskFs.h"
#include "ProDOSDiskFs.h"

#include "CpmDiskFs.h"
#include "LegacyCatalog.h"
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
        size_t view = 0;
        bool readable = true;
    };
    enum class Change { Added, Removed, Modified };
    struct Difference { Change kind; std::string path; std::string reason; };

    static bool supportsPath(const std::string& path);
    bool open(const std::string& path, std::string& error);
    const std::vector<File>& files() const { return files_; }
    const std::string& volume() const { return volume_; }
    size_t viewCount() const { return views_.size(); }
    const std::string& viewName(size_t index) const { return views_[index].format; }
    bool usesDosTypes(const File& file) const {
        return std::holds_alternative<dos33fs::Dos33Disk>(views_[file.view].disk);
    }
    const std::string& filesystem(const File& file) const { return views_[file.view].format; }
    const std::vector<uint8_t>* prodosBlocks() const;
    bool read(const std::string& path, std::vector<uint8_t>& bytes, std::string& error) const;
    bool readDosRecords(const File& file,std::vector<uint8_t>& bytes,std::string& error) const;
    bool compare(const DiskCatalog& after, std::vector<Difference>& changes, std::string& error) const;

private:
    bool openBytes(std::vector<uint8_t> image, const std::string& path, std::string& error);
    using Disk = std::variant<prodosfs::ProDOSDisk, dos33fs::Dos33Disk, cpmfs::CpmDisk, LegacyCatalog>;
    struct View { std::string format; Disk disk; };
    std::vector<View> views_;
    std::string volume_;
    std::vector<File> files_;
    bool opened_ = false;
};

}
