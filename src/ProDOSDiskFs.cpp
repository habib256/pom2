// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// ProDOS file system on a block-ordered image, edited in place — see
// ProDOSDiskFs.h for the layout and its sources. This file adds the rules
// for WRITING: which block is taken first, what a new entry holds, and how a
// directory grows. Each carries its grade.

#include "ProDOSDiskFs.h"

#include <algorithm>
#include <set>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace pom2::prodosfs {

namespace {

// [B] TRM § B.1 / § B.2.2: the volume directory's key block is block 2.
constexpr uint32_t kVolDirKey = 2;
// [B] TRM § B.2.2: entry_length = $27, entries_per_block = $0D — the header
// counts as one of the 13, so a key block holds 12 file entries and every
// other block 13. Volumes with other values are refused, not guessed at.
constexpr std::size_t kEntryLength     = 0x27;
constexpr unsigned    kEntriesPerBlock = 0x0D;

// [B] TRM § B.4.2.1 storage types.
constexpr uint8_t kSeedling     = 0x1;
constexpr uint8_t kSapling      = 0x2;
constexpr uint8_t kTree         = 0x3;
// [B] ProDOS 8 Technical Note #25 "Non-Standard Storage Types" (rev. Dec.
// 1991, prodos8.com/docs/technote/25): $4 Pascal area, $5 GS/OS extended
// file (two forks).
constexpr uint8_t kPascalArea   = 0x4;
constexpr uint8_t kExtended     = 0x5;
constexpr uint8_t kSubdirEntry  = 0xD;
constexpr uint8_t kSubdirHeader = 0xE;
constexpr uint8_t kVolumeHeader = 0xF;

// [B] TRM Table B-1: $0F = directory file.
constexpr uint8_t kDirFileType = 0x0F;

// [B] TRM § B.3.2 / B.3.3 (prodos8.com transcription, text): seedling EOF
// <= $200, sapling <= $20000, EOF is three bytes (<= $FFFFFF). § B.4.2.1
// says "EOF <= 256" for a seedling, which contradicts B.3.2 and the 512-byte
// key block; B.3.2 is taken.
constexpr uint32_t kSeedlingMax = 0x200;
constexpr uint32_t kSaplingMax  = 0x20000;
constexpr uint32_t kMaxEof      = 0xFFFFFF;

// [B] TRM § B.1 / § B.2.2: one bit map block per 4 096 blocks; total_blocks
// is a 2-byte field.
constexpr uint32_t kBlocksPerBitmapBlock = 4096;
constexpr uint32_t kMaxVolumeBlocks      = 65535;
// hdv/A2DeskTop-GIST.hdv (SHA-256 cf95d13ae2ac…) has 65,536 blocks.
// Its volume header at file offset $429 declares 65,535 ($FFFF), as does
// the exactly 65,535-block Total Replay v6.1.hdv. Accept both containers.
constexpr std::size_t kMaxImageBlocks = 65536;

// [B] TRM § 4.4.1 CREATE (p. 36-37): "Access, in most cases, should be set
// to $E3 (full access permitted)" and "The backup bit (B) is always set by
// this call". So a file this code creates carries $E3, as ProDOS's own
// CREATE would leave it; § B.4.2.3 adds that the backup bit is set again
// "after a ... CLOSE after WRITE", which is why a replaced file gets it too.
constexpr uint8_t kAccessNewFile = 0xE3;
constexpr uint8_t kAccessBackup  = 0x20;
constexpr uint8_t kAccessWrite   = 0x02;
constexpr uint8_t kAccessDestroy = 0x80;
// Access byte of a directory HEADER (volume or subdirectory). The TRM
// defines the field (§ B.2.2 / B.2.3) but not the value a formatter or
// CREATE writes; $C3 = destroy, rename, write, read, no backup (Beneath
// Apple ProDOS p. 4-9 for the bit meanings).
// [C] ProDOS 8 2.0.3 CREATE (A2osX/A2osX @ f3fe66f7, ProDOS.203/
//     ProDOS.S.XDOS.B.txt cmvpass, template "75 xdosver compat C3 27 0D 00
//     00" at ProDOS.S.XDOS.F.txt:629-632), and the same bytes in the bundled
//     ProDOS 2.4.3 (packaging/disks/ProDOS_2_4_3.po, image offset 0x3FF8):
//     CREATE copies the entry into the new header, then writes +$10..+$17
//     from `pass` and +$1C..+$23 from `xdosver` — +$1E access $C3, +$1F
//     entry length $27, +$20 $0D per block — so a SUBDIRECTORY header's
//     access is always $C3, whatever the caller asked for the entry.
// [C] Apple II DeskTop eaee285, src/desktop/ovl_format_erase.s:
//     the formatter copies key_block_header_bytes ($C3,$27,$0D...) into
//     block 2 at +$22. This supports $C3 for a new volume. Other formatters
//     can differ. Apple's own System Utilities 1.1, 2.1, 3.0, 3.1 and 3.2,
//     Users Disk and Programming Examples disks all carry $C3 (volume
//     headers read 2026-12-23); what the utility itself writes when it
//     formats is not read.
constexpr uint8_t kAccessHeader = 0xC3;
// [B] Beneath Apple ProDOS ch. 4 "Subdirectory Header" (p. 4-28): "$14 must
// contain $75" — block offset $14, i.e. entry offset $10, the first reserved
// byte. Its MLI error list (p. 6-60, page image, error $4A) adds that the byte must
// carry "5 and only 5 one bits (it is usually $75)". Apple's TRM § B.2.3
// calls the 8 bytes only "reserved". The VOLUME header's reserved bytes stay
// zero: Beneath Apple ProDOS p. 4-8 (page image) "Usually zeroes".
constexpr uint8_t kSubdirMarker = 0x75;

// [B] TRM Fig. B-5: file entry offsets (entry-relative).
constexpr std::size_t eStorage   = 0x00;
constexpr std::size_t eName      = 0x01;
constexpr std::size_t eType      = 0x10;
constexpr std::size_t eKey       = 0x11;
constexpr std::size_t eBlocks    = 0x13;
constexpr std::size_t eEof       = 0x15;
constexpr std::size_t eCreated   = 0x18;
constexpr std::size_t eVersion   = 0x1C;
constexpr std::size_t eMinVer    = 0x1D;
constexpr std::size_t eAccess    = 0x1E;
constexpr std::size_t eAux       = 0x1F;
constexpr std::size_t eModified  = 0x21;
constexpr std::size_t eHeaderPtr = 0x25;
// [B] TRM Fig. B-3 / B-4: header offsets, entry-relative (block offset - 4).
constexpr std::size_t hReserved        = 0x10;
constexpr std::size_t hCreated         = 0x18;
constexpr std::size_t hVersion         = 0x1C;
constexpr std::size_t hMinVer          = 0x1D;
constexpr std::size_t hAccess          = 0x1E;
constexpr std::size_t hEntryLength     = 0x1F;
constexpr std::size_t hEntriesPerBlock = 0x20;
constexpr std::size_t hFileCount       = 0x21;
constexpr std::size_t hBitmapPtr       = 0x23;   // volume header
constexpr std::size_t hTotalBlocks     = 0x25;   // volume header
constexpr std::size_t hParentPtr       = 0x23;   // subdirectory header
constexpr std::size_t hParentEntry     = 0x25;   // subdirectory header
constexpr std::size_t hParentEntryLen  = 0x26;   // subdirectory header

// [B] Beneath Apple ProDOS Table 3.1 (p. 3-17, page image), bottom rows: the DOS 3.3
// sectors behind each block of a track — 0&E, D&C, B&A, 9&8, 7&6, 5&4, 3&2,
// 1&F. Index = 256-byte half within the track in block order (block k of
// the track = halves 2k, 2k+1); value = DOS 3.3 sector. The mapping is its
// own inverse.
constexpr uint8_t kHalfToDosSector[16] = {
    0x0, 0xE, 0xD, 0xC, 0xB, 0xA, 0x9, 0x8, 0x7, 0x6, 0x5, 0x4, 0x3, 0x2, 0x1, 0xF };

uint16_t rd16(const uint8_t* p)
{
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}
uint32_t rd24(const uint8_t* p)
{
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16);
}
void wr16(uint8_t* p, uint32_t v)
{
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
}
void wr24(uint8_t* p, uint32_t v)
{
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
}

char upperAscii(char c)
{
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
}

bool sameName(const std::string& a, const std::string& b)
{
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (upperAscii(a[i]) != upperAscii(b[i])) return false;
    return true;
}

std::string hex(uint32_t v)
{
    static const char* digits = "0123456789ABCDEF";
    std::string s;
    do { s.insert(s.begin(), digits[v & 0xF]); v >>= 4; } while (v);
    return "$" + s;
}

std::string entryName(const uint8_t* e)
{
    const std::size_t len = e[eStorage] & 0x0F;
    return std::string(reinterpret_cast<const char*>(e + eName), len);
}

