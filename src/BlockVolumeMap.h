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

// BlockVolumeMap — what each block of a block device HOLDS, for the Disk
// Inspector's block map: the boot blocks, the directories, the volume bit
// map, the index blocks, each file's data (by the kind of file), free space,
// and how varied each block's bytes are. Until it existed a hard disk was a
// flat slate until the guest read it (owner, 2026-12-03).
//
// `BlockVolumeScan` builds one a little per window frame, so a 32 MiB volume
// never holds the machine lock: `advance` (under the lock) follows a bounded
// number of directory / index blocks and copies a slice of contents,
// `digest` (no lock) measures the slice. It reads through a peek the caller
// supplies, never through `readBlock` — that one is the guest's access, which
// lights the map and starts the disk turbo.
//
// The structure is ProDOS's, the format block devices carry here (the
// citations are ProDOSDiskFs.h's). Any other volume keeps its contents
// picture only. The image may be hostile: every block number is
// range-checked and every block is followed once, so a scan ends after at
// most one visit per block whatever the pointers say.

#ifndef POM2_BLOCK_VOLUME_MAP_H
#define POM2_BLOCK_VOLUME_MAP_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace pom2::diskview {

enum class BlockUse : uint8_t {
    Unknown,     // not scanned yet, or the volume is not ProDOS
    Boot, Directory, Bitmap, Index,
    Program, Text, Picture, Data,
    Free,
    Unowned,     // marked used in the bit map, claimed by no file
    Outside,     // past the volume's own total_blocks
    Count
};
/// The legend's word for it ("" for Unknown).
const char* blockUseName(BlockUse use);

/// The kind of file a ProDOS entry is, as a colour: Program, Text, Picture
/// or Data.
BlockUse useOfFile(uint8_t fileType, uint16_t auxType, uint32_t eof);

struct BlockVolumeMap {
    struct Owner { std::string name; int32_t parent = -1; bool directory = false; };
    bool prodos = false;
    uint32_t totalBlocks = 0;            // the volume's own count (ProDOS)
    std::vector<BlockUse> use;
    /// Distinct byte values in the block, 1-255 (capped): 1 for a blank one,
    /// ~50 for text, ~150 for code, ~220 for packed data. 0 = not read yet.
    std::vector<uint8_t> variety;
    std::vector<int32_t> owner;          // index in `owners`, -1 none
    std::vector<uint32_t> ordinal;       // a data block's place in its file
    std::vector<Owner> owners;           // [0] is the volume
    std::vector<uint32_t> counts = std::vector<uint32_t>(static_cast<std::size_t>(BlockUse::Count));

    /// "/VOLUME/DIR/FILE", "" for -1. Bounded: a crafted volume may nest
    /// thousands of directories.
    std::string path(int32_t ownerIndex) const;
};

class BlockVolumeScan {
public:
    /// 512 bytes of a block, null when there is none.
    using Peek = std::function<const uint8_t*(uint32_t)>;
    static constexpr uint32_t kSliceBlocks = 1024;   // copied per call (512 KiB)
    static constexpr int kStepsPerCall = 48;         // directory / index blocks followed
    static constexpr int kRescanCalls = 60;          // ~1 s between two scans

    /// One step, under the lock. Starts over for another medium, and again
    /// (the finished map staying on show) when `writes` has moved since the
    /// last scan began.
    void advance(uint64_t mediaId, uint32_t blockCount, uint64_t writes, const Peek& peek);
    /// The rest of the step, unlocked. True when the map on show changed.
    bool digest();
    /// Scan again at the next `advance`, the map staying on show.
    void refresh() { stale_ = true; }
    /// Forget everything (the pane shows something else).
    void reset();

    /// The last finished map, or the first one while it is being built.
    const BlockVolumeMap& map() const { return haveShown_ ? shown_ : work_; }
    bool finished() const { return haveShown_; }
    uint64_t mediaId() const { return media_; }   // 0: nothing scanned
    bool scanning() const { return running_; }
    uint64_t generation() const { return generation_; }

private:
    enum class Kind : uint8_t { Directory, Index, Master, ExtendedKey };
    struct Work { Kind kind; BlockUse use; bool key; uint32_t block; int32_t owner; uint32_t base; };

    void begin(uint32_t blockCount, const Peek& peek);
    bool claim(uint32_t block, BlockUse use, int32_t owner, uint32_t ordinal = 0);
    void addFork(uint8_t storage, uint32_t key, BlockUse use, int32_t owner);
    void step(const Work& w, const uint8_t* bytes);
    void finish();

    BlockVolumeMap shown_, work_;
    std::vector<Work> todo_;
    std::vector<uint8_t> freeBits_;      // the bit map's blocks, as read
    std::vector<uint8_t> slice_;
    uint32_t sliceFirst_ = 0, sliceCount_ = 0, next_ = 0;
    uint32_t bitmapFirst_ = 0, bitmapNext_ = 0, bitmapCount_ = 0;
    uint32_t claimLimit_ = 0;
    uint64_t media_ = 0, writes_ = 0, generation_ = 0;
    int sinceBegin_ = 0;
    bool running_ = false, haveShown_ = false, stale_ = false, changed_ = false;
};

}  // namespace pom2::diskview

#endif  // POM2_BLOCK_VOLUME_MAP_H
