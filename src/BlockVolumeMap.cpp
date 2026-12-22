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

#include "BlockVolumeMap.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace pom2::diskview {

namespace {
// [B] ProDOS 8 Technical Reference Manual App. B, as ProDOSDiskFs.h cites it
// section by section: § B.2.1 chain pointers, § B.2.2-B.2.4 headers and
// entries, § B.3 seedling / sapling / tree, § B.3.7 split index pointers.
// [B] ProDOS 8 Technical Note #25: storage types $4 (Pascal area) and $5
// (extended file, two mini-entries in the key block).
constexpr std::size_t kBlock = 512;
constexpr std::size_t kEntryLength = 0x27;
constexpr unsigned kEntriesPerBlock = 0x0D;
constexpr uint32_t kBlocksPerBitmapBlock = 4096;

uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t rd24(const uint8_t* p) { return p[0] | (uint32_t{p[1]} << 8) | (uint32_t{p[2]} << 16); }
uint32_t pointer(const uint8_t* index, unsigned i) { return index[i] | (uint32_t{index[i + 256]} << 8); }

std::string nameOf(const uint8_t* entry)
{
    std::string s;
    for (unsigned i = 0; i < (entry[0] & 0x0Fu); ++i) {
        const char c = static_cast<char>(entry[1 + i] & 0x7F);
        s += c >= 0x20 && c < 0x7F ? c : '?';
    }
    return s;
}

// Distinct byte values: a blank block is 1, packed data ~220.
uint8_t varietyOf(const uint8_t* p)
{
    std::array<uint8_t, 256> seen{};
    for (std::size_t i = 0; i < kBlock; ++i) seen[p[i]] = 1;
    unsigned n = 0;
    for (const uint8_t s : seen) n += s;
    return static_cast<uint8_t>(std::min(n, 255u));
}
}  // namespace

const char* blockUseName(BlockUse use)
{
    switch (use) {
        case BlockUse::Boot:      return "Boot";
        case BlockUse::Directory: return "Directory";
        case BlockUse::Bitmap:    return "Bit map";
        case BlockUse::Index:     return "Index";
        case BlockUse::Program:   return "Program";
        case BlockUse::Text:      return "Text";
        case BlockUse::Picture:   return "Picture";
        case BlockUse::Data:      return "Other file";
        case BlockUse::Free:      return "Free";
        case BlockUse::Unowned:   return "Used, no file";
        case BlockUse::Outside:   return "Outside volume";
        default:                  return "";
    }
}

BlockUse useOfFile(uint8_t type, uint16_t aux, uint32_t eof)
{
    switch (type) {
        // [B] ProDOS 8 TRM Table B-1, and Apple's File Type Notes for the
        // IIgs and application types: "About File Type Notes" (June 1992),
        // its type list on the March 1993 Developer CD (p. 101, page image:
        // $C8 is FON, "Font").
        case 0x04: case 0x19: case 0x1A: case 0x1B: case 0xB0: case 0x50:
            return BlockUse::Text;                        // TXT ADB AWP ASP SRC GWP
        case 0x08: case 0xC0: case 0xC1: case 0xC2: case 0xC8:
            return BlockUse::Picture;                     // FOT PNT PIC ANI FON
        case 0x06:
            // [F] A BIN of one or two hi-res pages loaded on a hi-res page
            // is taken for a picture: no type says so. A colour, no more.
            if ((aux == 0x2000 || aux == 0x4000) &&
                ((eof >= 0x1FF8 && eof <= 0x2000) || (eof >= 0x3FF8 && eof <= 0x4000)))
                return BlockUse::Picture;
            return BlockUse::Program;                     // BIN
        case 0xFF: case 0xFC: case 0xFA: case 0xFE: case 0xF0: case 0x2E:
        case 0xB1: case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6:
        case 0xB7: case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC:
        case 0xBD: case 0xF9: case 0xE0: case 0xEF: case 0x02: case 0x2B:
            return BlockUse::Program;   // SYS BAS INT REL CMD P8C, the IIgs code types, OS, LBR, PAS, PCD, 8OB
        default:
            return BlockUse::Data;
    }
}

std::string BlockVolumeMap::path(int32_t i) const
{
    std::vector<const Owner*> chain;
    for (int depth = 0; i >= 0 && static_cast<std::size_t>(i) < owners.size(); ++depth) {
        if (depth == 16) { chain.push_back(nullptr); break; }
        chain.push_back(&owners[static_cast<std::size_t>(i)]);
        i = owners[static_cast<std::size_t>(i)].parent;
    }
    std::string s;
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) s += *it ? "/" + (*it)->name : "...";
    return s;
}

