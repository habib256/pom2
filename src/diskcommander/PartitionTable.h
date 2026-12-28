// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace pom2 {

// The volumes of a hard disk or CompactFlash image that holds several:
//
//   Apple partition map   SCSI disks (Apple's cards write one, and so do Macs)
//   MicroDrive            block 0, up to 16 partitions
//   FocusDrive            block 0, names in blocks 1 and 2, up to 30
//   CFFA                  no map at all: a volume every 32 MB
//
// [C] Measured 2026-12-28 on two disks not made here: ReactiveMicro's
// "2021-02-07 - 512MB CF Card" for the MicroDrive/Turbo (4 partitions, the last
// one blank), and Apple's "Phil and Dave's Excellent CD" of 1989 (Apple map,
// ProDOS + HFS; the ProDOS partition has the SHA-1 archive.org publishes for it,
// d554cbb377aa77e0c8d289bbc7e53cae1855a13b).
// [F] FocusDrive and CFFA: no image of a real card tried yet.
//
// Each partition is one entry of a catalog (PartitionedDisk),
// opened like a disk image inside another; none is kept in memory, so the size
// of the whole disk does not matter.
struct PartitionTable {
    /// `bytes` at `offset` from the start of the disk.
    using Reader = std::function<bool(uint64_t offset, std::size_t bytes, uint8_t* out)>;
    struct Partition {
        std::string name;
        uint64_t start = 0, blocks = 0;
        bool prodos = false;        // a ProDOS volume header is there
        std::string note;           // why it is not opened
    };
    std::string scheme;
    std::vector<Partition> partitions;

    /// False when the disk is a single volume, or nothing known.
    static bool find(const Reader& read, uint64_t totalBlocks, PartitionTable& out);
};

/// A volume's bytes inside a host file.
struct VolumePlace {
    uint64_t at = 0;
    std::size_t bytes = 0;
    bool operator==(const VolumePlace& o) const { return at == o.at && bytes == o.bytes; }
};

struct PartitionedDisk {
    PartitionTable table;
    std::string file;                                    // read there on demand...
    std::shared_ptr<const std::vector<uint8_t>> memory;  // ...or here
    uint64_t offset = 0;                                 // of block 0 (a 2IMG header)
    // Block 0 in the host file, when the disk is that file's own bytes and may
    // be written: not one unpacked from an archive, nor a locked 2IMG.
    std::optional<uint64_t> home;

    bool open(uint64_t bytes);   // finds the partitions: `file` or `memory` set
    bool read(uint64_t at, std::size_t bytes, uint8_t* out) const;
    bool volume(std::size_t index, std::vector<uint8_t>& blocks, std::string& error) const;
    /// Where volume() read those `bytes` in the host file.
    std::optional<VolumePlace> place(std::size_t index, std::size_t bytes) const;
};

} // namespace pom2
