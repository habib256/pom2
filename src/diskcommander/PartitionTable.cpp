// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "PartitionTable.h"
#include "Utf8Path.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <fstream>

namespace pom2 {
namespace {

constexpr uint64_t kBlock = 512;
// The 65536-block stride of a card's partitions (cffa() below). [B] A ProDOS
// volume itself holds 65535 at most: Technical Reference Manual § B.2.2.
constexpr uint64_t kMaxVolume = 65536;
using Block = std::array<uint8_t, kBlock>;
using Partition = PartitionTable::Partition;

uint32_t le32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }
uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

std::string label(const uint8_t* p, std::size_t length)
{
    std::string s;
    for (std::size_t i = 0; i < length && p[i]; ++i)
        s += p[i] >= 0x20 && p[i] < 0x7F && p[i] != '/' ? char(p[i]) : '_';
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

struct Finder {
    const PartitionTable::Reader& read;
    uint64_t total;
    PartitionTable result{};

    bool block(uint64_t n, Block& out) const { return n < total && read(n * kBlock, kBlock, out.data()); }

    /// What the partition holds, from the block where both ProDOS and HFS
    /// keep their header. `extent`: the blocks that volume takes, 0 if unknown.
    void probe(Partition& p, uint64_t& extent) const
    {
        extent = 0;
        Block b;
        if (p.start >= total) { p.note = "This partition lies past the end of the image."; return; }
        if (!block(p.start + 2, b)) { p.note = "This partition is cut short."; return; }
        const uint8_t* h = b.data() + 4;
        if (h[0] >> 4 == 0xF && (h[0] & 15) && h[0x1F] == 0x27 && h[0x20] == 0x0D && !b[0] && !b[1]) {
            extent = h[0x25] | h[0x26] << 8;
            p.prodos = extent > 2;
            p.name = label(h + 1, h[0] & 15);
            if (!p.prodos) p.note = "Its ProDOS header is damaged.";
            else if (p.start + extent > total) { p.prodos = false; p.note = "This ProDOS volume is cut short by the end of the image."; }
            return;
        }
        // [B] Inside Macintosh: Files, ch. 2, "Master Directory Blocks" (Apple's
        // HTML edition): signature, count and size of allocation blocks, first
        // one, all big-endian; the copy of this header is the next-to-last
        // block, hence the + 2.
        if (b[0] == 0x42 && b[1] == 0x44) {
            extent = (b[0x1C] << 8 | b[0x1D]) + uint64_t(b[0x12] << 8 | b[0x13]) * (be32(&b[0x14]) / kBlock) + 2;
            const auto name = label(&b[0x25], std::min<std::size_t>(b[0x24], 27));
            if (!name.empty()) p.name = name;
            p.note = "A Macintosh HFS volume: POM2 does not read it.";
            return;
        }
        p.note = "No ProDOS volume here: empty, or a filesystem POM2 does not know.";
    }

    void add(std::string name, uint64_t start, uint64_t blocks)
    {
        Partition p;
        p.name = std::move(name);
        p.start = start;
        p.blocks = blocks;
        uint64_t extent = 0;
        probe(p, extent);
        if (p.prodos && extent > blocks) { p.prodos = false; p.note = "Its ProDOS volume is larger than the partition."; }
        result.partitions.push_back(std::move(p));
    }

    // [B] Inside Macintosh: Devices, ch. 3, "Partition Map Entry Record" (Apple's
    // HTML edition): one entry a block from block 1, big-endian. [D] CiderPress
    // II @ 3134148d, DiskArc/Multi/APM-notes.md: the same.
    bool applePartitionMap()
    {
        Block b;
        if (!block(1, b) || b[0] != 'P' || b[1] != 'M') return false;
        const uint32_t entries = be32(&b[4]);
        if (!entries || entries > 256) return false;
        for (uint32_t i = 1; i <= entries; ++i) {
            if (!block(i, b) || b[0] != 'P' || b[1] != 'M') break;
            auto type = label(&b[0x30], 32);
            for (char& c : type) c = char(std::tolower(static_cast<unsigned char>(c)));
            // The map itself, drivers and free space hold no volume.
            if (type == "apple_partition_map" || type.rfind("apple_driver", 0) == 0 ||
                type.rfind("apple_patch", 0) == 0 || type == "apple_free" || type == "apple_scratch" ||
                type == "apple_void") continue;
            add(label(&b[0x10], 32), be32(&b[8]), be32(&b[12]));
        }
        result.scheme = "Apple partition map";
        return !result.partitions.empty();
    }

    // [D] CiderPress II @ 3134148d, DiskArc/Multi/MicroDrive-notes.md (reverse
    // engineered, with notes from the card's designer). Little-endian; the high
    // byte of a size is not part of it.
    bool microDrive()
    {
        Block b;
        if (!block(0, b) || b[0] != 0xCA || b[1] != 0xCC) return false;
        for (int half = 0; half < 2; ++half)
            for (int i = 0; i < std::min<int>(b[0x0C + half], 8); ++i) {
                const uint8_t* start = &b[0x20 + half * 0x60 + i * 4];
                const uint32_t blocks = le32(start + 0x20) & 0xFFFFFF;
                if (le32(start) && blocks) add({}, le32(start), blocks);
            }
        result.scheme = "MicroDrive";
        return !result.partitions.empty();
    }

    // [D] CiderPress II @ 3134148d, DiskArc/Multi/FocusDrive-notes.md (reverse
    // engineered): entries of 16 bytes from $20, names of 32 from block 1 + $20.
    bool focusDrive()
    {
        Block b, names[2];
        if (!block(0, b) || std::memcmp(b.data(), "Parsons Engin.", 14) || !block(1, names[0]) ||
            !block(2, names[1])) return false;
        for (int i = 0; i < std::min<int>(b[15], 30); ++i) {
            const uint8_t* e = &b[0x20 + i * 16];
            const int at = (i + 1) * 32;
            if (le32(e + 4)) add(label(&names[at / 512][at % 512], 32), le32(e), le32(e + 4));
        }
        result.scheme = "FocusDrive";
        return !result.partitions.empty();
    }

    // [B] CFFA Manual 2.11, firmware listing p. 65 (Block2LBA, text layer: the
    // drive number is the high 16 bits of the block address, so a volume every
    // 65536 blocks) and Table 7 p. 34 (13 at most); nothing on the disk says so.
    // Not handled: a card set to start past block 0 (BlockOffsetDev0).
    // [D] CiderPress II @ 3134148d, DiskArc/Multi/CFFA-notes.md: with the GS/OS
    // driver, the fifth may take 1 GB and a sixth starts after it.
    bool cffa()
    {
        if (total <= kMaxVolume) return false;
        uint64_t next = 0;   // the end of the last volume found: nothing starts inside it
        bool any = false;
        const auto look = [&](uint64_t start) {
            if (start < next || start >= total) return;
            Partition p;
            p.start = start;
            uint64_t extent = 0;
            probe(p, extent);
            if (!extent) return;
            p.blocks = std::min(std::max(extent, kMaxVolume), total - start);
            next = start + extent;
            any = any || p.prodos;
            result.partitions.push_back(std::move(p));
        };
        for (uint64_t i = 0; i < 13; ++i) look(i * kMaxVolume);
        look(4 * kMaxVolume + (uint64_t{1} << 21));
        result.scheme = "volumes of 32 MB";
        return any;
    }
};

} // namespace

bool PartitionTable::find(const Reader& read, uint64_t totalBlocks, PartitionTable& out)
{
    for (const auto scheme : {&Finder::microDrive, &Finder::focusDrive, &Finder::applePartitionMap, &Finder::cffa}) {
        Finder finder{read, totalBlocks};
        // A volume that starts at block 0 has its directory in block 2, where an
        // Apple map has an entry or nothing: a leftover signature is no map.
        Partition whole;
        uint64_t extent = 0;
        if (scheme != &Finder::cffa) {
            finder.probe(whole, extent);
            if (extent) continue;
        }
        if (!(finder.*scheme)()) continue;
        out = std::move(finder.result);
        for (std::size_t i = 0; i < out.partitions.size(); ++i) {
            auto& name = out.partitions[i].name;
            name = std::to_string(i + 1) + (name.empty() ? "" : " " + name);
        }
        return true;
    }
    return false;
}

bool PartitionedDisk::read(uint64_t at, std::size_t bytes, uint8_t* out) const
{
    at += offset;
    if (memory) {
        if (at > memory->size() || bytes > memory->size() - at) return false;
        std::copy_n(memory->begin() + std::ptrdiff_t(at), bytes, out);
        return true;
    }
    std::ifstream in(fsPath(file), std::ios::binary);
    return in.seekg(std::streamoff(at)) &&
           in.read(reinterpret_cast<char*>(out), std::streamsize(bytes));
}

bool PartitionedDisk::open(uint64_t bytes)
{
    return bytes > offset &&
        PartitionTable::find([this](uint64_t at, std::size_t n, uint8_t* out) { return read(at, n, out); },
                             (bytes - offset) / kBlock, table);
}

bool PartitionedDisk::volume(std::size_t index, std::vector<uint8_t>& blocks, std::string& error) const
{
    if (index >= table.partitions.size() || !table.partitions[index].prodos) {
        error = "This partition holds no ProDOS volume";
        return false;
    }
    const auto& p = table.partitions[index];
    // The volume's own length: a partition may be larger, or run past the end
    // of an image cut at its last volume.
    uint8_t count[2];
    if (!read((p.start + 2) * kBlock + 0x29, 2, count)) { error = "The image could not be read"; return false; }
    blocks.assign(std::size_t(count[0] | count[1] << 8) * kBlock, 0);
    if (blocks.empty() || !read(p.start * kBlock, blocks.size(), blocks.data())) {
        error = "The image could not be read";
        return false;
    }
    error.clear();
    return true;
}

std::optional<VolumePlace> PartitionedDisk::place(std::size_t index, std::size_t bytes) const
{
    if (!home || index >= table.partitions.size() || !table.partitions[index].prodos) return std::nullopt;
    return VolumePlace{*home + table.partitions[index].start * kBlock, bytes};
}

} // namespace pom2