void BlockVolumeScan::reset()
{
    const uint64_t g = generation_ + 1;
    *this = BlockVolumeScan{};
    generation_ = g;
}

bool BlockVolumeScan::claim(uint32_t block, BlockUse use, int32_t owner, uint32_t ordinal)
{
    if (block >= claimLimit_ || work_.use[block] != BlockUse::Unknown) return false;
    work_.use[block] = use;
    work_.owner[block] = owner;
    work_.ordinal[block] = ordinal;
    return true;
}

void BlockVolumeScan::begin(uint32_t blockCount, const Peek& peek)
{
    work_ = BlockVolumeMap{};
    work_.use.assign(blockCount, BlockUse::Unknown);
    work_.variety.assign(blockCount, 0);
    work_.owner.assign(blockCount, -1);
    work_.ordinal.assign(blockCount, 0);
    todo_.clear();
    freeBits_.clear();
    next_ = sliceCount_ = bitmapFirst_ = bitmapNext_ = bitmapCount_ = claimLimit_ = 0;
    running_ = true;
    stale_ = false;
    sinceBegin_ = 0;
    changed_ = true;

    // The volume directory's key block is block 2, its header's entry the
    // first. Anything else there is not a ProDOS volume: contents only.
    const uint8_t* key = blockCount > 2 ? peek(2) : nullptr;
    if (!key) return;
    const uint8_t* h = key + 4;
    const uint32_t total = rd16(h + 0x25);
    if ((h[0] >> 4) != 0xF || (h[0] & 0x0F) == 0 || rd16(key) != 0 ||
        h[0x1F] != kEntryLength || h[0x20] != kEntriesPerBlock || total < 3)
        return;
    work_.prodos = true;
    work_.totalBlocks = total;
    claimLimit_ = std::min(total, blockCount);
    work_.owners.push_back({nameOf(h), -1, true});
    claim(0, BlockUse::Boot, -1);
    claim(1, BlockUse::Boot, -1);
    claim(2, BlockUse::Directory, 0);
    bitmapFirst_ = rd16(h + 0x23);
    bitmapCount_ = (total + kBlocksPerBitmapBlock - 1) / kBlocksPerBitmapBlock;
    freeBits_.assign(std::size_t{bitmapCount_} * kBlock, 0);
    for (uint32_t i = 0; i < bitmapCount_; ++i) claim(bitmapFirst_ + i, BlockUse::Bitmap, -1);
    todo_.push_back({Kind::Directory, BlockUse::Directory, true, 2, 0, 0});
}

// One fork: a seedling, sapling or tree rooted at `key`.
void BlockVolumeScan::addFork(uint8_t storage, uint32_t key, BlockUse use, int32_t owner)
{
    if (key == 0) return;
    if (storage == 1) {
        claim(key, use, owner);
    } else if (storage == 2 || storage == 3) {
        if (claim(key, BlockUse::Index, owner))
            todo_.push_back({storage == 2 ? Kind::Index : Kind::Master, use, false, key, owner, 0});
    }
}

void BlockVolumeScan::step(const Work& w, const uint8_t* b)
{
    switch (w.kind) {
    case Kind::Index:
        for (unsigned i = 0; i < 256; ++i)
            if (const uint32_t p = pointer(b, i)) claim(p, w.use, w.owner, w.base + i);
        break;
    case Kind::Master:
        for (unsigned i = 0; i < 256; ++i)
            if (const uint32_t p = pointer(b, i); p && claim(p, BlockUse::Index, w.owner))
                todo_.push_back({Kind::Index, w.use, false, p, w.owner, i * 256});
        break;
    case Kind::ExtendedKey:
        for (const unsigned off : {0x000u, 0x100u})
            addFork(b[off] & 0x0F, rd16(b + off + 1), w.use, w.owner);
        break;
    case Kind::Directory:
        if (w.key && w.block != 2 && (b[4] >> 4) != 0xE) break;   // not a subdirectory's key block
        for (unsigned i = w.key ? 1u : 0u; i < kEntriesPerBlock; ++i) {
            const uint8_t* e = b + 4 + i * kEntryLength;
            const uint8_t storage = e[0] >> 4;
            if (storage == 0 || (e[0] & 0x0F) == 0) continue;
            const uint32_t key = rd16(e + 0x11);
            const auto owner = static_cast<int32_t>(work_.owners.size());
            const BlockUse use = useOfFile(e[0x10], rd16(e + 0x1F), rd24(e + 0x15));
            work_.owners.push_back({nameOf(e), w.owner, storage == 0xD});
            if (storage == 0xD) {
                if (key && claim(key, BlockUse::Directory, owner))
                    todo_.push_back({Kind::Directory, BlockUse::Directory, true, key, owner, 0});
            } else if (storage == 5) {
                if (key && claim(key, BlockUse::Index, owner))
                    todo_.push_back({Kind::ExtendedKey, use, false, key, owner, 0});
            } else if (storage == 4) {
                // [B] ProDOS 8 TN #25 — "PPM creates pseudo-volumes
                // contiguously down from the end": a contiguous run
                // (ProDOSDiskFs.cpp).
                const uint32_t n = rd16(e + 0x13);
                // Stop at the first block it cannot claim (past the volume,
                // already owned): 13 such entries a block over a chained
                // directory were 65 535 failed claims each, under the state
                // lock every UI frame (bug hunt 2026-12-19).
                for (uint32_t k = 0; k < n && claim(key + k, BlockUse::Data, owner, k); ++k) {}
            } else {
                addFork(storage, key, use, owner);
            }
        }
        if (const uint32_t next = rd16(b + 2); next && claim(next, BlockUse::Directory, w.owner))
            todo_.push_back({Kind::Directory, BlockUse::Directory, false, next, w.owner, 0});
        break;
    }
}