/// Index entry `i` of an index block: [B] TRM § B.3.7 — low byte at i,
/// high byte at i + 256. `swapped`: as DESTROY leaves it (removeFileImpl).
uint32_t indexEntry(const uint8_t* idx, unsigned i, bool swapped = false)
{
    if (swapped) return uint32_t(idx[256 + i]) | (uint32_t(idx[i]) << 8);
    return uint32_t(idx[i]) | (uint32_t(idx[256 + i]) << 8);
}
void setIndexEntry(uint8_t* idx, unsigned i, uint32_t block)
{
    idx[i]       = static_cast<uint8_t>(block & 0xFF);
    idx[256 + i] = static_cast<uint8_t>((block >> 8) & 0xFF);
}

/// The 4-byte date/time field: [B] TRM Fig. B-13 / Beneath Apple ProDOS
/// p. 4-8 (page image) — date word (bytes 0-1) then time word (bytes 2-3), low byte first.
void writeStamp(uint8_t* p, uint16_t date, uint16_t time)
{
    wr16(p, date);
    wr16(p + 2, time);
}

/// Every field of a file entry ([B] TRM Fig. B-5). version and min_version
/// are 0: [B] TRM § B.2.4 "In ProDOS 1.0, version = 0", "min_version = 0".
void writeEntry(uint8_t* e, const std::string& name, uint8_t storage, uint8_t fileType,
                uint32_t key, uint32_t blocksUsed, uint32_t eof,
                uint16_t cDate, uint16_t cTime, uint8_t access, uint16_t aux,
                uint16_t mDate, uint16_t mTime, uint32_t headerPtr)
{
    std::memset(e, 0, kEntryLength);
    e[eStorage] = static_cast<uint8_t>((storage << 4) | (name.size() & 0x0F));
    std::memcpy(e + eName, name.data(), name.size());
    e[eType] = fileType;
    wr16(e + eKey, key);
    wr16(e + eBlocks, blocksUsed);
    wr24(e + eEof, eof);
    writeStamp(e + eCreated, cDate, cTime);
    e[eVersion] = 0;
    e[eMinVer]  = 0;
    e[eAccess]  = access;
    wr16(e + eAux, aux);
    writeStamp(e + eModified, mDate, mTime);
    wr16(e + eHeaderPtr, headerPtr);
}

Entry decodeEntry(const uint8_t* e)
{
    Entry out;
    out.name        = entryName(e);
    out.storageType = static_cast<uint8_t>(e[eStorage] >> 4);
    out.fileType    = e[eType];
    out.auxType     = rd16(e + eAux);
    out.eof         = rd24(e + eEof);
    out.blocksUsed  = rd16(e + eBlocks);
    out.access      = e[eAccess];
    out.isDirectory = out.storageType == kSubdirEntry;
    out.keyPointer  = rd16(e + eKey);
    out.createDate  = rd16(e + eCreated);
    out.createTime  = rd16(e + eCreated + 2);
    out.modDate     = rd16(e + eModified);
    out.modTime     = rd16(e + eModified + 2);
    return out;
}

/// [B] TRM § B.2.4 / B.2.5: an entry is active iff its first byte is non-zero.
bool active(const uint8_t* e) { return e[eStorage] != 0; }

} // namespace

// ------------------------------------------------------------------ names

bool isValidName(const std::string& name, std::string* folded, std::string* why)
{
    auto fail = [&](const std::string& reason) {
        if (why) *why = reason;
        return false;
    };
    // [B] TRM § 2.1: "up to 15 characters long. It may contain capital
    // letters (A-Z), digits (0-9), and periods (.), and it must begin with a
    // letter. Lowercase letters are automatically converted to uppercase."
    if (name.empty()) return fail("a name cannot be empty");
    if (name.size() > 15) return fail("'" + name + "' is longer than 15 characters");
    std::string up;
    up.reserve(name.size());
    for (char c : name) up.push_back(upperAscii(c));
    if (!(up[0] >= 'A' && up[0] <= 'Z'))
        return fail("'" + name + "' does not begin with a letter");
    for (char c : up) {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.';
        if (!ok) return fail("'" + name + "' may hold only letters, digits and '.'");
    }
    if (folded) *folded = up;
    return true;
}

uint16_t packDate(int year, int month, int day)
{
    // [B] ProDOS 8 Technical Note #28: year values 40-99 are 1940-1999,
    // 0-39 are 2000-2039; 100-127 are invalid.
    if (year < 1940 || year > 2039 || month < 1 || month > 12 || day < 1 || day > 31)
        return 0;
    return static_cast<uint16_t>(((year % 100) << 9) | (month << 5) | day);
}

uint16_t packTime(int hour, int minute)
{
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59) return 0;
    return static_cast<uint16_t>((hour << 8) | minute);
}

// ------------------------------------------------------------ open / format

bool ProDOSDisk::open(std::vector<uint8_t> image, std::string& error, bool catalogOnly)
{
    if (image.size() % kBlockBytes != 0) {
        error = "image size is not a multiple of 512 bytes";
        return false;
    }
    const std::size_t blocks = image.size() / kBlockBytes;
    if (blocks <= kVolDirKey || blocks > kMaxImageBlocks) {
        error = "image is " + std::to_string(blocks) +
                " blocks; a ProDOS image needs 3 to 65536 (a 65,536-block image "
                "holds a 65,535-block volume)";
        return false;
    }
    const uint8_t* h = image.data() + kVolDirKey * kBlockBytes + 4;
    if ((h[0] >> 4) != kVolumeHeader || (h[0] & 0x0F) == 0) {
        error = "no ProDOS volume directory header at block 2";
        return false;
    }
    if (h[hEntryLength] != kEntryLength || (h[hEntriesPerBlock] != kEntriesPerBlock && !(catalogOnly && h[hEntriesPerBlock] == 12))) {
        error = "volume directory has entry_length " + hex(h[hEntryLength]) +
                " / entries_per_block " + hex(h[hEntriesPerBlock]) +
                " (ProDOS uses $27 / $0D)";
        return false;
    }
    const uint32_t total  = rd16(h + hTotalBlocks);
    const uint32_t bitmap = rd16(h + hBitmapPtr);
    if (total > blocks) {
        error = "volume claims " + std::to_string(total) + " blocks but the image holds " +
                std::to_string(blocks);
        return false;
    }
    const uint32_t bmBlocks = (total + kBlocksPerBitmapBlock - 1) / kBlocksPerBitmapBlock;
    if (total <= kVolDirKey || bitmap <= kVolDirKey || bmBlocks == 0 ||
        bitmap + bmBlocks > total) {
        error = "volume bit map (block " + std::to_string(bitmap) + ", " +
                std::to_string(bmBlocks) + " block(s)) does not fit in " +
                std::to_string(total) + " blocks";
        return false;
    }
    catalogOnly_ = catalogOnly;
    image_       = std::move(image);
    totalBlocks_ = total;
    bitmapPtr_   = bitmap;
    allocCursor_ = 0;
    return true;
}

std::vector<uint8_t> ProDOSDisk::format(uint32_t blocks, const std::string& volumeName,
                                        std::string& error, uint16_t date, uint16_t time)
{
    std::string name, why;
    if (!isValidName(volumeName, &name, &why)) {
        error = "bad volume name: " + why;
        return {};
    }
    // [B] TRM § B.3.1: "Blocks 0-1 - Loader Blocks 2-5 - Volume directory
    // Block 6 - Volume bit map" on a formatted 280-block disk; § B.1: one
    // bit map block per 4 096 blocks. 2 + 4 + 1 = 7 is the smallest volume.
    constexpr uint32_t kDirBlocks = 4;
    constexpr uint32_t kBitmapAt  = kVolDirKey + kDirBlocks;   // 6
    const uint32_t bmBlocks = (blocks + kBlocksPerBitmapBlock - 1) / kBlocksPerBitmapBlock;
    if (blocks > kMaxVolumeBlocks || blocks < kBitmapAt + bmBlocks || blocks < 7) {
        error = "a volume holds 7 to 65535 blocks, not " + std::to_string(blocks);
        return {};
    }
    std::vector<uint8_t> img(std::size_t(blocks) * kBlockBytes, 0);
    auto blk = [&](uint32_t b) { return img.data() + std::size_t(b) * kBlockBytes; };
    // [B] TRM § B.2.1: prev/next pointers, 0 at both ends.
    for (uint32_t b = kVolDirKey; b < kBitmapAt; ++b) {
        wr16(blk(b), b == kVolDirKey ? 0 : b - 1);
        wr16(blk(b) + 2, b + 1 == kBitmapAt ? 0 : b + 1);
    }
    uint8_t* h = blk(kVolDirKey) + 4;
    h[0] = static_cast<uint8_t>((kVolumeHeader << 4) | name.size());
    std::memcpy(h + 1, name.data(), name.size());
    // Reserved $10-$17 stay zero (see kSubdirMarker).
    writeStamp(h + hCreated, date, time);
    h[hVersion]         = 0;
    h[hMinVer]          = 0;
    h[hAccess]          = kAccessHeader;
    h[hEntryLength]     = kEntryLength;
    h[hEntriesPerBlock] = kEntriesPerBlock;
    wr16(h + hFileCount, 0);
    wr16(h + hBitmapPtr, kBitmapAt);
    wr16(h + hTotalBlocks, blocks);
    // [B] TRM § B.2.2: "a value of 1 means the block is free ... the first
    // block is represented by the high bit in the first byte". Everything
    // before the first free block is the volume's own; bits past
    // total_blocks stay 0 so nothing can ever allocate a block that is not
    // there.
    uint8_t* bm = blk(kBitmapAt);
    for (uint32_t b = kBitmapAt + bmBlocks; b < blocks; ++b)
        bm[b >> 3] |= static_cast<uint8_t>(0x80u >> (b & 7));
    return img;
}

