// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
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
// Reading only. Each partition is one entry of a catalog (PartitionedDisk),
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

struct PartitionedDisk {
    PartitionTable table;
    std::string file;                                    // read there on demand...
    std::shared_ptr<const std::vector<uint8_t>> memory;  // ...or here
    uint64_t offset = 0;                                 // of block 0 (a 2IMG header)

    bool open(uint64_t bytes);   // finds the partitions: `file` or `memory` set
    bool read(uint64_t at, std::size_t bytes, uint8_t* out) const;
    bool volume(std::size_t index, std::vector<uint8_t>& blocks, std::string& error) const;
};

} // namespace pom2
