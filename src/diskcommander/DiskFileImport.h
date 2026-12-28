// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "MediaAutosave.h"
#include "HostFileImport.h"
#include "ProDOSDiskFs.h"
#include "Dos33DiskFs.h"
#include "CpmDiskFs.h"
#include "PartitionTable.h"
#include <functional>
#include <optional>

namespace pom2 {

struct DiskFileImport {
    /// Set before staging: the volume is this part of the file, a ProDOS
    /// partition. `image` and `previous` are then those bytes alone, and the
    /// commit writes a copy of the file with them changed, then puts it in
    /// place, so that a disk larger than memory is never half written.
    std::optional<VolumePlace> place;
    std::string imagePath;
    std::string guestPath;
    std::string note;
    std::vector<uint8_t> image, previous;
    MediaFileStamp original;
    bool replacesFile = false;

    static bool supports(const std::string& path);
    bool prepare(const std::string& path, const std::string& filesystem,
                 const std::string& directory, const std::string& hostFile, std::string& error);
    // Stage a whole selection against one image stamp. No writes until commit.
    static bool fromHost(const std::string& path, const std::string& hostFile,
                         ImportedFile& file, std::string& error);
    bool prepareFiles(const std::string& path, const std::string& filesystem,
                      const std::string& directory, std::vector<ImportedFile> files, std::string& error,
                      bool nativeText = false);
    bool prepareDirectory(const std::string& path, const std::string& directory,
                          const std::string& name, std::string& error);
    std::vector<std::string> replacements;
    std::vector<std::string> destinations;
    using Edit = std::function<bool(prodosfs::ProDOSDisk*, dos33fs::Dos33Disk*, std::string&)>;
    bool stage(const std::string& path, const std::string& filesystem, const Edit& edit, std::string& error);
    /// A CP/M or Pascal volume (FlatVolume.h), whole, in ProDOS block order:
    /// `after` for the `before` the panel shows. Refused when the image file no
    /// longer holds `before`. `order`: the sector order the volume was found
    /// in, when it is known; else the one that gives `before`.
    bool stageBlocks(const std::string& path, const std::vector<uint8_t>& before,
                     const std::vector<uint8_t>& after, std::optional<cpmfs::SectorOrder> order,
                     std::string& error);
    bool commit(bool replace, std::string& error) const;
    /// What undoes a committed change.
    DiskFileImport inverse() const;
    /// The file now holds what was committed.
    bool saved() const;
    /// The bytes at `place` in the file are `bytes`.
    static bool placeHolds(const std::string& path, const VolumePlace& place, const std::vector<uint8_t>& bytes);

private:
    /// The file, checked for writing and stamped: `source`, imagePath,
    /// target_ and original.
    bool openTarget(const std::string& path, std::vector<uint8_t>& source, std::string& error);
    bool prepareChange(const std::string& path, const std::string& filesystem,
                       const std::string& directory, std::vector<ImportedFile> files,
                       std::string& error, bool nativeText, const std::string& newDirectory, const Edit& edit = {});
    bool openPlace(const std::string& path, std::vector<uint8_t>& source, std::string& error);
    bool commitPlace(const std::filesystem::path& temp, std::string& error) const;
    std::filesystem::path target_;
};

} // namespace pom2