std::string ProDOSDisk::volumeName() const
{
    if (image_.empty()) return {};
    return entryName(blockPtr(kVolDirKey) + 4);
}

// ------------------------------------------------------------------ bit map

uint32_t ProDOSDisk::bitmapBlocks() const
{
    return (totalBlocks_ + kBlocksPerBitmapBlock - 1) / kBlocksPerBitmapBlock;
}

bool ProDOSDisk::isFree(uint32_t b) const
{
    const uint8_t* bm = blockPtr(bitmapPtr_);
    return (bm[b >> 3] & (0x80u >> (b & 7))) != 0;
}

void ProDOSDisk::setFree(uint32_t b, bool free)
{
    uint8_t& byte = blockPtr(bitmapPtr_)[b >> 3];
    const uint8_t bit = static_cast<uint8_t>(0x80u >> (b & 7));
    byte = free ? static_cast<uint8_t>(byte | bit) : static_cast<uint8_t>(byte & ~bit);
}

uint32_t ProDOSDisk::freeBlocks() const
{
    uint32_t n = 0;
    for (uint32_t b = 0; b < totalBlocks_; ++b)
        if (isFree(b)) ++n;
    return n;
}

uint8_t* ProDOSDisk::entryPtr(const Slot& s)
{
    return blockPtr(s.block) + 4 + std::size_t(s.index) * kEntryLength;
}
const uint8_t* ProDOSDisk::entryPtr(const Slot& s) const
{
    return blockPtr(s.block) + 4 + std::size_t(s.index) * kEntryLength;
}

// ------------------------------------------------------------------- walks

