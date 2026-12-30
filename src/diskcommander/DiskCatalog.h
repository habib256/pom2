// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "Dos33DiskFs.h"
#include "ProDOSDiskFs.h"

#include "CpmDiskFs.h"
#include "LegacyCatalog.h"
#include "ArchiveCatalog.h"
#include "PartitionTable.h"
#include <atomic>
#include <map>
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
        bool disk = false;      // a ShrinkIt disk record: a disk image in ProDOS order
        std::string note{};     // an archive's word on it (squeezed, CRC differs, ...)
        uint32_t ordinal = 0;
        uint16_t blocks = 0, created = 0, creationTime = 0, modified = 0, modificationTime = 0;
        uint8_t storage = 0;
        bool boot = false;
        bool hostFile = false;  // ArchiveCatalog::Member's
    };
    enum class Change { Added, Removed, Modified };
    struct Difference { Change kind; std::string path; std::string reason; };

    static bool supportsPath(const std::string& path);
    /// `cancelled` (CatalogOpenJob): looked at once the file is read, before
    /// the decode; set, the open fails with "Cancelled".
    bool open(const std::string& path, std::string& error, const std::atomic<bool>* cancelled = nullptr);
    /// A disk image or an archive held in memory (a file of another catalog);
    /// `name` gives the extension that picks the sector order.
    bool openNested(std::vector<uint8_t> bytes, const std::string& name, std::string& error);
    /// A file that may itself be opened as a catalog: a disk record, a name
    /// a disk image or archive would have, an archive's ProDOS type.
    bool canOpen(const File& file) const;
    /// What a file's bytes say when its name and type do not: an archive
    /// (a ShrinkIt archive filed as a DOS 3.3 binary, a BinSCII text).
    static bool looksLikeContainer(const std::vector<uint8_t>& bytes);
    /// Its bytes and the name to open them under (openNested): a file
    /// canOpen accepts, or one whose bytes looksLikeContainer.
    bool readForOpening(const File& file, std::vector<uint8_t>& bytes, std::string& name,
                        std::string& error) const;
    /// ProDOS names and types: a ProDOS volume, or an archive's members.
    bool prodosTyped(const File& file) const;
    /// Walked by directory, as a ProDOS volume is.
    bool hierarchical(const File& file) const;
    const std::vector<File>& files() const { return files_; }
    const std::string& volume() const { return volume_; }
    /// What a filesystem of this catalog says before any write: a CP/M
    /// directory that reads the same in two sector orders (CpmDisk::
    /// ambiguityNote), whose writes are refused, or files CP/M does not see
    /// (strandedNote); what makes it readOnly; and the sectors of a nibble or WOZ image that could not
    /// be read. Empty when nothing is said.
    std::string warning() const;
    /// Sectors of a nibble, WOZ or MOOF image that did not verify. The files that
    /// need one are listed and not readable; the disk has no whole image.
    std::size_t missingSectors() const { return missing_; }
    /// Files that read, on something no write may go back to: a volume found in
    /// a damaged or odd-sized image, inside an archive, a list of partitions.
    bool readOnly() const { return readOnly_; }
    /// Where this volume lies in the host file, when it is one partition of a
    /// disk there: writes go to those bytes and to nothing else.
    const std::optional<VolumePlace>& place() const { return place_; }
    /// The same for a partition of this catalog, once read into `inner`
    /// (openNested), which may then be written.
    bool isAt(const File& partition, const VolumePlace& place) const;
    void placeInside(const File& partition, DiskCatalog& inner) const;
    size_t viewCount() const { return views_.size(); }
    const std::string& viewName(size_t index) const { return views_[index].format; }
    bool usesDosTypes(const File& file) const {
        return std::holds_alternative<dos33fs::Dos33Disk>(views_[file.view].disk);
    }
    const std::string& filesystem(const File& file) const { return views_[file.view].format; }
    std::string freeSpace(size_t index) const;
    const prodosfs::ProDOSDisk* proDisk() const {
        return views_.size() == 1 ? std::get_if<prodosfs::ProDOSDisk>(&views_[0].disk) : nullptr;
    }
    const dos33fs::Dos33Disk* dosDisk() const {
        return views_.size() == 1 ? std::get_if<dos33fs::Dos33Disk>(&views_[0].disk) : nullptr;
    }
    const cpmfs::CpmDisk* cpmDisk() const {
        return views_.size()==1 ? std::get_if<cpmfs::CpmDisk>(&views_[0].disk) : nullptr;
    }
    const LegacyCatalog* legacyDisk() const {
        return views_.size()==1 ? std::get_if<LegacyCatalog>(&views_[0].disk) : nullptr;
    }
    const std::vector<uint8_t>* prodosBlocks() const;
    bool read(const std::string& path, std::vector<uint8_t>& bytes, std::string& error) const;
    bool readDosRecords(const File& file,std::vector<uint8_t>& bytes,std::string& error) const;
    bool compare(const DiskCatalog& after, std::vector<Difference>& changes, std::string& error) const;

private:
    /// `budget`: the bytes the archives met on the way down may still
    /// expand to, all levels together (a chain of one-disk .sdk archives
    /// used to hold 64 MiB a level, five levels deep).
    /// `decoded`: the image is a disk's sectors read from a nibble, WOZ or
    /// MOOF image, in the order `ext` stands for; `present`: which verified.
    struct Decoded { std::vector<bool> present; std::string ext; };
    bool openBytes(std::vector<uint8_t> image, const std::string& path, std::string& error, int depth = 0,
                   std::size_t budget = kExpandBudget, const Decoded* decoded = nullptr);
    /// The same with some sectors missing: what does not depend on them.
    bool openIncomplete(std::vector<uint8_t> image, const Decoded& decoded, const std::string& path,
                        std::string& error);
    /// The one volume of a partitioned disk, or a catalog of its partitions.
    bool openPartitions(PartitionedDisk disk, const std::string& path, std::string& error, int depth,
                        std::size_t budget);
    /// A 140 or 800 KB image some bytes short or long.
    bool openOddSize(const std::vector<uint8_t>& image, const std::string& ext, const std::string& path,
                     std::string& error);
    static constexpr std::size_t kExpandBudget = std::size_t{64} << 20;
    using Disk = std::variant<prodosfs::ProDOSDisk, dos33fs::Dos33Disk, cpmfs::CpmDisk, LegacyCatalog,
                              ArchiveCatalog, PartitionedDisk>;
    // `byName`: an archive member's or a legacy entry's index by the name a
    // read asks for (the first of a repeated name). A linear search per read
    // made every all-files action quadratic: Verify on 16 000 members took
    // seconds (bug hunt 2026-12-22).
    struct View { std::string format; Disk disk; std::map<std::string, std::size_t> byName{}; };
    std::vector<View> views_;
    std::string volume_;
    std::vector<File> files_;
    std::size_t sectors_ = 0, missing_ = 0;   // of a nibble, WOZ or MOOF image
    std::optional<VolumePlace> place_;
    std::string note_;                        // for warning()
    bool readOnly_ = false;
    bool opened_ = false;
};

}
