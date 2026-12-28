// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Dos33DiskFs.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace pom2::dos33fs {

/// A file DOS deleted: its catalog entry stays, with the track of its first
/// track/sector list moved to the last byte of the name (Dos33DiskFs.h). The
/// 30th character of a name is lost with it.
struct DeletedFile {
    FileInfo info;
    int track = 0, sector = 0;      // of the first track/sector list
    int found = 0;                  // sectors reached
    bool reused = false;            // some of them hold something else now
    bool doubtful = false;          // another deleted file reaches one of them too
    std::vector<uint8_t> entry;     // the catalog entry with its track put back
};

/// What every sector of a DOS disk holds, by its catalog, against what the
/// free-sector map of the VTOC says.
struct DiskSurvey {
    enum class Use : uint8_t { Free, Unclaimed, Boot, Vtoc, Catalog, List, Data };

    explicit DiskSurvey(const Dos33Disk& disk);
    DiskSurvey() = default;

    int tracks = 0, sectors = 0;
    std::vector<Use> use;               // track * sectors + sector
    std::vector<int> owner;             // index in files, or -1
    std::vector<bool> markedFree;       // what the VTOC says
    std::vector<std::string> files;
    std::vector<std::string> problems;  // one line each, in words
    int unclaimed = 0;                  // used in the map, claimed by nothing
    int exposed = 0;                    // free in the map, but in use
    bool complete = false;              // every file and the catalog read

    static const char* name(Use use);
    std::string describe(std::size_t index) const;
    /// How many sectors of file `index` were reached.
    int sectorsOf(int index) const;

    /// Corrects the free-sector map in `disk`: what is in use is marked used,
    /// and with `freeUnclaimed` what nothing claims is freed. The second is
    /// refused while a file is damaged. Files are never touched.
    static bool repairMap(Dos33Disk& disk, bool freeUnclaimed, std::string& error);

    static std::vector<DeletedFile> deletedFiles(const Dos33Disk& disk);
    /// The sectors of a deleted file, one after the other (Dos33Disk::readFile).
    static bool readDeleted(const Dos33Disk& disk, const DeletedFile& file, std::vector<uint8_t>& raw,
                            std::string& error);
    /// The disk's sectors in DOS order, track by track.
    static std::vector<uint8_t> dosOrder(const Dos33Disk& disk);
};

} // namespace pom2::dos33fs