bool ProDOSDisk::splitPath(const std::string& path, std::vector<std::string>& comps,
                           std::string& error) const
{
    comps.clear();
    std::vector<std::string> parts;
    std::string cur;
    for (char c : path) {
        if (c == '/') {
            if (!cur.empty()) parts.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) parts.push_back(cur);
    if (!path.empty() && path[0] == '/' && !parts.empty()) {
        // [B] TRM § 2.1.1: a full pathname is "a series of filenames, each
        // preceded by a slash", the first of them the volume name.
        if (!sameName(parts[0], volumeName())) {
            error = "path names volume /" + parts[0] + " but this volume is /" + volumeName();
            return false;
        }
        parts.erase(parts.begin());
    }
    for (const std::string& p : parts) {
        std::string folded, why;
        if (isValidName(p, &folded, &why)) {
            comps.push_back(folded);
            continue;
        }
        // A name ProDOS 8 would not create can still be ON the disk — A2osX
        // writes `.PROFILE` — and must stay reachable to read or remove. Any
        // 1-15 printable ASCII characters are accepted for LOOKUP; creating
        // an entry re-checks the leaf strictly (`requireCreatable`).
        const bool printable = !p.empty() && p.size() <= 15 &&
            std::all_of(p.begin(), p.end(), [](char c) { return c > ' ' && c < 0x7F; });
        if (!printable) {
            error = "bad name: " + why;
            return false;
        }
        comps.push_back(p);
    }
    return true;
}

namespace {
bool requireCreatable(const std::string& leaf, std::string& error)
{
    std::string why;
    if (isValidName(leaf, nullptr, &why)) return true;
    error = "bad name: " + why;
    return false;
}
} // namespace

bool ProDOSDisk::dirChain(uint32_t key, bool isRoot, std::vector<uint32_t>& blocks,
                          std::string& error) const
{
    blocks.clear();
    if (key <= kVolDirKey - 1 || key >= totalBlocks_ || (!isRoot && key == kVolDirKey)) {
        error = "directory key block " + std::to_string(key) + " is outside the volume";
        return false;
    }
    const uint8_t* h = blockPtr(key) + 4;
    const uint8_t want = isRoot ? kVolumeHeader : kSubdirHeader;
    if ((h[0] >> 4) != want) {
        error = "block " + std::to_string(key) + " holds no " +
                (isRoot ? "volume directory" : "subdirectory") + " header";
        return false;
    }
    if (h[hEntryLength] != kEntryLength || (h[hEntriesPerBlock] != kEntriesPerBlock && !(catalogOnly_ && h[hEntriesPerBlock] == 12))) {
        error = "directory at block " + std::to_string(key) +
                " does not use $27-byte entries, 13 per block";
        return false;
    }
    // [B] TRM § B.2.1: follow next pointers to 0. Bounded by the volume:
    // a block seen twice is a cycle.
    std::vector<bool> seen(totalBlocks_, false);
    uint32_t b = key;
    while (b != 0) {
        if (b < kVolDirKey || b >= totalBlocks_) {
            error = "directory chain points at block " + std::to_string(b) +
                    ", outside the volume";
            return false;
        }
        if (seen[b]) {
            error = "directory chain loops back to block " + std::to_string(b);
            return false;
        }
        seen[b] = true;
        blocks.push_back(b);
        b = rd16(blockPtr(b) + 2);
    }
    return true;
}

bool ProDOSDisk::find(const DirRef& dir, const std::string& name, Slot& at, bool& found,
                      std::string& error) const
{
    found = false;
    std::vector<uint32_t> chain;
    if (!dirChain(dir.key, dir.isRoot, chain, error)) return false;
    for (uint32_t b : chain) {
        for (unsigned i = (b == dir.key ? 1u : 0u); i < blockPtr(dir.key)[4 + hEntriesPerBlock]; ++i) {
            const Slot s{b, i};
            const uint8_t* e = entryPtr(s);
            if (!active(e)) continue;
            if (sameName(entryName(e), name)) {
                at = s;
                found = true;
                return true;
            }
        }
    }
    return true;
}

bool ProDOSDisk::descend(const std::vector<std::string>& comps, std::size_t count,
                         DirRef& dir, std::string& error) const
{
    dir = DirRef{};
    for (std::size_t i = 0; i < count; ++i) {
        Slot at;
        bool found = false;
        if (!find(dir, comps[i], at, found, error)) return false;
        if (!found) {
            error = comps[i] + ": no such directory";
            return false;
        }
        const uint8_t* e = entryPtr(at);
        if ((e[eStorage] >> 4) != kSubdirEntry) {
            error = comps[i] + " is not a directory";
            return false;
        }
        dir.key    = rd16(e + eKey);
        dir.isRoot = false;
        dir.entry  = at;
    }
    return true;
}

bool ProDOSDisk::resolveParent(const std::string& path, DirRef& dir, std::string& leaf,
                               std::string& error) const
{
    std::vector<std::string> comps;
    if (!splitPath(path, comps, error)) return false;
    if (comps.empty()) {
        error = "no file name in '" + path + "'";
        return false;
    }
    if (!descend(comps, comps.size() - 1, dir, error)) return false;
    leaf = comps.back();
    return true;
}

bool ProDOSDisk::fileBlocks(const uint8_t* e, std::vector<uint32_t>& blocks,
                            std::string& error, bool swappedIndex) const
{
    blocks.clear();
    const uint8_t storage = static_cast<uint8_t>(e[eStorage] >> 4);
    const uint32_t key = rd16(e + eKey);
    const std::string name = entryName(e);
    auto inRange = [&](uint32_t b, const char* what) {
        if (b == 0 || b >= totalBlocks_) {
            error = name + ": " + what + " " + std::to_string(b) + " is outside the volume";
            return false;
        }
        return true;
    };
    if (!inRange(key, "key block")) return false;
    // An index block's 256 pointers ([B] TRM § B.3.3 / B.3.7). A tree's
    // master index uses at most 128 of them (§ B.3.4), but every non-zero
    // one is a block the file holds as far as the bit map is concerned.
    auto walkIndex = [&](uint32_t idxBlock, bool isMaster) {
        const uint8_t* idx = blockPtr(idxBlock);
        for (unsigned i = 0; i < 256; ++i) {
            const uint32_t p = indexEntry(idx, i, swappedIndex);
            if (p == 0) continue;
            if (!inRange(p, isMaster ? "index block" : "data block")) return false;
            blocks.push_back(p);
        }
        return true;
    };
    // One fork: a seedling, sapling or tree rooted at `root`.
    auto fork = [&](uint8_t type, uint32_t root) {
        if (!inRange(root, "key block")) return false;
        blocks.push_back(root);
        if (type == kSeedling) return true;
        if (type == kSapling) return walkIndex(root, false);
        if (type == kTree) {
            const uint8_t* master = blockPtr(root);
            for (unsigned g = 0; g < 256; ++g) {
                const uint32_t sub = indexEntry(master, g, swappedIndex);
                if (sub == 0) continue;
                if (!inRange(sub, "index block")) return false;
                blocks.push_back(sub);
                if (!walkIndex(sub, false)) return false;
            }
            return true;
        }
        error = name + ": storage type " + hex(type) + " is not a standard file";
        return false;
    };
    if (storage == kSeedling || storage == kSapling || storage == kTree)
        return fork(storage, key);
    if (storage == kExtended) {
        // [B] TN #25: the extended key block holds two mini-entries, the
        // data fork's at +$000 and the resource fork's at +$100, each
        // storage_type (byte), key_block (word), blocks_used (word), EOF
        // (3 bytes) — every fork a standard seedling / sapling / tree.
        blocks.push_back(key);
        const uint8_t* xk = blockPtr(key);
        for (const unsigned off : {0x000u, 0x100u})
            if (!fork(xk[off], rd16(xk + off + 1))) {
                error += off ? " (resource fork)" : " (data fork)";
                return false;
            }
        return true;
    }
    if (storage == kPascalArea) {
        // [B] TN #25: key_pointer is the first block of the area (TOTAL_BLOCKS
        // - 2 as created), blocks_used is 2, and "when PPM expands or
        // contracts the Pascal area, blocks_used and key_pointer are updated
        // accordingly". [B] The same note (Apple II Technical Notes, March
        // 1993 CD, docs/Apple 2 Tech Notes 1993 03.pdf p. 674-675): "As
        // ProDOS stores files non-contiguously up from the bottom, PPM
        // creates pseudo-volumes contiguously down from the end of the
        // ProFile" — so the area is the contiguous run key .. key +
        // blocks_used - 1. [B] Apple II Pascal ProFile Manager Manual
        // (archive.org a2ppfmm), p. 18 Figure 2-2 and p. 19 (page images
        // read): "ProDOS uses file space at one end of the ProFile, and
        // Pascal uses space at the other end"; a new pseudo-volume is made
        // by "moving the volume directory into the unused space" (down).
        // [C] An area PPM EXPANDED still ends at TOTAL_BLOCKS - 1: Willi
        // Kusche's PPMEXAMP.ZIP (Asimov, images/programming/pascal/, 2016),
        // member PDUCSD12.PO (sha256 a8630521…26f2bf), whose
        // PASCAL.AREA PPM grew to four 280-block pseudo-volumes: key 64413,
        // blocks_used 1122, last block 65534 of 65535; the header at key
        // reads PSEUDO_DEVICE_LENGTH 1122, CUR_NUM_VOLS 4, "PPM", and the
        // four volumes run back to back from key + 2 to the last block.
        // [B] TN #25: VDIR[0] is that header, "PPM" its "special validity
        // check", and each REGULAR entry holds START "and LENGTH" (the
        // prose; the image shows 8-byte entries, LENGTH the second word).
        // So `verify` refuses an area that does not end on the last block,
        // carries no "PPM" header, or lists a pseudo-volume outside its
        // own blocks: ProDOS could hand those blocks to a new file. [F]
        // Still unseen: an area after a PPM contract or Krunch (the end is
        // presumed to stay put — TN #25 updates key_pointer and blocks_used
        // together). Settled by: such an image, or PPM's code. A refusal
        // leaves the image byte-identical; reading is never refused.
        const uint32_t used = rd16(e + eBlocks);
        if (used < 2 || key + used > totalBlocks_) {
            error = name + ": Pascal area of " + std::to_string(used) + " blocks from " +
                    std::to_string(key) + " is outside the volume";
            return false;
        }
        if (key + used != totalBlocks_) {
            error = name + ": Pascal area ends at block " + std::to_string(key + used - 1) +
                    ", not at the volume's last block " + std::to_string(totalBlocks_ - 1);
            return false;
        }
        const uint8_t* vdir = blockPtr(key);
        const uint32_t vols = rd16(vdir + 2);
        if (std::memcmp(vdir + 4, "\x03PPM", 4) != 0 || rd16(vdir) > used || vols > 31) {
            error = name + ": no valid Pascal ProFile Manager header at block " +
                    std::to_string(key);
            return false;
        }
        for (uint32_t v = 1; v <= vols; ++v) {
            const uint32_t start = rd16(vdir + v * 8), length = rd16(vdir + v * 8 + 2);
            if (start < key + 2 || start + length > key + used) {
                error = name + ": pseudo-volume " + std::to_string(v) + " (blocks " +
                        std::to_string(start) + "+" + std::to_string(length) +
                        ") lies outside the Pascal area";
                return false;
            }
        }
        for (uint32_t b = key; b < key + used; ++b) blocks.push_back(b);
        return true;
    }
    error = name + ": storage type " + hex(storage) + " is not a standard file";
    return false;
}

bool ProDOSDisk::verify(std::string& error) const
{
    return scan(error, nullptr);
}

bool ProDOSDisk::audit(std::vector<uint32_t>& lost, std::string& error,
                       std::vector<std::string>* fragmented) const
{
    lost.clear();
    if (fragmented) fragmented->clear();
    return scan(error, &lost, fragmented);
}

bool ProDOSDisk::scan(std::string& error, std::vector<uint32_t>* lost, std::vector<std::string>* fragmented) const
{
    if (image_.empty()) {
        error = "no volume open";
        return false;
    }
    std::vector<uint8_t> claimed(totalBlocks_, 0);
    auto claim = [&](uint32_t b, const std::string& owner) {
        if (b >= totalBlocks_) {
            error = owner + " uses block " + std::to_string(b) + ", outside the volume";
            return false;
        }
        if (claimed[b]) {
            error = "block " + std::to_string(b) + " is used twice (again by " + owner + ")";
            return false;
        }
        claimed[b] = 1;
        if (isFree(b)) {
            error = "block " + std::to_string(b) + " is used by " + owner +
                    " but the volume bit map marks it free";
            return false;
        }
        return true;
    };
    // [B] TRM § B.1: blocks 0-1 (loader) and the bit map are the volume's own.
    if (!claim(0, "the boot loader") || !claim(1, "the boot loader")) return false;
    for (uint32_t i = 0; i < bitmapBlocks(); ++i)
        if (!claim(bitmapPtr_ + i, "the volume bit map")) return false;

    // Explicit stack, not recursion: a crafted volume can nest thousands of
    // directories. Each directory block is claimed once, so a key pointer
    // aliasing an ancestor ends the walk with an error, never a loop.
    struct Pending { uint32_t key; bool isRoot; std::string path; };
    std::vector<Pending> stack{{kVolDirKey, true, "/" + volumeName()}};
    std::vector<uint32_t> chain, blocks;
    while (!stack.empty()) {
        const Pending dir = stack.back();
        stack.pop_back();
        if (!dirChain(dir.key, dir.isRoot, chain, error)) {
            error = dir.path + ": " + error;
            return false;
        }
        for (uint32_t b : chain)
            if (!claim(b, "directory " + dir.path)) return false;
        unsigned live = 0;
        uint32_t previous = 0;
        for (uint32_t b : chain) {
            if (lost && rd16(blockPtr(b)) != previous) { error = "Broken directory back link"; return false; }
            previous = b;
            for (unsigned i = (b == dir.key ? 1u : 0u); i < blockPtr(dir.key)[4 + hEntriesPerBlock]; ++i) {
                const uint8_t* e = entryPtr(Slot{b, i});
                if (!active(e)) continue;
                ++live;
                if (lost && rd16(e + eHeaderPtr) != dir.key) { error = "Wrong header pointer"; return false; }
                const uint8_t storage = static_cast<uint8_t>(e[eStorage] >> 4);
                const std::string path = dir.path + "/" + entryName(e);
                if (storage == kSubdirEntry) {
                    const auto key = rd16(e + eKey);
                    if (lost) {
                        if (key >= totalBlocks_) { error = "Invalid subdirectory"; return false; }
                        const auto* header = blockPtr(key) + 4;
                        if (rd16(header+hParentPtr) != b || header[hParentEntry] != i+1 ||
                            header[hParentEntryLen] != kEntryLength) {
                            error = "Wrong parent pointer in " + path;
                            return false;
                        }
                    }
                    stack.push_back({key, false, path});
                } else if (storage == kSeedling || storage == kSapling || storage == kTree ||
                           storage == kExtended || storage == kPascalArea) {
                    // $5 and $4 are TN #25's (fileBlocks): an IIgs System
                    // disk holds extended files, and refusing them blocked
                    // every write to it (bug hunt 2026-11-07).
                    if (!fileBlocks(e, blocks, error)) return false;
                    if (lost && blocks.size() != rd16(e + eBlocks)) { error = "Block count mismatch in " + path; return false; }
                    if (fragmented && !blocks.empty()) {
                        auto sorted = blocks;
                        std::sort(sorted.begin(), sorted.end());
                        size_t runs = 1;
                        for (size_t j = 1; j < sorted.size(); ++j)
                            if (sorted[j] != sorted[j-1]+1) ++runs;
                        if (runs > 1) fragmented->push_back(path+" · "+std::to_string(runs)+" block ranges");
                    }
                    for (uint32_t fb : blocks)
                        if (!claim(fb, path)) return false;
                } else {
                    // Any other storage type: which blocks it owns is in no
                    // document, so nothing may be allocated while it is there.
                    error = path + " has storage type " + hex(storage) +
                            ", which this tool does not follow";
                    return false;
                }
            }
        }
        if (lost && live != rd16(blockPtr(dir.key)+4+hFileCount)) {
            error = "File count mismatch in " + dir.path;
            return false;
        }
    }
    if (lost) for (uint32_t b = 0; b < totalBlocks_; ++b)
        if (!claimed[b] && !isFree(b)) lost->push_back(b);
    return true;
}

bool ProDOSDisk::reclaimLost(std::string& error)
{
    std::vector<uint32_t> lost;
    if (catalogOnly_ || !audit(lost, error)) return false;
    for (auto block : lost) setFree(block, true);
    return verify(error);
}

// The lower-case word goes with the old name. [B] GS/OS Technical Note #8 (page image):
// entry +$1C, volume header +$1A; bit 15 set makes the other 15 bits case flags.
static void replaceName(uint8_t* e, const std::string& name, std::size_t caseWord = eVersion)
{
    if (e[caseWord+1] & 0x80) wr16(e+caseWord, 0);
    e[0] = uint8_t((e[0] & 0xf0) | name.size());
    std::memset(e+1, 0, 15);
    std::memcpy(e+1, name.data(), name.size());
}

bool ProDOSDisk::renameVolume(const std::string& name, std::string& error)
{
    std::string folded;
    if (catalogOnly_ || !verify(error) || !isValidName(name, &folded, &error)) return false;
    replaceName(blockPtr(kVolDirKey)+4, folded, 0x16);
    return true;
}

bool ProDOSDisk::editEntry(const std::string& path, const Entry& revised, std::string& error, bool dateParents)
{
    DirRef dir;
    Slot at;
    std::string leaf;
    bool found = false;
    if (catalogOnly_ || !verify(error) || !resolveParent(path, dir, leaf, error) ||
        !find(dir, leaf, at, found, error)) return false;
    if (!found) { error = "Entry missing"; return false; }
    auto* e = entryPtr(at);
    const auto old = decodeEntry(e);
    if (!old.isDirectory && (old.storageType > kTree || revised.fileType == kDirFileType)) {
        error = "Only standard files can be edited"; return false;
    }
    if (!sameName(revised.name, old.name)) {
        std::string name;
        Slot collision;
        if (!(old.access & 0x40)) { error = "Rename disabled"; return false; }
        if (!isValidName(revised.name, &name, &error) || !find(dir, name, collision, found, error)) return false;
        if (found) { error = "Name already exists"; return false; }
        if (old.isDirectory) {
            auto* header = blockPtr(old.keyPointer)+4;
            if (rd16(header+hParentPtr) != at.block || header[hParentEntry] != at.index+1) {
                error = "Wrong subdirectory parent"; return false;
            }
            replaceName(header, name);
        }
        replaceName(e, name);
    }
    if (!old.isDirectory) {
        e[eType] = revised.fileType;
        wr16(e+eAux, revised.auxType);
    }
    e[eAccess] = revised.access;
    writeStamp(e+eModified, revised.modDate, revised.modTime);
    writeStamp(e+eCreated, revised.createDate, revised.createTime);
    if (dateParents) stampAncestors(dir);
    return true;
}

// Transfer the directory record only. Neither fork nor index blocks move.
bool ProDOSDisk::relocate(const std::string& path, const std::string& destination, std::string& error)
{
    DirRef from, to;
    Slot src, dst;
    std::string name;
    std::vector<std::string> components;
    std::vector<uint32_t> lost;
    bool found = false;
    if (catalogOnly_ || !audit(lost,error) || !resolveParent(path,from,name,error) ||
        !find(from,name,src,found,error)) return false;
    if (!found) { error = name + ": no such file"; return false; }
    allocCursor_ = 0;   // as every mutator: a failed write left it past the free blocks
    if (!splitPath(destination,components,error) ||
        !descend(components,components.size(),to,error)) return false;
    const auto* record = entryPtr(src);
    const auto file = decodeEntry(record);
    if ((file.access & 0xc0) != 0xc0 || (file.isDirectory && file.locked()) ||
        (!from.isRoot && !(entryPtr(from.entry)[eAccess] & kAccessWrite)) ||
        (!to.isRoot && !(entryPtr(to.entry)[eAccess] & kAccessWrite))) {
        error = "Move disabled by access flags";
        return false;
    }
    if (!find(to,name,dst,found,error)) return false;
    if (found) { error = "Destination already exists"; return false; }
    if (file.isDirectory) {
        for (size_t n = 1; n <= components.size(); ++n) {
            DirRef ancestor;
            if (!descend(components,n,ancestor,error)) return false;
            if (ancestor.key == file.keyPointer) { error = "Cannot move into own subtree"; return false; }
        }
    }
    auto before = image_;
    if (freeSlot(to,dst,error) && adjustFileCount(to.key,1,error) && adjustFileCount(from.key,-1,error)) {
        auto* out = entryPtr(dst);
        std::memcpy(out,entryPtr(src),kEntryLength);
        wr16(out+eHeaderPtr,to.key);
        entryPtr(src)[eStorage] = 0;
        if (file.isDirectory) {
            auto* header = blockPtr(file.keyPointer)+4;
            wr16(header+hParentPtr,dst.block);
            header[hParentEntry] = uint8_t(dst.index+1);
        }
        if (audit(lost,error)) { stampAncestors(from); stampAncestors(to); return true; }
    }
    image_.swap(before);
    return false;
}

bool ProDOSDisk::reorder(const std::string& directory, const std::vector<std::string>& names, std::string& error)
{
    std::vector<uint32_t> chain, lost;
    std::vector<std::string> comps;
    DirRef dir;
    if (catalogOnly_ || !audit(lost, error) || !splitPath(directory, comps, error) ||
        !descend(comps, comps.size(), dir, error) || !dirChain(dir.key, dir.isRoot, chain, error)) return false;
    if (!dir.isRoot && !(entryPtr(dir.entry)[eAccess]&2)) { error = "Directory locked"; return false; }
    std::vector<Slot> slots, order;
    for (auto b : chain) for (unsigned i = b == dir.key ? 1 : 0; i < kEntriesPerBlock; ++i)
        if (active(entryPtr({b,i}))) slots.push_back({b,i});
    if (slots.size() != names.size()) { error = "Directory changed"; return false; }
    std::set<std::string> seen;
    for (const auto& name : names) {
        Slot slot;
        bool found = false;
        if (!find(dir, name, slot, found, error) || !found ||
            !seen.insert(entryName(entryPtr(slot))).second) { error = "Ambiguous directory order"; return false; }
        const auto ent = decodeEntry(entryPtr(slot));
        if (ent.isDirectory && ent.locked()) { error = "Subdirectory locked"; return false; }
        order.push_back(slot);
    }
    auto before = image_;
    for (size_t i = 0; i < slots.size(); ++i) {
        auto* e = entryPtr(slots[i]);
        std::memcpy(e, before.data()+(entryPtr(order[i])-image_.data()), kEntryLength);
        if ((e[0]>>4) == kSubdirEntry) {
            auto* h = blockPtr(rd16(e+eKey))+4;
            wr16(h+hParentPtr, slots[i].block);
            h[hParentEntry] = uint8_t(slots[i].index+1);
        }
    }
    if (audit(lost, error)) return true;
    image_.swap(before);
    return false;
}

bool ProDOSDisk::deletedFiles(const std::string& directory, std::vector<DeletedFile>& files, std::string& error) const
{
    files.clear();
    std::vector<std::string> comps;
    std::vector<uint32_t> chain;
    DirRef dir;
    if (!verify(error) || !splitPath(directory, comps, error) ||
        !descend(comps, comps.size(), dir, error) || !dirChain(dir.key, dir.isRoot, chain, error)) return false;
    std::map<uint32_t, std::set<unsigned>> claims;   // block -> the entries that name it
    unsigned entry = 0;
    for (auto b : chain) for (unsigned i = b == dir.key ? 1 : 0; i < blockPtr(dir.key)[4+hEntriesPerBlock]; ++i) {
        const auto* e = entryPtr({b,i});
        if (e[0] || !e[1] || rd16(e+eHeaderPtr) != dir.key) continue;
        DeletedFile candidate;
        static_cast<Entry&>(candidate) = decodeEntry(e);
        candidate.name.assign(reinterpret_cast<const char*>(e+1), 15);
        candidate.name.resize(candidate.name.find('\0') == std::string::npos ? 15 : candidate.name.find('\0'));
        // Deletion clears the storage nibble. Only infer the standard layout
        // if its allocation count and every surviving pointer agree.
        candidate.storageType = candidate.eof <= 512 ? kSeedling :
                                candidate.eof <= 256*512 ? kSapling : kTree;
        if (!isValidName(candidate.name)) continue;
        // Exchanged pages first: what every ProDOS since 1.3 leaves. Both
        // often fit on a large, mostly empty volume, and nothing on the disk
        // says which is right. One that fits but for a reused block is no
        // longer offered, yet it still casts the doubt.
        std::vector<uint32_t> swapped, plain;
        candidate.swappedIndex = true;
        const bool swappedFits = deletedBlocks(candidate,swapped);
        const bool swappedChain = deletedChain(candidate,swapped);
        candidate.swappedIndex = false;
        const bool plainFits = deletedBlocks(candidate,plain);
        const bool plainChain = deletedChain(candidate,plain);
        if (!swappedFits && !plainFits) continue;
        ++entry;
        candidate.doubtful = swappedChain && plainChain && swapped != plain;
        const auto add = [&](const std::vector<uint32_t>& blocks, bool isSwapped) {
            candidate.swappedIndex = isSwapped;
            for (auto block : blocks) claims[block].insert(entry);
            files.push_back(candidate);
        };
        if (swappedFits && swapped != plain) add(swapped,true);
        if (plainFits) add(plain,false);
    }
    // Two deleted files on one block: at most one still has its bytes, and the
    // disk does not say which. ProDOS takes the first free block, so a file
    // just deleted often sits on an older one's: both are offered, doubtful.
    for (size_t i = 0; i < files.size(); ++i) {
        std::vector<uint32_t> blocks;
        deletedBlocks(files[i],blocks);
        for (auto block : blocks) if (claims[block].size() > 1) files[i].doubtful = true;
    }
    return true;
}

bool ProDOSDisk::deletedBlocks(const DeletedFile& file, std::vector<uint32_t>& blocks) const
{
    return deletedChain(file,blocks) &&
           std::all_of(blocks.begin(),blocks.end(),[&](uint32_t b){return isFree(b);});
}

bool ProDOSDisk::deletedChain(const DeletedFile& file, std::vector<uint32_t>& blocks) const
{
    if (file.fileType == kDirFileType || file.storageType < kSeedling || file.storageType > kTree ||
        !file.keyPointer || file.keyPointer >= totalBlocks_ || !isFree(file.keyPointer) ||
        file.eof > 0xffffff) return false;
    uint8_t raw[kEntryLength]{};
    raw[eStorage] = file.storageType << 4;
    wr16(raw+eKey,file.keyPointer);
    std::string error;
    // `blocks` stays in file order: deletedFiles compares two readings.
    if (!fileBlocks(raw,blocks,error,file.swappedIndex) || blocks.size() != file.blocksUsed) return false;
    auto sorted = blocks;
    std::sort(sorted.begin(),sorted.end());
    return std::adjacent_find(sorted.begin(),sorted.end()) == sorted.end();
}

bool ProDOSDisk::readDeleted(const DeletedFile& file, std::vector<uint8_t>& data, std::string& error) const
{
    data.clear();
    std::vector<uint32_t> blocks;
    if (!deletedBlocks(file,blocks)) { error = "Blocks unavailable"; return false; }
    return readData(file,DirRef{},data,error,file.swappedIndex);
}

// -------------------------------------------------------------------- reads

bool ProDOSDisk::list(const std::string& dirPath, std::vector<Entry>& out,
                      std::string& error) const
{
    out.clear();
    if (image_.empty()) { error = "no volume open"; return false; }
    std::vector<std::string> comps;
    if (!splitPath(dirPath, comps, error)) return false;
    DirRef dir;
    if (!descend(comps, comps.size(), dir, error)) return false;
    std::vector<uint32_t> chain;
    if (!dirChain(dir.key, dir.isRoot, chain, error)) return false;
    for (uint32_t b : chain)
        for (unsigned i = (b == dir.key ? 1u : 0u); i < blockPtr(dir.key)[4 + hEntriesPerBlock]; ++i) {
            const uint8_t* e = entryPtr(Slot{b, i});
            if (active(e)) out.push_back(decodeEntry(e));
        }
    return true;
}

bool ProDOSDisk::readFile(const std::string& path, std::vector<uint8_t>& data, Entry* info,
                          std::string& error) const
{
    data.clear();
    if (image_.empty()) { error = "no volume open"; return false; }
    DirRef dir;
    std::string leaf;
    if (!resolveParent(path, dir, leaf, error)) return false;
    Slot at;
    bool found = false;
    if (!find(dir, leaf, at, found, error)) return false;
    if (!found) { error = leaf + ": no such file"; return false; }
    const uint8_t* e = entryPtr(at);
    const Entry ent = decodeEntry(e);
    if (ent.isDirectory) { error = leaf + " is a directory"; return false; }
    if (ent.storageType != kSeedling && ent.storageType != kSapling &&
        ent.storageType != kTree) {
        error = leaf + ": storage type " + hex(ent.storageType) + " is not supported";
        return false;
    }
    if (!readData(ent,dir,data,error)) return false;
    if (info) *info = ent;
    return true;
}

bool ProDOSDisk::readData(const Entry& ent, const DirRef& dir, std::vector<uint8_t>& data,
                          std::string& error, bool swappedIndex) const
{
    const auto& leaf = ent.name;
    const uint32_t key = ent.keyPointer;
    if (key == 0 || key >= totalBlocks_) {
        error = leaf + ": key block " + std::to_string(key) + " is outside the volume";
        return false;
    }
    std::vector<uint8_t> claimed(totalBlocks_, 0);
    claimed[0] = claimed[1] = 1;
    for (uint32_t i = 0; i < bitmapBlocks(); ++i) claimed[bitmapPtr_ + i] = 1;
    std::vector<uint32_t> directory;
    if (!dirChain(kVolDirKey, true, directory, error)) return false;
    for (const auto block : directory) claimed[block] = 1;
    if (!dir.isRoot) {
        if (!dirChain(dir.key, false, directory, error)) return false;
        for (const auto block : directory) claimed[block] = 1;
    }
    const auto claim = [&](uint32_t block, const char* role) {
        if (block >= totalBlocks_ || claimed[block]) {
            error = leaf + ": " + role + " " + std::to_string(block) +
                    (block >= totalBlocks_ ? " is outside the volume" : " is already in use");
            data.clear();
            return false;
        }
        claimed[block] = 1;
        return true;
    };
    if (!claim(key, "key block")) return false;
    // EOF is 24-bit, so this allocation is bounded at 16 MiB whatever the
    // image says.
    const uint32_t eof = ent.eof;
    const uint32_t nBlocks = (eof + kBlockBytes - 1) / kBlockBytes;
    data.assign(eof, 0);
    auto copyBlock = [&](uint32_t fileBlock, uint32_t diskBlock) {
        const std::size_t off = std::size_t(fileBlock) * kBlockBytes;
        const std::size_t len = std::min<std::size_t>(kBlockBytes, data.size() - off);
        std::memcpy(data.data() + off, blockPtr(diskBlock), len);
    };
    if (ent.storageType == kSeedling) {
        // A seedling with EOF past 512 is sparse beyond its one block.
        if (eof > 0) copyBlock(0, key);
    } else if (ent.storageType == kSapling) {
        // [C] ProDOS 1.1.1 to 2.4.3, run: SET_EOF past 128K leaves a sapling
        // a sapling, and the part its 256 entries do not reach reads as zeros
        // (ProDOSVolume.cpp decodes it the same way).
        const uint8_t* idx = blockPtr(key);
        for (uint32_t i = 0; i < std::min<uint32_t>(nBlocks, 256); ++i) {
            const uint32_t p = indexEntry(idx, i, swappedIndex);
            if (p == 0) continue;                       // [B] TRM § B.3.6 hole
            if (!claim(p, "data block")) return false;
            copyBlock(i, p);
        }
    } else {
        const uint8_t* master = blockPtr(key);
        for (uint32_t i = 0; i < nBlocks; ++i) {
            const uint32_t sub = indexEntry(master, i / 256, swappedIndex);   // i/256 <= 127
            if (sub == 0) { i |= 255; continue; }       // a whole hole of 256 blocks
            if (i % 256 == 0 && !claim(sub, "index block")) return false;
            const uint32_t p = indexEntry(blockPtr(sub), i % 256, swappedIndex);
            if (p == 0) continue;
            if (!claim(p, "data block")) return false;
            copyBlock(i, p);
        }
    }
    return true;
}

// ---------------------------------------------------------------- mutation

bool ProDOSDisk::allocate(uint32_t& block, std::string& error)
{
    // [B] TRM § B.3.1: "when a new block is needed ProDOS always allocates
    // the first unused block in the volume bit map". The cursor only skips
    // what this same operation already took (frees happen before allocation).
    const uint32_t ownEnd = bitmapPtr_ + bitmapBlocks();
    for (uint32_t b = allocCursor_; b < totalBlocks_; ++b) {
        if (!isFree(b)) continue;
        if (b < ownEnd) {
            error = "the volume bit map marks block " + std::to_string(b) +
                    " free, but it belongs to the volume's own structure";
            return false;
        }
        setFree(b, false);
        std::memset(blockPtr(b), 0, kBlockBytes);
        allocCursor_ = b + 1;
        block = b;
        return true;
    }
    error = "disk full";
    return false;
}

bool ProDOSDisk::adjustFileCount(uint32_t dirKey, int delta, std::string& error)
{
    uint8_t* h = blockPtr(dirKey) + 4;
    const uint32_t count = rd16(h + hFileCount);
    if (delta < 0 && count == 0) {
        error = "directory file_count is already 0; the directory is inconsistent";
        return false;
    }
    if (delta > 0 && count == 0xFFFF) {
        error = "directory file_count would overflow";
        return false;
    }
    wr16(h + hFileCount, delta < 0 ? count - 1 : count + 1);
    return true;
}

bool ProDOSDisk::freeSlot(const DirRef& dir, Slot& at, std::string& error)
{
    std::vector<uint32_t> chain;
    if (!dirChain(dir.key, dir.isRoot, chain, error)) return false;
    for (uint32_t b : chain)
        for (unsigned i = (b == dir.key ? 1u : 0u); i < kEntriesPerBlock; ++i)
            if (!active(entryPtr(Slot{b, i}))) {
                at = Slot{b, i};
                return true;
            }
    if (dir.isRoot) {
        // [B] Beneath Apple ProDOS p. 6-60 (page image), error $49: "Unlike subdirectories,
        // the Volume Directory is of a fixed size (51 entries) and cannot be
        // extended."
        error = "the volume directory is full (" +
                std::to_string(chain.size() * kEntriesPerBlock - 1) +
                " entries) and cannot grow";
        return false;
    }
    // A subdirectory grows by one block, linked at the end of its chain
    // ([B] TRM § B.2.1), and its entry in the parent counts it: blocks_used
    // includes "the blocks containing subdirectory information" (§ B.2.4),
    // and the directory file's EOF is its length in bytes. ProDOS finds that
    // entry through the header's parent_pointer / parent_entry_number
    // (§ B.2.3); if they do not name the entry the path went through, the
    // directory is inconsistent and is not touched.
    const uint8_t* h = blockPtr(dir.key) + 4;
    if (rd16(h + hParentPtr) != dir.entry.block ||
        h[hParentEntry] != dir.entry.index + 1 || h[hParentEntryLen] != kEntryLength) {
        error = "subdirectory header at block " + std::to_string(dir.key) +
                " does not point back at its entry; not extending it";
        return false;
    }
    uint32_t nb = 0;
    if (!allocate(nb, error)) return false;
    const uint32_t last = chain.back();
    wr16(blockPtr(last) + 2, nb);
    wr16(blockPtr(nb), last);
    wr16(blockPtr(nb) + 2, 0);
    uint8_t* pe = entryPtr(dir.entry);
    const uint32_t used = uint32_t(chain.size()) + 1;
    wr16(pe + eBlocks, used);
    wr24(pe + eEof, used * kBlockBytes);
    at = Slot{nb, 0};
    return true;
}

bool ProDOSDisk::writeData(const std::vector<uint8_t>& data, uint8_t& storage, uint32_t& key,
                           uint32_t& blocksUsed, std::string& error, bool sparse)
{
    const uint32_t size = static_cast<uint32_t>(data.size());
    // [B] TRM § B.3.6: "If you create a file with an EOF of $0, ProDOS
    // allocates only the key block (a data block)" — so even an empty file
    // has one data block. Every 512-byte chunk is allocated, zeros included:
    // that is what a sequential WRITE does (§ B.3.6 allocates "those data
    // blocks that have had data written to them"); holes only appear when a
    // program moves the MARK past unwritten blocks.
    const uint32_t nData = std::max<uint32_t>(1, (size + kBlockBytes - 1) / kBlockBytes);
    std::vector<uint32_t> dataBlocks(nData, 0);
    auto copyChunk = [&](uint32_t i) {
        const std::size_t off = std::size_t(i) * kBlockBytes;
        if (off >= data.size()) return;
        const std::size_t len = std::min<std::size_t>(kBlockBytes, data.size() - off);
        std::memcpy(blockPtr(dataBlocks[i]), data.data() + off, len);
    };
    uint32_t written = 0;
    // A hole: no block, and the index entry stays 0.
    auto hole = [&](uint32_t i) {
        if (!sparse || i == 0) return false;
        const auto from = data.begin() + std::ptrdiff_t(std::size_t(i) * kBlockBytes);
        const auto to = data.begin() + std::ptrdiff_t(std::min(data.size(), (std::size_t(i) + 1) * kBlockBytes));
        return std::all_of(from, to, [](uint8_t b) { return b == 0; });
    };
    // Allocation order follows the growth TRM § B.3.1 describes for a file
    // written from the start: data block 0 (the seedling's key), then the
    // index block and data blocks 1-255, then the master index, index block
    // 1 and data block 256, and a new index block each 256 data blocks.
    if (!allocate(dataBlocks[0], error)) return false;
    copyChunk(0);
    if (size <= kSeedlingMax) {
        storage = kSeedling;
        key = dataBlocks[0];
        blocksUsed = 1;
        return true;
    }
    uint32_t index0 = 0;
    if (!allocate(index0, error)) return false;
    setIndexEntry(blockPtr(index0), 0, dataBlocks[0]);
    const uint32_t firstGroupEnd = std::min<uint32_t>(nData, 256);
    for (uint32_t i = 1; i < firstGroupEnd; ++i) {
        if (hole(i)) continue;
        ++written;
        if (!allocate(dataBlocks[i], error)) return false;
        setIndexEntry(blockPtr(index0), i, dataBlocks[i]);
        copyChunk(i);
    }
    if (size <= kSaplingMax) {
        storage = kSapling;
        key = index0;
        blocksUsed = written + 2;
        return true;
    }
    uint32_t master = 0;
    if (!allocate(master, error)) return false;
    setIndexEntry(blockPtr(master), 0, index0);
    uint32_t indexBlocks = 1;
    uint32_t current = index0;
    for (uint32_t i = 256; i < nData; ++i) {
        if (i % 256 == 0) current = 0;
        if (hole(i)) continue;
        ++written;
        if (current == 0) {
            if (!allocate(current, error)) return false;
            setIndexEntry(blockPtr(master), i / 256, current);
            ++indexBlocks;
        }
        if (!allocate(dataBlocks[i], error)) return false;
        setIndexEntry(blockPtr(current), i % 256, dataBlocks[i]);
        copyChunk(i);
    }
    storage = kTree;
    key = master;
    blocksUsed = written + 1 + indexBlocks + 1;
    return true;
}

bool ProDOSDisk::writeFile(const std::string& path, uint8_t fileType, uint16_t auxType,
                           const std::vector<uint8_t>& data, std::string& error, bool sparse)
{
    if (catalogOnly_) { error = "Read-only catalog"; return false; }
    if (image_.empty()) { error = "no volume open"; return false; }
    std::vector<uint8_t> before = image_;
    allocCursor_ = 0;
    if (writeFileImpl(path, fileType, auxType, data, error, sparse)) return true;
    image_.swap(before);
    return false;
}

bool ProDOSDisk::writeFileImpl(const std::string& path, uint8_t fileType, uint16_t auxType,
                               const std::vector<uint8_t>& data, std::string& error, bool sparse)
{
    if (data.size() > kMaxEof) {
        error = "a ProDOS file holds at most 16 777 215 bytes";
        return false;
    }
    if (fileType == kDirFileType) {
        error = "file type $0F is a directory; use makeDirectory";
        return false;
    }
    DirRef dir;
    std::string leaf;
    if (!resolveParent(path, dir, leaf, error)) return false;
    std::string why;
    if (!verify(why)) {
        error = "volume is inconsistent, not writing: " + why;
        return false;
    }
    Slot at;
    bool found = false;
    if (!find(dir, leaf, at, found, error)) return false;
    uint16_t cDate = date_, cTime = time_;
    uint8_t access = kAccessNewFile;
    uint16_t caseWord = 0;
    if (found) {
        uint8_t* e = entryPtr(at);
        const uint8_t storage = static_cast<uint8_t>(e[eStorage] >> 4);
        if (storage == kSubdirEntry) {
            error = leaf + " is a directory";
            return false;
        }
        if (storage != kSeedling && storage != kSapling && storage != kTree) {
            error = leaf + ": storage type " + hex(storage) + " cannot be replaced";
            return false;
        }
        if ((e[eAccess] & kAccessWrite) == 0) {
            error = leaf + " is locked";
            return false;
        }
        // Replacing keeps the entry, its creation stamp and its access
        // byte, plus the backup bit ([B] TRM § B.4.2.3).
        std::vector<uint32_t> old;
        if (!fileBlocks(e, old, error)) return false;
        for (uint32_t b : old) setFree(b, true);
        cDate  = rd16(e + eCreated);
        cTime  = rd16(e + eCreated + 2);
        access = static_cast<uint8_t>(e[eAccess] | kAccessBackup);
        caseWord = rd16(e + eVersion);   // same name: XDOS.E's flush leaves it
    } else {
        if (!requireCreatable(leaf, error)) return false;
        if (!freeSlot(dir, at, error)) return false;
        if (!adjustFileCount(dir.key, +1, error)) return false;
    }
    uint8_t storage = 0;
    uint32_t key = 0, blocksUsed = 0;
    if (dir.key == kVolDirKey && sameName(leaf, "PRODOS")) sparse = false;
    if (!writeData(data, storage, key, blocksUsed, error, sparse)) return false;
    writeEntry(entryPtr(at), leaf, storage, fileType, key, blocksUsed,
               static_cast<uint32_t>(data.size()), cDate, cTime, access, auxType,
               date_, time_, dir.key);
    wr16(entryPtr(at) + eVersion, caseWord);
    stampAncestors(dir);
    return true;
}

// [C] ProDOS 8 2.0.3 XDOS.B (`drevise`, `ripple`): a change in a directory dates
// its entry, and its parent's, up to the volume directory. Only with a date.
void ProDOSDisk::stampAncestors(const DirRef& dir)
{
    if (date_ == 0) return;
    uint32_t key = dir.key;
    for (int depth = 0; depth < 64 && key != kVolDirKey; ++depth) {
        const uint8_t* header = blockPtr(key) + 4;
        const uint32_t block = rd16(header + hParentPtr);
        const unsigned index = header[hParentEntry];
        if (block < kVolDirKey || block >= totalBlocks_ || index == 0 || index > kEntriesPerBlock) return;
        uint8_t* e = entryPtr(Slot{block, index - 1});
        if (e[eStorage] >> 4 != kSubdirEntry || rd16(e + eKey) != key) return;   // not its entry
        writeStamp(e + eModified, date_, time_);
        key = rd16(e + eHeaderPtr);
        if (key < kVolDirKey || key >= totalBlocks_) return;
    }
}

bool ProDOSDisk::removeFile(const std::string& path, std::string& error)
{
    if (catalogOnly_) { error = "Read-only catalog"; return false; }
    if (image_.empty()) { error = "no volume open"; return false; }
    std::vector<uint8_t> before = image_;
    allocCursor_ = 0;
    if (removeFileImpl(path, error)) return true;
    image_.swap(before);
    return false;
}

bool ProDOSDisk::removeFileImpl(const std::string& path, std::string& error)
{
    DirRef dir;
    std::string leaf;
    if (!resolveParent(path, dir, leaf, error)) return false;
    std::string why;
    if (!verify(why)) {
        error = "volume is inconsistent, not removing: " + why;
        return false;
    }
    Slot at;
    bool found = false;
    if (!find(dir, leaf, at, found, error)) return false;
    if (!found) { error = leaf + ": no such file"; return false; }
    uint8_t* e = entryPtr(at);
    if ((e[eAccess] & kAccessDestroy) == 0) {
        // [B] TRM § B.4.2.3: bit 7 is Destroy-Enable.
        error = leaf + " is locked (destroy disabled)";
        return false;
    }
    const uint8_t storage = static_cast<uint8_t>(e[eStorage] >> 4);
    std::vector<uint32_t> blocks;
    if (storage == kPascalArea) {
        // Its blocks are a whole Pascal volume set PPM manages; freeing them
        // from here would leave PPM's header describing space ProDOS reuses.
        error = leaf + " is a Pascal area: remove it with the Pascal ProFile Manager";
        return false;
    }
    if (storage == kSubdirEntry) {
        // [B] TRM § B.2.4: "You cannot delete a subdirectory that contains
        // any files."
        const DirRef sub{rd16(e + eKey), false, at};
        if (!dirChain(sub.key, false, blocks, error)) return false;
        for (uint32_t b : blocks)
            for (unsigned i = (b == sub.key ? 1u : 0u); i < kEntriesPerBlock; ++i)
                if (active(entryPtr(Slot{b, i}))) {
                    error = leaf + " is not empty";
                    return false;
                }
    } else if (!fileBlocks(e, blocks, error)) {
        return false;
    }
    for (uint32_t b : blocks) setFree(b, true);
    // [B] TRM § B.2.4: an inactive entry has a first byte of zero. Only that
    // byte is cleared — the rest is left as it was, which is what lets an
    // undelete utility find the file again.
    // The index blocks are left as they were too, where ProDOS changes them:
    // [B] Worth & Lechner, Supplement to Beneath Apple ProDOS 1.2 and 1.3,
    //     p. 146 (page image): since 1.3 the discarded index blocks are written
    //     back with their two pages exchanged; before, they were zeroed.
    // [C] A sapling and a tree deleted under 1.1.1, 1.2 (Sep 86), 1.9, 2.0.3
    //     and 2.4.3 (its loop: file offset $2D97): up to 1.2 every POINTER of
    //     an index block but its first is zeroed; from 1.3 the pages are
    //     exchanged. `deletedFiles` reads a plain and an exchanged index, and
    //     `deletedChain`'s block count refuses a zeroed one.
    e[eStorage] = 0;
    stampAncestors(dir);
    return adjustFileCount(dir.key, -1, error);
}

bool ProDOSDisk::makeDirectory(const std::string& path, std::string& error)
{
    if (catalogOnly_) { error = "Read-only catalog"; return false; }
    if (image_.empty()) { error = "no volume open"; return false; }
    std::vector<uint8_t> before = image_;
    allocCursor_ = 0;
    if (makeDirectoryImpl(path, error)) return true;
    image_.swap(before);
    return false;
}

bool ProDOSDisk::makeDirectoryImpl(const std::string& path, std::string& error)
{
    DirRef dir;
    std::string leaf;
    if (!resolveParent(path, dir, leaf, error)) return false;
    std::string why;
    if (!verify(why)) {
        error = "volume is inconsistent, not writing: " + why;
        return false;
    }
    Slot at;
    bool found = false;
    if (!find(dir, leaf, at, found, error)) return false;
    if (found) { error = leaf + " already exists"; return false; }
    if (!requireCreatable(leaf, error)) return false;
    if (!freeSlot(dir, at, error)) return false;
    if (!adjustFileCount(dir.key, +1, error)) return false;
    // [B] TRM § 4.4.1 CREATE: "One block (512 bytes) of disk space is
    // allocated, and the entry's key_pointer field is set to indicate that
    // block" — for a directory (storage $D) too.
    uint32_t key = 0;
    if (!allocate(key, error)) return false;
    uint8_t* blk = blockPtr(key);
    wr16(blk, 0);       // [B] TRM § B.2.1: key block has no predecessor
    wr16(blk + 2, 0);   // ... and, alone, no successor
    uint8_t* h = blk + 4;
    h[0] = static_cast<uint8_t>((kSubdirHeader << 4) | leaf.size());
    std::memcpy(h + 1, leaf.data(), leaf.size());
    h[hReserved] = kSubdirMarker;
    writeStamp(h + hCreated, date_, time_);
    h[hVersion]         = 0;
    h[hMinVer]          = 0;
    h[hAccess]          = kAccessHeader;
    h[hEntryLength]     = kEntryLength;
    h[hEntriesPerBlock] = kEntriesPerBlock;
    wr16(h + hFileCount, 0);
    // [B] TRM § B.2.3: parent_pointer = the block holding this directory's
    // entry; parent_entry_number = its number in that block, counted from 1
    // with the key block's header as entry 1 (§ B.2.5's reading loop starts
    // a key block at "entry two" and any other block at entry 1).
    wr16(h + hParentPtr, at.block);
    h[hParentEntry]    = static_cast<uint8_t>(at.index + 1);
    h[hParentEntryLen] = kEntryLength;
    // The entry: file type $0F, blocks_used 1, EOF = the directory file's
    // length (one block), access as CREATE leaves it ($E3, see above).
    writeEntry(entryPtr(at), leaf, kSubdirEntry, kDirFileType, key, 1,
               static_cast<uint32_t>(kBlockBytes), date_, time_, kAccessNewFile, 0,
               date_, time_, dir.key);
    stampAncestors(dir);
    return true;
}

// --------------------------------------------------- 5.25" sector ordering

std::vector<uint8_t> dosOrderToBlockOrder(const std::vector<uint8_t>& dosOrdered)
{
    if (dosOrdered.size() != kDiskette140Bytes) return {};
    std::vector<uint8_t> out(kDiskette140Bytes);
    for (std::size_t t = 0; t < 35; ++t)
        for (std::size_t half = 0; half < 16; ++half)
            std::memcpy(out.data() + t * 4096 + half * 256,
                        dosOrdered.data() + t * 4096 + std::size_t(kHalfToDosSector[half]) * 256,
                        256);
    return out;
}

std::vector<uint8_t> blockOrderToDosOrder(const std::vector<uint8_t>& blockOrdered)
{
    if (blockOrdered.size() != kDiskette140Bytes) return {};
    std::vector<uint8_t> out(kDiskette140Bytes);
    for (std::size_t t = 0; t < 35; ++t)
        for (std::size_t half = 0; half < 16; ++half)
            std::memcpy(out.data() + t * 4096 + std::size_t(kHalfToDosSector[half]) * 256,
                        blockOrdered.data() + t * 4096 + half * 256, 256);
    return out;
}

} // namespace pom2::prodosfs
