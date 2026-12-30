// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {

// An archive seen as a volume: ShrinkIt (NuFxArchive.h, .bxy and .sea
// wrappers included), Binary II (BinaryII.h), AppleSingle (AppleSingle.h)
// or BinSCII text (BinSCII.h; a file missing segments is listed, unreadable),
// and the host's own zip, gzip (ZipMember.h) and 7z (SevenZipArchive.h; a
// member that does not unpack is listed, unreadable).
// Every member is decoded when the archive is opened, so a read is a copy.
// Paths are '/'-separated; a directory the archive only implies by a path is
// added, so the catalog can be walked like a ProDOS volume. A ShrinkIt disk
// record is a member with `disk` set: its bytes are a disk image in ProDOS
// block order.
struct ArchiveCatalog {
    struct Member {
        std::string path;
        uint8_t type = 0;
        uint16_t aux = 0;
        uint8_t access = 0;
        bool directory = false;
        bool disk = false;
        bool readable = true;
        bool hostFile = false;  // of a zip, gzip or 7z: text has the host's line ends
        std::string note;       // what the archive says of it beyond its bytes
        std::vector<uint8_t> data;
    };
    std::string format, volume;
    std::vector<Member> members;

    /// True when the bytes are an archive POM2 reads; false with `error`
    /// empty when they are not an archive at all, with `error` set when they
    /// are one that is damaged or uses a compression POM2 does not read.
    /// `text` false leaves BinSCII out: its signature is text that a disk
    /// image may hold in a file (DiskCatalog tries it after the filesystems).
    /// `maxBytes` bounds what the members expand to, all together.
    bool open(const std::vector<uint8_t>& bytes, const std::string& name, std::string& error,
              bool text = true, std::size_t maxBytes = std::size_t{64} << 20);

    /// The signatures alone, for a caller that must decide before reading.
    static bool looksLikeArchive(const std::vector<uint8_t>& bytes);
};

} // namespace pom2