void BlockVolumeScan::finish()
{
    const auto n = static_cast<uint32_t>(work_.use.size());
    if (work_.prodos) {
        for (uint32_t b = 0; b < n; ++b) {
            if (b >= claimLimit_) { work_.use[b] = BlockUse::Outside; continue; }
            if (work_.use[b] != BlockUse::Unknown) continue;
            // Bit map: 1 = free, block 0 = bit 7 of the first byte.
            const bool isFree = (freeBits_[b / 8] >> (7 - b % 8)) & 1;
            work_.use[b] = isFree ? BlockUse::Free : BlockUse::Unowned;
        }
    }
    for (const BlockUse u : work_.use) ++work_.counts[static_cast<std::size_t>(u)];
    shown_ = std::move(work_);
    work_ = BlockVolumeMap{};
    todo_ = {};
    slice_ = {};
    freeBits_ = {};
    haveShown_ = true;
    running_ = false;
    changed_ = true;
}

void BlockVolumeScan::advance(uint64_t mediaId, uint32_t blockCount, uint64_t writes, const Peek& peek)
{
    if (mediaId != media_ || (haveShown_ ? shown_ : work_).use.size() != blockCount) {
        reset();
        media_ = mediaId;
        writes_ = writes;
        if (blockCount > 0) begin(blockCount, peek);
    } else if (!running_) {
        if (blockCount == 0) return;
        // A volume being written to is rescanned about once a second.
        if (++sinceBegin_ < kRescanCalls && !stale_) return;
        if (!stale_ && writes == writes_) return;
        writes_ = writes;
        begin(blockCount, peek);
    }
    // Keep an unread slice until digest consumes it. A media change above
    // explicitly discards it and starts the new scan.
    if (!running_ || sliceCount_ != 0) return;
    for (int k = 0; k < kStepsPerCall && !todo_.empty(); ++k) {
        const Work w = todo_.back();
        todo_.pop_back();
        if (const uint8_t* bytes = peek(w.block)) step(w, bytes);
        changed_ = true;
    }
    if (todo_.empty() && bitmapNext_ < bitmapCount_) {
        // After the walk, so a file written meanwhile reads as a file.
        for (; bitmapNext_ < bitmapCount_; ++bitmapNext_)
            if (const uint8_t* bytes = peek(bitmapFirst_ + bitmapNext_))
                std::memcpy(&freeBits_[std::size_t{bitmapNext_} * kBlock], bytes, kBlock);
    }
    sliceFirst_ = next_;
    sliceCount_ = std::min(kSliceBlocks, blockCount - next_);
    slice_.resize(std::size_t{kSliceBlocks} * kBlock);
    for (uint32_t i = 0; i < sliceCount_; ++i) {
        auto* to = &slice_[std::size_t{i} * kBlock];
        if (const uint8_t* bytes = peek(sliceFirst_ + i)) std::memcpy(to, bytes, kBlock);
        else std::memset(to, 0, kBlock);
    }
    next_ += sliceCount_;
}

bool BlockVolumeScan::digest()
{
    if (running_) {
        for (uint32_t i = 0; i < sliceCount_; ++i)
            work_.variety[sliceFirst_ + i] = varietyOf(&slice_[std::size_t{i} * kBlock]);
        if (sliceCount_) changed_ = true;
        sliceCount_ = 0;
        if (todo_.empty() && bitmapNext_ >= bitmapCount_ && next_ >= work_.use.size()) finish();
    }
    // A rescan in progress does not touch what is on show.
    const bool visible = changed_ && (!haveShown_ || !running_);
    changed_ = false;
    if (visible) ++generation_;
    return visible;
}

}  // namespace pom2::diskview
