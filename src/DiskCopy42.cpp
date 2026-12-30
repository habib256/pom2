// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DiskCopy42.h"

namespace pom2::diskcopy42 {
namespace {

uint32_t be32(const uint8_t* p)
{
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

// [B] File Type Note $E0/$0005: offsets in the 84-byte header.
constexpr std::size_t kName = 0;          // Pascal string, 64 bytes
constexpr std::size_t kDataSize = 64;
constexpr std::size_t kTagSize = 68;
constexpr std::size_t kDataChecksum = 72;
constexpr std::size_t kTagChecksum = 76;
constexpr std::size_t kDiskFormat = 80;   // 0 400K, 1 800K, 2 720K, 3 1440K
constexpr std::size_t kFormatByte = 81;   // $12 / $22 / $24
constexpr std::size_t kPrivate = 82;      // $0100: "this is a DiskCopy 4.2 image"

} // namespace

bool hasDiskCopy42Header(const std::vector<uint8_t>& b)
{
    if (b.size() < kHeaderBytes || b[kPrivate] != 0x01 || b[kPrivate + 1] != 0x00 || b[kName] > 63)
        return false;
    // [B] Apple FTN $E0/$0005, offsets +064, +068 and +080. A GCR tag
    // describes one 512-byte block. MFM media have no tags.
    constexpr uint32_t capacities[] = {409600, 819200, 737280, 1474560};
    const uint8_t format = b[kDiskFormat];
    const uint32_t data = be32(b.data() + kDataSize), tags = be32(b.data() + kTagSize);
    return format < 4 && data == capacities[format] &&
           (tags == 0 || (format < 2 && tags == (data / 512) * 12));
}

bool looksLikeDiskCopy42(const std::vector<uint8_t>& b)
{
    return hasDiskCopy42Header(b) &&
           b.size() == kHeaderBytes + be32(b.data() + kDataSize) + be32(b.data() + kTagSize);
}

std::string diskName(const std::vector<uint8_t>& b)
{
    if (b.size() < kHeaderBytes || b[kName] > 63) return {};
    return std::string(reinterpret_cast<const char*>(b.data() + kName + 1), b[kName]);
}

int diskFormat(const std::vector<uint8_t>& b)
{
    return b.size() >= kHeaderBytes ? b[kDiskFormat] : -1;
}

int formatByte(const std::vector<uint8_t>& b)
{
    return b.size() >= kHeaderBytes ? b[kFormatByte] : -1;
}

uint32_t checksum(const uint8_t* data, std::size_t size)
{
    uint32_t sum = 0;
    for (std::size_t i = 0; i + 1 < size; i += 2) {
        sum += (uint32_t(data[i]) << 8) | data[i + 1];
        sum = (sum >> 1) | (sum << 31);
    }
    return sum;
}

bool unwrap(const std::vector<uint8_t>& b, std::vector<uint8_t>& blocks, std::string& error)
{
    if (!looksLikeDiskCopy42(b)) {
        error = "not a DiskCopy 4.2 image";
        return false;
    }
    const uint32_t dataSize = be32(b.data() + kDataSize), tagSize = be32(b.data() + kTagSize);
    const uint8_t* data = b.data() + kHeaderBytes;
    if (checksum(data, dataSize) != be32(b.data() + kDataChecksum)) {
        error = "the DiskCopy image's sectors fail their checksum";
        return false;
    }
    // [B] Apple FTN $E0/$0005 (May 1992), tagChecksum (+076): "Checksum of
    //     all the tag data on the disk. If there is no tag data, this should
    //     be zero." (text: nulib2 library copy, FTN.e00005.htm)
    // [D] CiderPress2 DiskArc/Disk/DiskCopy-notes.md @ b8ab722699: "the first 12 bytes of
    //     the tag data are not included in the checksum [...] Some experiments
    //     with old disk images confirmed this behavior" (images not named);
    //     dc42tools dc42cksm.c and DiscFerret's notes agree. The two readings
    //     differ only for non-zero tags in block 0, and POM2 drops the tags:
    //     either sum is taken.
    const uint32_t tagSum = tagSize > 12 ? checksum(data + dataSize + 12, tagSize - 12) : 0;
    const uint32_t stored = be32(b.data() + kTagChecksum);
    if (tagSum != stored && checksum(data + dataSize, tagSize) != stored) {
        error = "the DiskCopy image's tags fail their checksum";
        return false;
    }
    blocks.assign(data, data + dataSize);
    return true;
}

} // namespace pom2::diskcopy42
