// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// SevenZipArchive — read the members of a .7z archive held in memory.
//
// The desktop (MediaSource.h) and the libretro core (archive_content.hpp)
// open a .7z as they open a .zip: the disks inside become local images. The
// decoder is Igor Pavlov's LZMA SDK (src/third_party/lzma, public domain):
// LZMA, LZMA2, PPMd, the branch filters, and "copy". An encrypted archive,
// or one packed with Deflate / Deflate64 / BZip2, is refused as unsupported.
//
// Nothing here trusts the archive. A 7z decodes a whole solid block at once,
// and its header says how large that block is, so every block is checked
// against `maxFolderBytes` before anything is decoded, and the SDK allocates
// through an allocator with a ceiling (a PPMd header names its own model
// size, up to 4 GiB; POM2 allows 256 MiB, above 7-Zip's largest preset).
// That ceiling is per allocation; while the directory is read a 64 MiB
// budget bounds their sum, because the SDK sizes its per-file arrays by the
// header's file count before `maxEntries` can be checked.
//
// The same ceiling holds for the whole reader: every block decoded counts
// against `maxFolderBytes`, each time it is decoded. A block's size is not
// the cost of reading its members — only the last block decoded is kept, so
// a reader that goes back and forth between two blocks decodes each again
// every time — and a few kilobytes of archive can name a thousand blocks of
// 256 MiB of zeros each. Counted per decode, no order of reads and no number
// of blocks gets past the bound; a caller that reads a block's members
// together decodes it once. A block that fails to decode is refused from
// then on without being tried again (the bytes in memory do not change), and
// a member that fails its own CRC leaves its block decoded: the others in it
// are still read from it.
// Nothing throws on bad content: the libretro core runs in RetroArch's web
// build, where a throw ends the page.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace pom2 {

/// The bytes start with the 7z signature ('7' 'z' BC AF 27 1C).
bool isSevenZip(const std::vector<std::uint8_t>& head);

class SevenZipArchive {
public:
    /// `block` of an entry with no data (a folder, an empty file).
    static constexpr std::uint32_t kNoBlock = 0xFFFFFFFFu;

    struct Entry {
        std::string   name;             ///< UTF-8, '/' between folders
        std::uint64_t size = 0;
        bool          directory = false;
        /// The solid block that holds it, and what that whole block unpacks
        /// to: reading one member decodes its whole block, so the cost of
        /// reading a set is the sum of the blocks it DECODES, not of its
        /// sizes — each distinct block once when its members are read
        /// together. kNoBlock for an entry with no bytes (a folder, an empty
        /// file): reading it decodes nothing.
        std::uint32_t block = kNoBlock;
        std::uint64_t blockBytes = 0;
    };

    SevenZipArchive();
    ~SevenZipArchive();
    SevenZipArchive(const SevenZipArchive&) = delete;
    SevenZipArchive& operator=(const SevenZipArchive&) = delete;

    /// Read the archive's directory. `bytes` is kept by reference and must
    /// outlive this reader. False with `err` set when the bytes are not a
    /// 7z, are damaged, hold more than `maxEntries` names, or hold a block
    /// that unpacks to more than `maxFolderBytes`. `maxFolderBytes` is also
    /// what this reader may decode in all (see the top of this file).
    bool open(const std::vector<std::uint8_t>& bytes, std::string& err,
              std::size_t maxFolderBytes, std::size_t maxEntries = 65536);

    /// Every entry, in archive order (directories included).
    const std::vector<Entry>& entries() const { return entries_; }

    /// Entry `index` into `out`. False with `err` set when it is larger than
    /// `maxBytes`, fails its CRC, is packed with a method this decoder does
    /// not have (`unsupported` set then, as `readZipMember` does), or would
    /// decode its block past what this reader may still decode. The last
    /// block decoded is kept, so reading the members of a solid block one
    /// after the other decodes it once; an entry with no bytes leaves it.
    bool extract(std::size_t index, std::vector<std::uint8_t>& out, std::string& err,
                 std::size_t maxBytes, bool* unsupported = nullptr);

    /// The bytes of blocks decoded so far, each decode counted, and the most
    /// this reader may decode (`maxFolderBytes`).
    std::uint64_t decodedBytes() const;
    std::uint64_t decodeLimit() const;
    /// The block the last read left decoded, or kNoBlock: reading another
    /// member of it decodes nothing.
    std::uint32_t cachedBlock() const;

    /// A decoded block taken out of the reader (`takeBlock`). It owns the
    /// bytes, frees them when the last handle goes, and needs no reader to
    /// live; its members are read with the reader that decoded it.
    class Block {
    public:
        ~Block();
        Block(const Block&) = delete;
        Block& operator=(const Block&) = delete;
        std::uint32_t index() const { return block_; }

    private:
        friend class SevenZipArchive;
        Block() = default;
        std::uint32_t block_ = kNoBlock;
        std::uint8_t* bytes_ = nullptr;
        std::size_t size_ = 0;
    };

    /// The block the last read left decoded, taken out of the reader: the
    /// reader forgets it (its next read decodes its own), and the bytes stay
    /// in memory while the handle lives. For a caller whose reads leave a
    /// block before they are done with it: each block is still decoded, and
    /// counted, once, and what is in memory at once is never more than the
    /// blocks decoded — copying the members still to come out of the block
    /// would hold them beside it. Null when no block is decoded.
    std::shared_ptr<const Block> takeBlock();

    /// Entry `index` out of `from`, a block this reader decoded: nothing
    /// decoded, nothing counted. False with `err` set as extract() is, and
    /// when the entry is not in that block. An entry with no bytes reads.
    bool extract(const Block& from, std::size_t index, std::vector<std::uint8_t>& out,
                 std::string& err, std::size_t maxBytes) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::vector<Entry> entries_;
};

}  // namespace pom2
