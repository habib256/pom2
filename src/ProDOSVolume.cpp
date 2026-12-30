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

#include "ProDOSVolume.h"
#include "HostFileTag.h"
#include "ProDOSHostNameMap.h"
#include "AtomicFileReplace.h"
#include "Logger.h"
#include "Utf8Path.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <ctime>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <unordered_map>
#include <unordered_set>

namespace fs = std::filesystem;

namespace pom2 {

namespace {

constexpr std::size_t kBlockBytes        = 512;
constexpr std::size_t kVolDirEntriesK0   = 12;       // entries in block 2 (after vol header)
constexpr std::size_t kVolDirEntriesKN   = 13;       // entries in blocks 3, 4, 5
constexpr std::size_t kVolDirTotalSlots  = kVolDirEntriesK0 + 3 * kVolDirEntriesKN;  // 51
constexpr std::size_t kEntryLength       = 39;
constexpr std::size_t kSaplingMaxBytes   = 131072;   // 256 blocks × 512
// A tree file has a master index, but EOF is 24-bit: at most 16 MiB - 1.
constexpr std::size_t kTreeMaxBytes      = 0xFFFFFF;
constexpr std::size_t kBootBlocks        = 2;
constexpr std::size_t kVolDirBlocks      = 4;
constexpr std::size_t kBitmapBlock       = 6;
constexpr std::size_t kStructuralBeforeBitmap = kBootBlocks + kVolDirBlocks; // = 6
constexpr std::size_t kMinFirstDataBlock = kStructuralBeforeBitmap + 1;      // = 7
constexpr std::size_t kBlocksPerBitmap   = kBlockBytes * 8;                  // 4096
constexpr std::size_t kMaxVolumeBlocks   = 65535; // ProDOS total_blocks is 16-bit
// [B] ProDOS 8 Technical Note #30 "Sparse Station" (Deatherage, May 1992), text layer
// of the March 1993 Developer CD: a sparse file's EOF is not its block count.
// Logical bytes one build stages and one decode may write to the host. NOT
// the volume capacity: a sparse file costs a few blocks there and its full
// EOF here; the capacity test counts allocated blocks. The
// decode bound stops a crafted volume of many 16 MB seedlings (2026-10-23).
constexpr std::size_t kMaxLogicalBytes   = std::size_t{512} << 20;
// What one decode may READ OUT of the volume — apart from what it may WRITE,
// or a folder of large unchanged files exhausted the write budget (MED-4,
// 2026-11-01). Twice it: the build staged at most that, the guest adds more.
constexpr std::size_t kMaxDecodeReadBytes = 2 * kMaxLogicalBytes;

constexpr std::uint8_t kStorageSeedling     = 0x1;
constexpr std::uint8_t kStorageSapling      = 0x2;
constexpr std::uint8_t kStorageTree         = 0x3;
constexpr std::uint8_t kStorageSubdirEntry  = 0xD;
constexpr std::uint8_t kStorageSubdirHeader = 0xE;
constexpr std::uint8_t kStorageVolDir       = 0xF;

constexpr std::uint8_t kFileTypeDir         = 0x0F;

constexpr std::size_t  kMaxRecursionDepth   = 16;

// Bounds for the write-back walk (`decodeOneDir`). The image is guest RAM, so
// a subdir key_pointer may point back at an ancestor or its own block, and a
// depth cap does not bound the fan-out (12 self-referential entries to depth
// 16 is 12^17 visits, each touching the filesystem). The walk keeps a set
// of expanded directory blocks (each walked once) and a budget on dirs made.
// Blocks per directory chain. ProDOS bounds a directory only by its 16-bit
// entry count and the volume, so neither may the decode: at 256 blocks
// (~3300 entries) the rest of a large subfolder was silently not written
// back (bug hunt 2026-10-23). `w.expanded` already walks each block once.
constexpr std::size_t  kMaxDirBlockChain    = kMaxVolumeBlocks;
constexpr std::size_t  kMaxDecodeDirs       = 2048;   // floor of the host-dir budget (the volume's block count when larger)

struct PreparedFile {
    std::string                 prodosName;
    std::uint8_t                fileType   = 0;
    std::uint16_t               auxType    = 0;
    std::array<std::uint8_t, 4>  modified{};
    std::uint8_t                access = 0xE3;
    std::vector<std::uint8_t>   data;
    std::uint8_t                storageType = kStorageSeedling;
    std::size_t                 dataBlocks  = 0;     // ALLOCATED data blocks
    std::size_t                 chunks      = 0;     // 512-byte chunks of data
    std::size_t                 indexBlocks = 0;     // 0 for seedling, 1 for sapling
    /// Every chunk gets a block: the volume's boot file (see scanHostFolder).
    bool                        dense       = false;
    // Filled at layout: keyPointer (= seedling data block, sapling index block).
    std::size_t                 firstBlock  = 0;
};

bool chunkAllocated(const std::vector<std::uint8_t>& data, std::size_t i);
inline bool chunkAllocated(const PreparedFile& f, std::size_t i)
{
    return f.dense || chunkAllocated(f.data, i);
}

// ProDOS TXT uses CR line endings. Only type $04 is transformed, and only
// when the folder mount explicitly enables text exchange.
void convertTextNewlines(std::vector<std::uint8_t>& data, bool toProDOS)
{
    std::vector<std::uint8_t> out;
    out.reserve(data.size());
    for (std::size_t i = 0; i < data.size(); ++i) {
        if (toProDOS) {
            if (data[i] == '\r' && i + 1 < data.size() && data[i + 1] == '\n')
                ++i;
            if (data[i] == '\n' || data[i] == '\r') out.push_back('\r');
            else out.push_back(data[i]);
        } else {
            if (data[i] == '\r' && i + 1 < data.size() && data[i + 1] == '\n')
                ++i;
            if (data[i] == '\r' || data[i] == '\n') out.push_back('\n');
            else out.push_back(data[i]);
        }
    }
    data.swap(out);
}

std::array<std::uint8_t, 4> prodosTimeFromHost(const fs::path& path)
{
    std::array<std::uint8_t, 4> out{};
    std::error_code ec;
    const auto fileTime = fs::last_write_time(path, ec);
    if (ec) return out;
    const auto systemTime = std::chrono::time_point_cast<
        std::chrono::system_clock::duration>(
        fileTime - fs::file_time_type::clock::now() +
        std::chrono::system_clock::now());
    const std::time_t seconds = std::chrono::system_clock::to_time_t(systemTime);
    std::tm local{};
#ifdef _WIN32
    if (localtime_s(&local, &seconds) != 0) return out;
#else
    if (!localtime_r(&seconds, &local)) return out;
#endif
    const int year = local.tm_year + 1900;
    if (year < 1940 || year > 2039) return out;
    const std::uint16_t date = static_cast<std::uint16_t>(
        ((year % 100) << 9) | ((local.tm_mon + 1) << 5) | local.tm_mday);
    const std::uint16_t time = static_cast<std::uint16_t>(
        (local.tm_hour << 8) | local.tm_min);
    out[0] = static_cast<std::uint8_t>(date);
    out[1] = static_cast<std::uint8_t>(date >> 8);
    out[2] = static_cast<std::uint8_t>(time);
    out[3] = static_cast<std::uint8_t>(time >> 8);
    return out;
}

struct PreparedDir;

// Order of children within a directory. We mix files and subdirs into a
// single iteration order (alphabetical by ProDOS name). `index` is into
// either `files` or `subdirs` of the owning PreparedDir.
struct DirChild {
    bool        isDir = false;
    std::size_t index = 0;
};

struct PreparedDir {
    std::string                                  prodosName;     // empty for vol root
    std::vector<PreparedFile>                    files;
    std::vector<std::unique_ptr<PreparedDir>>    subdirs;
    std::vector<DirChild>                        order;
    // Layout fields (filled in pass 2):
    std::size_t   firstDirBlock = 0;     // volume dir = 2; subdirs allocated.
    std::size_t   numDirBlocks  = 1;     // volume dir = 4.
    std::size_t   parentDirBlock  = 0;
    std::uint8_t  parentEntrySlot = 0;   // 1-based, ProDOS convention; 0 = vol.
};

/// Windows DOS-device names: `CON`, `PRN`, `AUX`, `NUL`, `COM1`-`COM9`,
/// `LPT1`-`LPT9` are reserved in EVERY directory and with ANY extension —
/// `AUX.txt` opens the serial port, not a file. `stem` is the part of a name
/// before its first dot; the caller upper-cases it.
bool isDosDeviceStem(const std::string& stem)
{
    static const char* kDosDevices[] = { "CON", "PRN", "AUX", "NUL" };
    for (const char* d : kDosDevices)
        if (stem == d) return true;
    return stem.size() == 4 && stem[3] >= '1' && stem[3] <= '9' &&
           (stem.compare(0, 3, "COM") == 0 || stem.compare(0, 3, "LPT") == 0);
}

/// `stripKnownExt = false` keeps a well-known extension in the name: the
/// spelling a file falls back to when stripping it would collide with a
/// sibling (`hello.bas` + `hello.txt` → `HELLO` + `HELLO.TXT`). See the
/// collision note in `scanHostFolder`.
///
/// `leadingDot`: the host name carried the leading-dot escape (already taken
/// off), so the ProDOS name starts with a period instead of a letter.
std::string sanitiseProDOSName(const std::string& hostName,
                               bool stripKnownExt = true,
                               bool leadingDot = false)
{
    fs::path p(pom2::fsPath(hostName));
    std::string raw = pom2::utf8(p.filename());

    // Strip well-known extensions so they don't eat into the 15-char ProDOS
    // name budget (e.g. "HELLO.BAS" → "HELLO" with file_type=BAS). Other
    // extensions stay; the dot is allowed in ProDOS names.
    if (stripKnownExt) raw.resize(raw.size() - strippedExtensionLength(raw));

    // Restrict to A-Z 0-9 . — replace anything else with '.'.
    std::string out;
    out.reserve(raw.size());
    for (char c : raw) {
        const auto uc = static_cast<unsigned char>(c);
        if (uc >= 'a' && uc <= 'z')      out += static_cast<char>(uc - 'a' + 'A');
        else if ((uc >= 'A' && uc <= 'Z') || (uc >= '0' && uc <= '9') || uc == '.')
                                         out += static_cast<char>(uc);
        else                             out += '.';
    }
    // An escaped leading dot is kept as long as a real name follows it: `.`
    // and `..` are not names, and `...` would decode to nothing (the
    // write-back strips trailing periods).
    if (leadingDot && out.find_first_not_of('.') != std::string::npos) {
        out.insert(out.begin(), '.');
    } else if (out.empty() || !(out[0] >= 'A' && out[0] <= 'Z')) {
        // ProDOS names must start with a letter.
        out = "A" + out;
    }
    // Steer clear of the DOS device names HERE, not only on the way back.
    // `isHostSafeProDOSName` refuses them on decode — rightly: writing to
    // `AUX` on Windows opens a serial port. But the host file `aux.txt` was
    // put into the volume as `AUX` regardless, so the guest saw it, edited
    // it, and the write-back silently skipped it (counted, `ok == true`,
    // nothing said). A name the write-back cannot honour must never enter
    // the volume in the first place: `AUX` → `AUXX`, which round-trips.
    {
        std::string stem = out.substr(0, out.find('.'));
        if (isDosDeviceStem(stem)) {
            out.insert(stem.size(), "X");
        }
    }
    if (out.size() > 15) out.resize(15);
    return out;
}

// `alt` (optional) is tried BEFORE the numeric suffixes when `base` is taken:
// the same host name with its known extension kept. `HELLO.1` is not a name
// the write-back can undo (it came back as a new host file, one per flush);
// `HELLO.TXT` keeps its suffix and lands back on `hello.txt`.
//
// EMPTY when every spelling is taken (the base, `alt`, `.1` to `.999`): the
// caller skips the entry. Returning `base` again put a second entry of one
// name in the directory: the guest could reach only the first, and the
// decode's name→source replay folded both onto one host file (bug hunt
// 2026-12-22).
std::string uniqueName(const std::string& base,
                       std::unordered_map<std::string, int>& used,
                       const std::string& alt = std::string())
{
    if (used.find(base) == used.end()) {
        used[base] = 0;
        return base;
    }
    if (!alt.empty() && alt != base && used.find(alt) == used.end()) {
        used[alt] = 0;
        return alt;
    }
    for (int i = 1; i < 1000; ++i) {
        const std::string suffix = "." + std::to_string(i);
        std::string cand = base;
        if (cand.size() + suffix.size() > 15) cand.resize(15 - suffix.size());
        cand += suffix;
        if (used.find(cand) == used.end()) {
            used[cand] = 0;
            return cand;
        }
    }
    return std::string();   // 1000 alike: no free spelling
}

inline void put16(std::uint8_t* p, std::uint16_t v)
{
    p[0] = static_cast<std::uint8_t>(v & 0xFF);
    p[1] = static_cast<std::uint8_t>((v >> 8) & 0xFF);
}
inline void put24(std::uint8_t* p, std::uint32_t v)
{
    p[0] = static_cast<std::uint8_t>(v & 0xFF);
    p[1] = static_cast<std::uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<std::uint8_t>((v >> 16) & 0xFF);
}

void writeFileEntry(std::uint8_t* dst, const PreparedFile& f,
                    std::uint16_t keyPointer, std::uint16_t blocksUsed,
                    std::uint32_t eof, std::uint16_t headerPointer = 2)
{
    std::memset(dst, 0, kEntryLength);
    const std::uint8_t nameLen = static_cast<std::uint8_t>(f.prodosName.size());
    dst[0x00] = static_cast<std::uint8_t>((f.storageType << 4) | (nameLen & 0x0F));
    std::memcpy(dst + 1, f.prodosName.data(), nameLen);
    dst[0x10] = f.fileType;
    put16(dst + 0x11, keyPointer);
    put16(dst + 0x13, blocksUsed);
    put24(dst + 0x15, eof);
    std::copy(f.modified.begin(), f.modified.end(), dst + 0x18);
    dst[0x1C] = 0;     // version
    dst[0x1D] = 0;     // min_version
    dst[0x1E] = f.access;
    put16(dst + 0x1F, f.auxType);
    std::copy(f.modified.begin(), f.modified.end(), dst + 0x21);
    put16(dst + 0x25, headerPointer);
}

void writeSubdirEntryImpl(std::uint8_t* dst, const PreparedDir& sd,
                          std::uint16_t keyPointer, std::uint16_t blocksUsed,
                          std::uint16_t headerPointer)
{
    std::memset(dst, 0, kEntryLength);
    const std::uint8_t nameLen = static_cast<std::uint8_t>(sd.prodosName.size());
    dst[0x00] = static_cast<std::uint8_t>((kStorageSubdirEntry << 4) | (nameLen & 0x0F));
    std::memcpy(dst + 1, sd.prodosName.data(), nameLen);
    dst[0x10] = kFileTypeDir;
    put16(dst + 0x11, keyPointer);
    put16(dst + 0x13, blocksUsed);
    const std::uint32_t eof = static_cast<std::uint32_t>(blocksUsed) *
                              static_cast<std::uint32_t>(kBlockBytes);
    put24(dst + 0x15, eof);
    dst[0x1C] = 0;
    dst[0x1D] = 0;
    dst[0x1E] = 0xE3;
    put16(dst + 0x1F, 0);   // aux_type = 0 for subdirs
    put16(dst + 0x25, headerPointer);
}

void writeVolumeHeader(std::uint8_t* dst, const std::string& name,
                       std::uint16_t fileCount, std::uint16_t totalBlocks)
{
    std::memset(dst, 0, kEntryLength);
    const std::uint8_t nameLen = static_cast<std::uint8_t>(name.size());
    dst[0x00] = static_cast<std::uint8_t>((kStorageVolDir << 4) | (nameLen & 0x0F));
    std::memcpy(dst + 1, name.data(), nameLen);
    // Reserved bytes $10-$17 stay ZERO. A volume directory header carries no
    // marker — measured across every ProDOS image in the tree (10 of 10 have
    // $00 at entry offset $10; what varies after it is a modification date
    // some writers leave there). The marker below belongs to SUBDIRECTORY
    // headers and to nothing else.
    // creation date_time = 0
    dst[0x1C] = 0;
    dst[0x1D] = 0;
    dst[0x1E] = 0xC3;  // access: read/write/destroy/rename, no backup-needed
    dst[0x1F] = static_cast<std::uint8_t>(kEntryLength);
    dst[0x20] = static_cast<std::uint8_t>(kVolDirEntriesKN);
    put16(dst + 0x21, fileCount);
    put16(dst + 0x23, static_cast<std::uint16_t>(kBitmapBlock));
    put16(dst + 0x25, totalBlocks);
}

// Subdirectory header sits at offset 4 of the subdir's first block. Layout
// is parallel to writeVolumeHeader but with storage_type=$E + parent
// pointers and the ProDOS compatibility pattern in its reserved bytes.
void writeSubdirHeader(std::uint8_t* dst, const std::string& name,
                       std::uint16_t fileCount,
                       std::uint16_t parentBlock,
                       std::uint8_t  parentEntrySlot)
{
    std::memset(dst, 0, kEntryLength);
    const std::uint8_t nameLen = static_cast<std::uint8_t>(name.size());
    dst[0x00] = static_cast<std::uint8_t>((kStorageSubdirHeader << 4) | (nameLen & 0x0F));
    std::memcpy(dst + 1, name.data(), nameLen);
    // [B] Beneath Apple ProDOS ch. 4 "Subdirectory Header" (p. 4-28): "$14
    // must contain $75"; its MLI error list (p. 6-60, error $4A): "5 and only
    // 5 one bits (it is usually $75)" — as ProDOSDiskFs.cpp's kSubdirMarker
    // cites them, from the page images. [B] ProDOS 8 Technical Reference
    // Manual § B.2.3, Fig. B-4 and the field list (pp. 151-152, page images
    // of the typeset edition) give NO value: the 8 bytes at $14-$1B are only
    // "Reserved for future expansion of the file system".
    // The subdirectory marker. ONE byte, at ENTRY offset $10, and the rest of
    // the reserved field stays zero.
    //
    // The "$14" in Fig. B-4 (and Beneath Apple ProDOS) is BLOCK-relative — a
    // directory block opens with a 4-byte prev/next pair, so the header entry
    // starts at block offset 4 and byte $14 of the block is this entry's
    // byte $10. That is the whole of a confusion that produced two wrong
    // versions of this line: `dst[0x14] = 0x75` originally, then an
    // eight-byte "magic pattern" at $14. Neither is what ProDOS writes.
    //
    // [C] Every ProDOS disk image in the tree, surveyed — what the software
    // that wrote them did (ProDOS and image tools alike), not a reading of
    // the MLI's own code: 84 subdirectory headers
    // carry $75 (61) or $76 (23) at entry offset $10, and the seven bytes
    // after it are zero in all but a handful — where they hold a stale copy
    // of the access/entry_length/entries_per_block trio from a neighbouring
    // field, which is where the folklore "pattern" came from. $75 is
    // Beneath Apple ProDOS's value and the commoner one.
    dst[0x10] = 0x75;
    dst[0x1C] = 0;
    dst[0x1D] = 0;
    dst[0x1E] = 0xC3;
    dst[0x1F] = static_cast<std::uint8_t>(kEntryLength);
    dst[0x20] = static_cast<std::uint8_t>(kVolDirEntriesKN);
    put16(dst + 0x21, fileCount);
    put16(dst + 0x23, parentBlock);
    dst[0x25] = parentEntrySlot;                            // 1-based
    dst[0x26] = static_cast<std::uint8_t>(kEntryLength);
}

// Clear (= used) the bits for blocks [first, lastEx) in the bitmap block.
void markBitmapUsed(std::vector<std::uint8_t>& image,
                    std::size_t first, std::size_t lastEx)
{
    std::uint8_t* bm = image.data() + kBitmapBlock * kBlockBytes;
    for (std::size_t b = first; b < lastEx; ++b) {
        const std::size_t byteIdx = b >> 3;
        const std::size_t bitIdx  = 7 - (b & 7);
        bm[byteIdx] &= static_cast<std::uint8_t>(~(1u << bitIdx));
    }
}

// Number of directory blocks needed to hold `entryCount` entries. Block 0 of
// any directory holds 12 entries (after the 39-byte header at offset 4) and
// every subsequent block holds 13. Always ≥ 1.
std::size_t numDirBlocksFor(std::size_t entryCount)
{
    if (entryCount <= kVolDirEntriesK0) return 1;
    return 1 + (entryCount - kVolDirEntriesK0 + kVolDirEntriesKN - 1)
                 / kVolDirEntriesKN;
}

// True iff `p` is `root` or lives under it. Component-wise, not a string
// prefix: "/srv/hostfolder2" starts with "/srv/hostfolder" and is not in it.
bool pathIsUnder(const fs::path& root, const fs::path& p)
{
    auto rIt = root.begin(), rEnd = root.end();
    auto pIt = p.begin(),    pEnd = p.end();
    for (; rIt != rEnd; ++rIt, ++pIt)
        if (pIt == pEnd || *pIt != *rIt) return false;
    return true;
}

// One host directory entry, as the build names it.
struct HostEntry {
    fs::path        path;
    bool            isDir      = false;
    std::string     prodosName;
    std::uint8_t    fileType   = 0;
    std::uint16_t   auxType    = 0;
    std::uintmax_t  size       = 0;
    const char*     skipReason = nullptr;   // non-null → never enters the volume
    bool            mountHashed = false;    // from a HostNameMap: the bytes served
    std::uint64_t   mountHash   = 0;
    std::uint8_t    mountAccess = 0xE3;     // ... and the access byte they had
};


// The naming pass, shared by the build and the decode: list `hostPath`
// (dotfiles hidden, symlinks out of `root` refused), sort, and give every
// entry the ProDOS name, type and aux type the volume will carry. A function
// of the listing alone, so the decode can REPLAY it and know which host file
// an entry came from however lossy the name (`README!` → `README.`); a host
// name composed from the ProDOS name wrote a new file beside the source.
std::vector<HostEntry> nameHostDir(const fs::path& hostPath, const fs::path& root,
                                   std::size_t& symlinksSkipped)
{
    static constexpr const char* kNoFreeName = "no free ProDOS name (1000 alike)";
    std::error_code ec;
    // An entry not served stays listed, with the reason: its NAME is taken on
    // the host (dropped, a guest file of that name failed every save).
    std::vector<std::pair<fs::path, const char*>> children;   // reason: null = served
    (void)symlinksSkipped;   // counted with every other skipReason by the caller
    for (const auto& entry : fs::directory_iterator(hostPath, ec)) {
        // Skip dotfiles (e.g. .DS_Store) — they pollute the synth volume
        // with platform metadata the guest can't make sense of.
        const std::string nm = pom2::utf8(entry.path().filename());
        if (!nm.empty() && nm.front() == '.') continue;
        std::error_code lec;
        if (entry.is_symlink(lec)) {
            std::error_code tec;
            const fs::path target = fs::weakly_canonical(entry.path(), tec);
            if (tec || !pathIsUnder(root, target)) {
                children.push_back({entry.path(), "symlink out of the served folder"});
                continue;
            }
            // A linked DIRECTORY is not served: the write-back never follows
            // links, so every save failed on it, and following one would
            // write its target's files twice, under two names (bug hunt
            // 2026-10-23). A linked file is served; see the decode.
            std::error_code dec;
            if (fs::is_directory(entry.path(), dec)) {
                children.push_back({entry.path(), "symlinked folder (not served)"});
                continue;
            }
        }
        const bool served = entry.is_regular_file(ec) || entry.is_directory(ec);
        children.push_back({entry.path(), served ? nullptr : "not a regular file"});   // a FIFO, a device
    }
    std::sort(children.begin(), children.end());

    std::unordered_map<std::string, int> usedNames;
    std::vector<HostEntry> out;
    out.reserve(children.size());
    for (const auto& [path, refused] : children) {
        HostEntry he;
        he.path = path;
        if (refused) {
            he.skipReason = refused;
            out.push_back(std::move(he));
            continue;
        }
        if (fs::is_directory(path, ec)) {
            he.isDir      = true;
            std::string dirName = pom2::utf8(path.filename());
            const bool dotted = stripHostLeadingDotEscape(dirName);
            he.prodosName = uniqueName(sanitiseProDOSName(dirName, true, dotted),
                                       usedNames);
            if (he.prodosName.empty()) he.skipReason = kNoFreeName;
            out.push_back(std::move(he));
            continue;
        }
        std::error_code sec;
        he.size = fs::file_size(path, sec);
        if (sec) {
            he.skipReason = "unreadable file";
            out.push_back(std::move(he));
            continue;
        }
        if (he.size > kTreeMaxBytes) {
            he.skipReason = "oversized file (>16 MiB - 1)";
            out.push_back(std::move(he));
            continue;
        }
        // A `NAME#TTAAAA` tag (stripHostFileTag) overrides both; without
        // one, the extension picks the type.
        std::string hostName = pom2::utf8(path.filename());
        he.fileType = prodosTypeFromExtension(pom2::utf8(path.extension()));
        // BASIC.SYSTEM writes every Applesoft program with aux_type $0801 —
        // the load address — and re-SAVEs one it LOADed the same way. With
        // aux 0 here, the guest's re-SAVE of `hello.bas` changed the entry's
        // metadata, and the write-back (which keeps metadata) would have had
        // to rename the host file to `HELLO#FC0801` to carry it. $0801 is
        // what ProDOS itself would have put there.
        he.auxType  = (he.fileType == 0xFC) ? 0x0801 : 0;
        // A tagged name keeps any extension it has: the tag carries the type,
        // and `HELLO.BAS#FC0801` is how a guest's own `HELLO.BAS` comes back
        // (hostNameForType) — stripping it renamed the file to HELLO on remount.
        const bool tagged = stripHostFileTag(hostName, he.fileType, he.auxType);
        if (tagged && hostName.empty())
            hostName = "FILE";
        // A leading-dot escape counts only on a tagged name (HostFileTag.h).
        const bool dotted = tagged && stripHostLeadingDotEscape(hostName);
        he.prodosName = uniqueName(sanitiseProDOSName(hostName, !tagged, dotted), usedNames,
                                   sanitiseProDOSName(hostName, false, dotted));
        if (he.prodosName.empty()) he.skipReason = kNoFreeName;
        out.push_back(std::move(he));
    }
    return out;
}

// Recursively populate a PreparedDir from the given host folder. Names come
// from `nameHostDir` (per directory: subdir name collisions don't conflict
// with parent dir names). `result` accumulates filesIncluded / filesSkipped.
//
// `root` + `visited` bound the walk: `directory_iterator` follows symlinks,
// and `ln -s / x` served the whole filesystem. A link is followed only into
// the served folder, and each directory's canonical path is walked once.
void scanHostFolder(const fs::path& hostPath, PreparedDir& dir,
                    std::size_t depth, ProDOSBuildResult& result,
                    const fs::path& root,
                    std::unordered_set<std::string>& visited,
                    std::size_t& stagedBytes, bool convertText,
                    HostNameMap* names)
{
    if (depth > kMaxRecursionDepth) {
        pom2::log().warn("ProDOSVol",
            "skipping subtree, recursion depth exceeded: " + pom2::utf8(hostPath));
        return;
    }

    std::error_code ec;
    if (!fs::is_directory(hostPath, ec)) return;

    {
        std::error_code cec;
        const fs::path canon = fs::weakly_canonical(hostPath, cec);
        const std::string key = cec ? pom2::utf8(hostPath) : pom2::utf8(canon);
        if (!visited.insert(key).second) {
            pom2::log().warn("ProDOSVol",
                "skipping already-visited directory (link cycle): " +
                pom2::utf8(hostPath));
            return;
        }
    }

    std::size_t symlinksSkipped = 0;
    const std::vector<HostEntry> entries =
        nameHostDir(hostPath, root, symlinksSkipped);
    result.filesSkipped += symlinksSkipped;
    std::vector<HostNameMap::Entry>* rec = names ? &names->dirs[hostNameMapKey(hostPath)] : nullptr;
    if (rec) {
        rec->clear();
        for (const HostEntry& he : entries)
            rec->push_back({pom2::utf8(he.path.filename()), he.prodosName, he.isDir,
                            he.skipReason != nullptr, false, he.fileType, he.auxType, 0, 0xE3});
    }

    for (std::size_t ei = 0; ei < entries.size(); ++ei) {
        const HostEntry& he = entries[ei];
        const std::string leaf = pom2::utf8(he.path.filename());
        if (he.skipReason) {
            pom2::log().warn("ProDOSVol",
                std::string("skipping ") + he.skipReason + ": " + leaf);
            ++result.filesSkipped;
            continue;
        }
        const std::size_t directChildCount = dir.order.size();
        const std::size_t budget =
            (depth == 0) ? kVolDirTotalSlots : (1u << 16);  // subdirs: large soft cap
        if (directChildCount >= budget) {
            ++result.filesSkipped;
            continue;
        }

        if (he.isDir) {
            auto sub = std::make_unique<PreparedDir>();
            sub->prodosName = he.prodosName;
            scanHostFolder(he.path, *sub, depth + 1, result, root, visited,
                           stagedBytes, convertText, names);
            if (!result.error.empty()) return;
            sub->numDirBlocks = numDirBlocksFor(sub->order.size());
            dir.order.push_back({true, dir.subdirs.size()});
            dir.subdirs.push_back(std::move(sub));
            continue;
        }

        // A read failure is a skip the map must record too: the decode
        // replays the root's 51-slot budget over it, and counting a slot the
        // build never filled hid the next file (bug hunt 2026-11-07).
        std::ifstream f(he.path, std::ios::binary);
        if (!f) {
            pom2::log().warn("ProDOSVol", "skipping unreadable file: " + leaf);
            ++result.filesSkipped;
            if (rec) (*rec)[ei].skipped = true;
            continue;
        }
        const std::size_t fsize = static_cast<std::size_t>(he.size);
        if (fsize > kMaxLogicalBytes - stagedBytes) {
            result.error = "host folder holds more than " +
                std::to_string(kMaxLogicalBytes >> 20) +
                " MB of files — too much to serve as one ProDOS volume";
            return;
        }
        PreparedFile pf;
        pf.data.resize(fsize);
        if (fsize > 0) {
            f.read(reinterpret_cast<char*>(pf.data.data()),
                   static_cast<std::streamsize>(fsize));
            if (!f) {
                pom2::log().warn("ProDOSVol", "short read, skipping: " + leaf);
                ++result.filesSkipped;
                if (rec) (*rec)[ei].skipped = true;
                continue;
            }
        }
        stagedBytes += fsize;
        pf.fileType   = he.fileType;
        pf.auxType    = he.auxType;
        pf.prodosName = he.prodosName;
        pf.modified = prodosTimeFromHost(he.path);
        std::error_code pec;
        const auto perms = fs::status(he.path, pec).permissions();
        if (!pec && (perms & (fs::perms::owner_write | fs::perms::group_write |
                              fs::perms::others_write)) == fs::perms::none)
            pf.access = 0x01;
        if (convertText && pf.fileType == 0x04)
            convertTextNewlines(pf.data, true);
        if (rec) {
            (*rec)[ei].hashed = true; (*rec)[ei].hash = hostNameMapHash(pf.data);
            (*rec)[ei].access = pf.access;
        }
        const std::size_t payloadSize = pf.data.size();
        if (payloadSize <= kBlockBytes) {
            pf.storageType = kStorageSeedling;
            pf.chunks      = 1;
            pf.dataBlocks  = 1;
            pf.indexBlocks = 0;
        } else {
            // [B] ProDOS 8 Technical Note #30 "Sparse Station" (Deatherage, May 1992), § "Is it
            // that easy?" (Developer CD March 1993 p. 689, page image):
            // sparse, as the GS/OS ProDOS FST writes it (ProDOS 8 itself does not on
            // a plain WRITE, p. 688) — an all-zero 512-byte chunk gets
            // NO block, its index entry is 0 and reads back as zeros — except
            // the first: "ProDOS 8 always allocates the very first block of
            // a file when you create it". A host file that is mostly zeros (a
            // `BSAVE …,B$FFFFFF` round trip is 16 MB with one byte of data)
            // then costs what it cost on the guest's disk, five blocks,
            // instead of overflowing the volume.
            //
            // Not the root's PRODOS. A hole is the MLI's to read as zeros, and
            // the boot blocks are not the MLI: they walk the file's index
            // themselves. [C] ProDOS boot blocks 0-1 (ProDOS_2_4_3.po at
            // $0800, da65; the same bytes on ADTPRO-2.1.0.PO, CHROMABREAK.po,
            // A2FILECMD-PRODOS-XL) $08E3-$08FC walk the index and `JMP $2000`
            // at the first $0000 entry: a hole ENDS the load, the chunks after
            // it are never read — why $6200-$63FF held no zeros with the last
            // chunk left out (HDV, SCOSWAMP, 2026-11-04). PRODOS is dense.
            pf.dense       = depth == 0 && pf.prodosName == "PRODOS";
            pf.chunks      = (payloadSize + kBlockBytes - 1) / kBlockBytes;
            pf.storageType = payloadSize <= kSaplingMaxBytes ? kStorageSapling : kStorageTree;
            std::size_t groupsUsed = 0;
            pf.dataBlocks = 0;
            for (std::size_t g = 0; g * 256 < pf.chunks; ++g) {
                bool any = false;
                for (std::size_t i = g * 256; i < std::min(pf.chunks, g * 256 + 256); ++i)
                    if (chunkAllocated(pf, i)) { ++pf.dataBlocks; any = true; }
                if (any) ++groupsUsed;
            }
            pf.indexBlocks = pf.storageType == kStorageSapling ? 1 : 1 + groupsUsed;
        }
        ++result.filesIncluded;
        dir.order.push_back({false, dir.files.size()});
        dir.files.push_back(std::move(pf));
    }
}

// Pointer to the entry slot at 0-based `slot` within `dirBlock`. For the
// volume directory's block 2, slot 0 is the volume header (caller must
// avoid it for file entries). For subdirs the same is true of slot 0 of
// the first dir block (subdir header).
std::uint8_t* dirSlotPtr(std::uint8_t* image, std::size_t dirBlock,
                         std::size_t slot)
{
    return image + dirBlock * kBlockBytes + 4 + slot * kEntryLength;
}

// Convert a 0-based "child index" within a directory to (dirBlock, slot)
// pair. The first dir block's slot 0 is reserved for the header, so child 0
// lands at (firstBlock, slot 1). Subsequent blocks use all 13 slots.
//
// Returns the 1-based ProDOS slot number (1..13) in `prodosSlot1Based`.
void childIndexToBlockSlot(std::size_t firstBlock, std::size_t childIndex,
                           std::size_t& outBlock, std::size_t& outSlotIn,
                           std::uint8_t& prodosSlot1Based)
{
    if (childIndex < kVolDirEntriesK0) {
        outBlock         = firstBlock;
        outSlotIn        = childIndex + 1;     // skip header
        prodosSlot1Based = static_cast<std::uint8_t>(outSlotIn + 1);  // ProDOS counts from 1
        return;
    }
    const std::size_t rest    = childIndex - kVolDirEntriesK0;
    const std::size_t blkOff  = rest / kVolDirEntriesKN + 1;          // +1 = next block
    const std::size_t slot    = rest % kVolDirEntriesKN;
    outBlock         = firstBlock + blkOff;
    outSlotIn        = slot;
    prodosSlot1Based = static_cast<std::uint8_t>(slot + 1);
}

// [B] ProDOS 8 Technical Note #30 "Sparse Station" (Deatherage, May 1992), p. 689
// (page image): "ProDOS 8 always allocates the very first block of a file
// when you create it". Does chunk `i` (512 bytes) of `data` need a block?
// The first always does; any other only if it holds a non-zero byte.
bool chunkAllocated(const std::vector<std::uint8_t>& data, std::size_t i)
{
    if (i == 0) return true;
    const std::size_t off = i * kBlockBytes;
    const std::size_t end = std::min(data.size(), off + kBlockBytes);
    for (std::size_t k = off; k < end; ++k) if (data[k]) return true;
    return false;
}

// Lay down the data + (if sapling) index block for `f`. Updates `nextBlock`
// linearly, mirroring the original buildVolumeFromFolder allocation order
// so flat-volume tests stay byte-identical to the pre-subdir layout.
// Sets `f.firstBlock` (the seedling data block, the sapling or tree index).
void writeFileData(std::vector<std::uint8_t>& image, PreparedFile& f,
                   std::size_t& nextBlock)
{
    auto blockPtr = [&](std::size_t b) { return image.data() + b * kBlockBytes; };
    if (f.storageType == kStorageSeedling) {
        const std::size_t db = nextBlock++;
        f.firstBlock = db;
        if (!f.data.empty()) {
            std::memcpy(blockPtr(db), f.data.data(),
                        std::min<std::size_t>(f.data.size(), kBlockBytes));
        }
        markBitmapUsed(image, db, db + 1);
    } else {
        const bool tree = f.storageType == kStorageTree;
        const std::size_t master = tree ? nextBlock++ : 0;
        if (tree) markBitmapUsed(image, master, master + 1);
        std::uint8_t* idx = nullptr;
        for (std::size_t i = 0; i < f.chunks; ++i) {
            // A tree's sub-index exists only for a group that holds data; an
            // all-zero group is a 0 in the master index (sizing counted the
            // same groups).
            if (i % 256 == 0 && tree) {
                bool any = false;
                for (std::size_t k = i; k < std::min(f.chunks, i + 256); ++k)
                    if (chunkAllocated(f, k)) { any = true; break; }
                if (!any) { i += 255; idx = nullptr; continue; }
            }
            if (i % 256 == 0) {
                const std::size_t idxBlk = nextBlock++;
                markBitmapUsed(image, idxBlk, idxBlk + 1);
                idx = blockPtr(idxBlk);
                if (tree) {
                    const std::size_t group = i / 256;
                    blockPtr(master)[group] = static_cast<uint8_t>(idxBlk);
                    blockPtr(master)[256 + group] = static_cast<uint8_t>(idxBlk >> 8);
                } else {
                    f.firstBlock = idxBlk;
                }
            }
            if (!chunkAllocated(f, i)) continue;   // sparse: entry stays 0
            const std::size_t db = nextBlock++;
            idx[i % 256]       = static_cast<std::uint8_t>(db & 0xFF);
            idx[256 + i % 256] = static_cast<std::uint8_t>((db >> 8) & 0xFF);
            const std::size_t off = i * kBlockBytes;
            const std::size_t len = std::min<std::size_t>(kBlockBytes, f.data.size() - off);
            std::memcpy(blockPtr(db), f.data.data() + off, len);
            markBitmapUsed(image, db, db + 1);
        }
        if (tree) f.firstBlock = master;
    }
}

// Recursively emit `dir`: lay down its directory blocks (prev/next chain),
// header (volume or subdir), then for each child either write a file
// directory entry + its data, or recursively emit a child subdir then
// write the subdir entry.
//
// `nextBlock` is the next free data block. `dir.firstDirBlock` and
// `dir.numDirBlocks` must already be set by the caller (volume root: 2/4;
// subdirs: pre-allocated by emitDir's recursive caller).
void emitDir(std::vector<std::uint8_t>& image, PreparedDir& dir,
             std::size_t& nextBlock,
             std::size_t parentDirBlock, std::uint8_t parentEntrySlot,
             bool isVolumeRoot, const std::string& volumeName,
             std::uint16_t totalBlocks /* meaningful only for vol root */)
{
    auto blockPtr = [&](std::size_t b) { return image.data() + b * kBlockBytes; };

    // Linked list of dir blocks: prev=0, next=block+1, ..., last next=0.
    for (std::size_t i = 0; i < dir.numDirBlocks; ++i) {
        const std::size_t b      = dir.firstDirBlock + i;
        const std::size_t prev   = (i == 0) ? 0 : (b - 1);
        const std::size_t next   = (i + 1 < dir.numDirBlocks) ? (b + 1) : 0;
        put16(blockPtr(b) + 0, static_cast<std::uint16_t>(prev));
        put16(blockPtr(b) + 2, static_cast<std::uint16_t>(next));
    }

    // Mark the dir blocks as used in the bitmap.
    markBitmapUsed(image, dir.firstDirBlock,
                   dir.firstDirBlock + dir.numDirBlocks);

    // Header at offset 4 of the first dir block.
    const std::uint16_t childCount = static_cast<std::uint16_t>(dir.order.size());
    if (isVolumeRoot) {
        writeVolumeHeader(blockPtr(dir.firstDirBlock) + 4, volumeName,
                          childCount, totalBlocks);
    } else {
        writeSubdirHeader(blockPtr(dir.firstDirBlock) + 4, dir.prodosName,
                          childCount,
                          static_cast<std::uint16_t>(parentDirBlock),
                          parentEntrySlot);
    }

    // Walk children in the order they were inserted (alphabetical from the
    // scanner). For each child, either write a file entry + its data, or
    // recurse to emit the subdir before writing the subdir entry. We need
    // the subdir's keyPointer/blocksUsed BEFORE writing the parent entry,
    // so subdirs go first.
    const std::uint16_t headerPtr = static_cast<std::uint16_t>(dir.firstDirBlock);
    for (std::size_t childIdx = 0; childIdx < dir.order.size(); ++childIdx) {
        std::size_t  outBlock = 0;
        std::size_t  outSlot  = 0;
        std::uint8_t prodosSlot = 0;
        childIndexToBlockSlot(dir.firstDirBlock, childIdx,
                              outBlock, outSlot, prodosSlot);
        std::uint8_t* slot = dirSlotPtr(image.data(), outBlock, outSlot);

        const DirChild& dc = dir.order[childIdx];
        if (dc.isDir) {
            PreparedDir& sub = *dir.subdirs[dc.index];
            sub.firstDirBlock = nextBlock;
            nextBlock += sub.numDirBlocks;
            emitDir(image, sub, nextBlock,
                    /*parentDirBlock*/ outBlock,
                    /*parentEntrySlot*/ prodosSlot,
                    /*isVolumeRoot*/ false, volumeName, 0);
            writeSubdirEntryImpl(slot, sub,
                static_cast<std::uint16_t>(sub.firstDirBlock),
                static_cast<std::uint16_t>(sub.numDirBlocks),
                headerPtr);
        } else {
            PreparedFile& f = dir.files[dc.index];
            writeFileData(image, f, nextBlock);
            const std::uint16_t blocksUsed =
                static_cast<std::uint16_t>(f.dataBlocks + f.indexBlocks);
            writeFileEntry(slot, f,
                static_cast<std::uint16_t>(f.firstBlock),
                blocksUsed,
                static_cast<std::uint32_t>(f.data.size()),
                headerPtr);
        }
    }
}

} // namespace

// Recurse over the prepared tree and accumulate the total block count
// (dir blocks + file data + index blocks) for every node. Does NOT include
// structural blocks (0..6); the caller adds those.
namespace {
std::size_t totalBlocksForTree(const PreparedDir& dir, bool isVolumeRoot)
{
    std::size_t n = isVolumeRoot ? 0 : dir.numDirBlocks;     // vol dir is in 2..5
    for (const auto& f : dir.files) n += f.dataBlocks + f.indexBlocks;
    for (const auto& sd : dir.subdirs) n += totalBlocksForTree(*sd, false);
    return n;
}
}  // namespace

ProDOSBuildResult buildVolumeFromFolder(const std::string& hostFolder,
                                        const std::string& volumeName,
                                        std::vector<std::uint8_t>& outImage,
                                        bool convertText)
{
    ProDOSBuildResult result;
    recordFolderScanStart(hostFolder);

    // Sanitise the volume name once.
    std::string vname = sanitiseProDOSName(volumeName);
    if (vname.empty()) vname = "HOST";

    // Phase 1: walk the host folder tree (recursive).
    PreparedDir root;
    {
        std::error_code cec;
        fs::path served = fs::weakly_canonical(pom2::fsPath(hostFolder), cec);
        if (cec) served = pom2::fsPath(hostFolder);
        std::unordered_set<std::string> visited;
        std::size_t stagedBytes = 0;
        auto names = std::make_shared<HostNameMap>();
        scanHostFolder(pom2::fsPath(hostFolder), root, /*depth=*/0, result, served, visited,
                       stagedBytes, convertText, names.get());
        if (result.error.empty()) recordFolderNameMap(hostFolder, std::move(names));
    }
    if (!result.error.empty()) return result;
    root.firstDirBlock = 2;
    root.numDirBlocks  = kVolDirBlocks;        // vol dir always 4 blocks (51 slots)

    // Phase 2: total block count.
    const std::size_t payloadBlocks = totalBlocksForTree(root, /*isVolumeRoot=*/true);

    // FREE SPACE. The volume used to be sized to fit its contents EXACTLY:
    // every block within total_blocks was marked used, so ProDOS reported
    // zero free blocks and the guest could not create, extend or re-SAVE a
    // single file. A folder mounted as a volume was read-only in practice
    // while presenting itself as writable — the guest got "DISK FULL" for a
    // 2-block file on an otherwise empty volume.
    //
    // New files ARE representable in the write-back: `decodeVolumeToFolder`
    // walks the directory graph and writes back every seedling/sapling/tree entry
    // it finds, whether or not the build path put it there, and the volume
    // directory is always 4 blocks / 51 slots regardless of how many are
    // filled. So the slack is usable, not decorative.
    //
    // Bounded rather than generous: the image is a RAM allocation carried in
    // the snapshot payload, and the point is room to work, not a second hard
    // disk. 10 % of the content, at least 64 blocks (32 KB — an empty folder
    // still takes a few saves) and at most 4096 (2 MB).
    std::size_t slackBlocks = (kStructuralBeforeBitmap + payloadBlocks) / 10;
    if (slackBlocks < 64)   slackBlocks = 64;
    if (slackBlocks > 4096) slackBlocks = 4096;

    std::size_t bitmapBlocks = 1;
    std::size_t totalBlocks = 0;
    for (;;) {
        totalBlocks = kStructuralBeforeBitmap + bitmapBlocks + payloadBlocks +
                      slackBlocks;
        const std::size_t needed = (totalBlocks + kBlocksPerBitmap - 1) /
                                   kBlocksPerBitmap;
        if (needed == bitmapBlocks) break;
        bitmapBlocks = needed;
    }
    // The slack is a convenience, the content is not: give the slack back
    // before failing a volume that would otherwise have fitted.
    if (totalBlocks > kMaxVolumeBlocks && slackBlocks > 0) {
        const std::size_t over = totalBlocks - kMaxVolumeBlocks;
        slackBlocks = (over >= slackBlocks) ? 0 : (slackBlocks - over);
        totalBlocks = kStructuralBeforeBitmap + bitmapBlocks + payloadBlocks +
                      slackBlocks;
    }
    if (totalBlocks > kMaxVolumeBlocks) {
        result.error = "synthesised volume exceeds the 65535-block ProDOS limit";
        return result;
    }
    const std::size_t firstDataBlock = kStructuralBeforeBitmap + bitmapBlocks;
    if (totalBlocks < firstDataBlock) totalBlocks = firstDataBlock;

    outImage.assign(totalBlocks * kBlockBytes, 0);

    // Bitmap: initialise all bits within total_blocks as FREE, then mark
    // every structural block USED. emitDir clears bits as it lays down
    // dir + file blocks.
    {
        std::uint8_t* bm = outImage.data() + kBitmapBlock * kBlockBytes;
        for (std::size_t b = 0; b < totalBlocks; ++b) {
            const std::size_t byteIdx = b >> 3;
            const std::size_t bitIdx  = 7 - (b & 7);
            bm[byteIdx] |= static_cast<std::uint8_t>(1u << bitIdx);
        }
    }
    markBitmapUsed(outImage, 0, firstDataBlock);

    // Phase 3: emit. emitDir handles the linked-list prev/next chain for
    // the volume's 4 dir blocks AND the parallel chain for each subdir.
    std::size_t nextBlock = firstDataBlock;
    emitDir(outImage, root, nextBlock,
            /*parentDirBlock=*/0, /*parentEntrySlot=*/0,
            /*isVolumeRoot=*/true, vname,
            static_cast<std::uint16_t>(totalBlocks));

    result.ok          = true;
    result.totalBlocks = totalBlocks;
    return result;
}

namespace {

inline std::uint16_t rd16(const std::uint8_t* p)
{
    return static_cast<std::uint16_t>(p[0]) |
           static_cast<std::uint16_t>(p[1]) << 8;
}
inline std::uint32_t rd24(const std::uint8_t* p)
{
    return static_cast<std::uint32_t>(p[0]) |
           static_cast<std::uint32_t>(p[1]) << 8 |
           static_cast<std::uint32_t>(p[2]) << 16;
}

// Atomic write: stage a sibling temporary, then replace the destination or
// publish a new file exclusively for conflict copies. The exclusive path
// refuses a competing writer instead of overwriting that writer's copy.
enum class FileWriteResult { Unchanged, Written, Exists, Error };

/// Does `path` hold bytes this mount neither served under this entry nor
/// wrote for it — a host edit, or a file that is not this entry's at all?
/// `served`: the hash of what the guest was given (CR line ends under text
/// exchange). `unhashed`: it was served, but the map holds no hash, so the
/// date rule alone applies. Bytes equal to `data` are nobody's loss.
bool hostFileIsForeign(const fs::path& path, const std::vector<std::uint8_t>& data,
                       const SyncedState& last, const std::uint64_t* served, bool unhashed,
                       const std::string& servedLeaf, bool convertText)
{
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return false;
    // Larger than anything this mount served or wrote: foreign by size alone.
    if (const auto sz = fs::file_size(path, ec); !ec && sz > 2 * (std::uintmax_t{16} << 20) + 2) return true;
    std::ifstream in(path, std::ios::binary);
    std::vector<std::uint8_t> host((std::istreambuf_iterator<char>(in)), {});
    if (!in.is_open() || host == data) return false;
    if (last.known && last.hasHostHash) return hostNameMapHash(host) != last.hostHash;
    const std::string leaf = pom2::utf8(path.filename());
    if (leaf != servedLeaf && leaf != last.leaf) return true;
    if (!served) return !unhashed;
    if (convertText) convertTextNewlines(host, true);
    return hostNameMapHash(host) != *served;
}

FileWriteResult writeFileAtomic(const fs::path& dest,
                                const std::vector<std::uint8_t>& bytes,
                                std::string& err, bool createOnly = false)
{
    std::error_code ec;
    if (fs::exists(dest, ec)) {
        if (hostFileHolds(dest, bytes)) return FileWriteResult::Unchanged;
        if (createOnly) return FileWriteResult::Exists;
    }
    if (ec) { err = "cannot inspect " + pom2::utf8(dest) + ": " + ec.message(); return FileWriteResult::Error; }
    // Unique per process + per call — a fixed `<dest>.tmp` is the name every
    // POM2 instance picks, and two flushing the same host folder truncated
    // each other's in-flight write. See tempSiblingPath().
    const fs::path tmp = tempSiblingPath(dest);
    std::error_code tmpEc;
    if (!prepareTempPath(tmp, tmpEc)) {
        err = "cannot prepare " + pom2::utf8(tmp) + ": " + tmpEc.message();
        return FileWriteResult::Error;
    }
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            err = "cannot open " + pom2::utf8(tmp) + " for write";
            fs::remove(tmp, ec);
            return FileWriteResult::Error;
        }
        if (!bytes.empty()) {
            out.write(reinterpret_cast<const char*>(bytes.data()),
                      static_cast<std::streamsize>(bytes.size()));
        }
        out.flush();
        out.close();
        if (!out) {
            fs::remove(tmp, ec);
            err = "write failed on " + pom2::utf8(tmp);
            return FileWriteResult::Error;
        }
    }
    // Carry the original's mode onto the replacement. The last member of the
    // atomic-write family to do so — `DiskImage` and `Block512Backing` already
    // did — so an executable script or a 0600 note in the served folder kept
    // its bytes through a write-back and lost its bits to the umask default.
    // A read-only original stays read-only: the rename needs the directory,
    // not the file. Flushed BEFORE the mode copy: Windows' FlushFileBuffers
    // needs a writable handle, and on a read-only temp it reported success.
    if (!syncFileContents(tmp, ec)) {
        err = "cannot flush " + pom2::utf8(tmp) + ": " + ec.message();
        std::error_code ignored; fs::remove(tmp, ignored);
        return FileWriteResult::Error;
    }
    {
        std::error_code pec;
        const auto perms = fs::status(dest, pec).permissions();
        if (!pec) {
            std::error_code sec;
            fs::permissions(tmp, perms, sec);
        }
    }
    const bool published = createOnly
        ? publishNewFileAtomic(tmp, dest, ec)
        : replaceFileAtomic(tmp, dest, ec);
    if (!published) {
        std::error_code ignored;
        fs::remove(tmp, ignored);
        std::error_code existsEc;
        if (createOnly && (ec == std::errc::file_exists ||
                           fs::exists(dest, existsEc)))
            return FileWriteResult::Exists;
        err = std::string(createOnly ? "cannot publish " : "cannot replace ") +
              pom2::utf8(dest) + ": " + ec.message();
        return FileWriteResult::Error;
    }
    return FileWriteResult::Written;
}

// Mark `p` as "written by this decode, at `stamp`". It SETS the mtime: the
// next decode tells the user's edit from POM2's own output by comparing it
// with the mount stamp, and `now()` read after the walk is another clock —
// on Linux CI POM2's own file read back NEWER than the stamp and every later
// guest save was preserved away (bug hunt #4). With one stamp, "ours" is
// `mtime == stamp`, exact on any filesystem; a user edit moves it past.
// A filesystem that refuses the set falls back to widening `newest`, the old
// approximation, rather than to no protection.
void noteWriteTime(const fs::path& p, fs::file_time_type stamp,
                   fs::file_time_type& newest)
{
    std::error_code sec;
    fs::last_write_time(p, stamp, sec);
    if (!sec) return;                       // exact: mtime IS the stamp
    std::error_code rec;
    const auto t = fs::last_write_time(p, rec);
    if (!rec && t > newest) newest = t;
}

}  // namespace

namespace {

// Per-decode walk state. `expanded` is GLOBAL to the walk, not per path:
// a directory block is expanded once and only once, so an aliased or
// self-referential key_pointer costs one skipped entry instead of an
// exponential subtree. `dirsLeft` is the second, independent bound — it
// survives even if some future entry type re-enters the walk.
struct DecodeWalk {
    const std::vector<std::uint8_t>&  image;
    std::size_t                       totalBlocks = 0;
    std::unordered_set<std::uint16_t> expanded;
    std::size_t                       dirsLeft    = kMaxDecodeDirs;
    std::size_t                       bytesLeft   = kMaxLogicalBytes;    // written
    std::size_t                       readLeft    = kMaxDecodeReadBytes; // materialised
    ProDOSDecodeResult&               r;
    bool                              ioFailed    = false;
    /// Mount-time stamp: host files newer than this are preserved, not
    /// reverted (see decodeVolumeToFolder's doc). Null = legacy overwrite.
    const fs::file_time_type*         newerThan   = nullptr;
    /// Files preserved earlier in this mount (see decodeVolumeToFolder).
    std::set<std::string>*            sticky      = nullptr;
    bool                              convertText = false;
    /// Newest mtime this walk actually wrote, for the fallback path only —
    /// see noteWriteTime and completedAt.
    fs::file_time_type                newest{};
    /// The stamp every file this walk writes is given. Fixed before the first
    /// write, so the whole pass is one instant as far as the next decode's
    /// "is this ours?" test is concerned.
    fs::file_time_type                stamp{};
    /// The served root, resolved through symlinks ONCE at the start of the
    /// walk. Every path this decode is about to create or write is checked
    /// back against it — see `destStaysInsideRoot`.
    fs::path                          rootReal;
    /// The build's names (takeFolderNameMap); null = replay the folder.
    const HostNameMap*                mountNames = nullptr;
};

/// Record one entry the guest wrote and the host cannot take. Bounded: a
/// corrupt volume can present thousands, and the error line is for a human.
void noteUnsaved(ProDOSDecodeResult& r, const std::string& name)
{
    ++r.filesUnsaved;
    if (r.unsavedNames.size() < 4) r.unsavedNames.push_back(name);
}

// Two saves can create the same tree. libstdc++'s create_directories crashed
// when a missing ancestor appeared during its walk. Create each directory
// separately: create_directory succeeds if another writer created it first.
void ensureDirectory(const fs::path& dir, std::error_code& ec)
{
    if (fs::is_directory(dir, ec)) return;
    fs::create_directory(dir, ec);
    if (ec != std::errc::no_such_file_or_directory) return;
    const fs::path parent = dir.parent_path();
    if (parent.empty() || parent == dir) return;
    ensureDirectory(parent, ec);
    if (!ec) fs::create_directory(dir, ec);
}

/// Is `dest` — a path the decode is about to create or write — still inside
/// the served root once every symlink on the way has been followed?
///
/// `isHostSafeProDOSName` vets the last component only. The guest can name a
/// directory `LINK` where the host has a symlink `root/LINK` pointing out:
/// Directory creation follows it silently and every file under it lands
/// outside the jail (the scan hides symlinks, so the user never sees it).
/// `weakly_canonical` resolves the components that exist and leaves the rest
/// lexical — exactly the question. `dest` itself must not BE a symlink
/// either: that is the same escape at file level.
bool destStaysInsideRoot(const DecodeWalk& w, const fs::path& dest)
{
    std::error_code ec;
    if (fs::is_symlink(fs::symlink_status(dest, ec)) && !ec) return false;
    const fs::path real = fs::weakly_canonical(dest, ec);
    if (ec || real.empty()) return false;
    if (w.rootReal.empty()) return false;
    // Component-wise containment: a plain string prefix would accept
    // `/served-evil` for the root `/served`.
    auto rit = w.rootReal.begin();
    auto dit = real.begin();
    for (; rit != w.rootReal.end(); ++rit, ++dit) {
        if (dit == real.end() || *dit != *rit) return false;
    }
    return true;
}

/// The escaped host spelling of a ProDOS-legal name that starts with a
/// period (HostFileTag.h). False for every other name: a DOS device name
/// still has no host spelling, and bytes no ProDOS wrote are not a file.
bool escapeLeadingDot(const std::string& name, std::string& host)
{
    if (!isProDOSLegalName(name) || name.front() != '.') return false;
    host = hostEscapeLeadingDot(name);
    return true;
}

// Walk one ProDOS directory (volume root or subdir) starting at `firstBlock`
// and recreate its contents under `hostFolder`. Recurses into subdir entries
// (storage_type $D) by creating a host subdirectory and calling itself.
// Termination rests on `w.expanded` (see DecodeWalk), not on `depth`.
void decodeOneDir(DecodeWalk& w,
                  std::uint16_t firstBlock,
                  const std::string& hostFolder,
                  std::size_t depth)
{
    ProDOSDecodeResult& r           = w.r;
    const std::size_t   totalBlocks = w.totalBlocks;
    if (w.ioFailed) return;

    if (depth > kMaxRecursionDepth) {
        // The build serves a host directory this deep as an EMPTY one, so an
        // empty directory here is that stand-in and loses nothing. One with
        // entries holds files the guest wrote that no host path will take: a
        // FAILED save, named — not an `ok` with the files gone (STORAGE-014 #4).
        bool live = false;
        std::uint16_t b = firstBlock;
        for (std::size_t g = 0; b != 0 && b < totalBlocks && g < kMaxDirBlockChain && !live; ++g) {
            const std::uint8_t* blk = w.image.data() + std::size_t(b) * kBlockBytes;
            for (std::size_t off = 4; off + kEntryLength <= kBlockBytes && !live; off += kEntryLength) {
                const std::uint8_t st = blk[off] >> 4;
                live = st != 0 && (blk[off] & 0x0F) != 0 && st != kStorageVolDir &&
                       st != kStorageSubdirHeader;
            }
            b = rd16(blk + 2);
        }
        if (live) {
            pom2::log().warn("ProDOSVol", "decode: too deep to save under " + hostFolder);
            noteUnsaved(r, pom2::utf8(pom2::fsPath(hostFolder).filename()) + "/... (too deep)");
        }
        return;
    }

    auto blockPtr = [&](std::size_t b) -> const std::uint8_t* {
        return w.image.data() + b * kBlockBytes;
    };

    // Host names already emitted in THIS directory during THIS pass, and the
    // same case-folded (see reserveHostName).
    std::unordered_set<std::string> usedHostNames;
    std::unordered_set<std::string> usedFolded;

    // What is already on disk here, indexed case-folded.
    //
    // The build path strips a known extension case-INSENSITIVELY, so the host
    // file `HELLO.BAS` becomes the ProDOS name `HELLO` with file_type $FC;
    // the decode composes the extension back from the type and it comes out
    // LOWER case. On a case-sensitive filesystem the write-back therefore
    // created `HELLO.bas` beside the user's `HELLO.BAS` — a second copy that
    // the next mount turned into two ProDOS entries, and so on every cycle.
    // Reusing the spelling that is already there keeps the round trip closed.
    std::unordered_map<std::string, std::string> existingHostNames;
    auto foldCase = [](std::string s) {
        for (char& c : s)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    {
        std::error_code lec;
        for (const auto& de : fs::directory_iterator(pom2::fsPath(hostFolder), lec)) {
            std::string actual = pom2::utf8(de.path().filename());
            existingHostNames.emplace(foldCase(actual), std::move(actual));
        }
    }
    // The names the BUILD gave the files that are here now — the same pass,
    // replayed (see `nameHostDir`) — so an entry finds its source by its
    // ProDOS name alone. The source's derived type and aux type come with
    // it: equal to the entry's, the entry is written IN PLACE, whatever the
    // host spelling; different, the guest changed the metadata and the file
    // is RENAMED to a host name that carries it. A file this mount neither
    // served nor wrote is never overwritten, whatever its date (`foreign`,
    // below): mv, cp -p and Finder keep the old one.
    std::size_t symlinksIgnored = 0;
    std::vector<HostEntry> named;
    const auto mapped = w.mountNames ? w.mountNames->dirs.find(hostNameMapKey(pom2::fsPath(hostFolder)))
                                     : decltype(w.mountNames->dirs.end()){};
    // A directory the map does not hold was made by the guest, or moved in:
    // what `nameHostDir` finds in it now is no file this mount served.
    const bool servedDir = w.mountNames && mapped != w.mountNames->dirs.end();
    if (servedDir) {
        // The names this directory was SERVED under, not a replay of what is
        // here now: a host file deleted or added since the mount must not
        // shift a collision suffix onto a neighbour (STORAGE-014 #1).
        for (const auto& e : mapped->second) {
            HostEntry he;
            he.path = pom2::fsPath(hostFolder) / pom2::fsPath(e.leaf);
            he.isDir = e.isDir; he.prodosName = e.prodosName;
            he.fileType = e.fileType; he.auxType = e.auxType;
            he.skipReason = e.skipped ? "skipped at mount" : nullptr;
            he.mountHashed = e.hashed; he.mountHash = e.hash; he.mountAccess = e.access;
            named.push_back(std::move(he));
        }
    } else {
        named = nameHostDir(pom2::fsPath(hostFolder), w.rootReal, symlinksIgnored);
    }
    std::unordered_map<std::string, const HostEntry*> sources;
    // The same for the served SUBDIRECTORIES. Only files used to be matched,
    // so a subfolder whose name the build sanitised (`My Stuff` served as
    // `MY.STUFF`, a lowercase `games` on Linux) came back as a NEW folder
    // named after the ProDOS entry, holding a copy of the whole subtree — and
    // one more folder per mount/flush cycle (bug hunt 2026-10-23).
    std::unordered_map<std::string, const HostEntry*> dirSources;
    // Case-folded, because on a case-insensitive host (macOS, Windows)
    // `PHOTO.bin` IS `photo.bin`: reserving the exact spelling is not enough.
    std::unordered_set<std::string> hiddenFolded;
    // What the build did NOT serve — a skipped file (> 16 MiB - 1, unreadable) or
    // a root entry past the 51 slots — the guest never saw, so an entry of
    // the same name is a NEW file, not that one. Its host name is reserved
    // up front: the clash gets a numeric suffix instead of the case-fold
    // spelling lookup landing on the hidden file and overwriting it with
    // the guest's bytes (bug hunt 2026-09-29: `BSAVE PHOTO` replaced a
    // 200 KB `photo.bin` that was not on the volume). Same budget rule as
    // scanHostFolder.
    {
        const std::size_t budget = (depth == 0) ? kVolDirTotalSlots : (1u << 16);
        std::size_t served = 0;
        for (const HostEntry& he : named) {
            bool hidden = he.skipReason != nullptr;
            if (!hidden) {
                if (served >= budget) hidden = true;
                else ++served;
            }
            if (hidden) {
                usedHostNames.insert(pom2::utf8(he.path.filename()));
                hiddenFolded.insert(foldCase(pom2::utf8(he.path.filename())));
            } else if (!he.isDir)
                sources.emplace(he.prodosName, &he);
            else
                dirSources.emplace(he.prodosName, &he);
        }
    }
    // The host file of each served entry, under the name it has now: another
    // entry whose composed name lands on it takes a suffix (`DOC.1.txt`).
    std::unordered_map<std::string, std::string> owners;   // folded leaf -> ProDOS name
    if (servedDir)
        for (const auto& s : sources) {
            const SyncedState now = readSynced(w.sticky, hostNameMapKey(pom2::fsPath(hostFolder)) + "/" + s.first);
            owners.emplace(foldCase(now.known && !now.leaf.empty() ? now.leaf
                                        : pom2::utf8(s.second->path.filename())), s.first);
        }
    // The spelling to use for `wanted`: the file itself when it exists, else
    // a case variant already on disk, else `wanted`. `found` says whether
    // anything on disk answered.
    auto reuseExistingSpelling = [&](const std::string& wanted, bool& found) {
        found = true;
        std::error_code xec;
        if (fs::exists(pom2::fsPath(hostFolder) / pom2::fsPath(wanted), xec)) return wanted;
        const auto it = existingHostNames.find(foldCase(wanted));
        if (it != existingHostNames.end()) return it->second;
        found = false;
        return wanted;
    };

    std::uint16_t curBlock = firstBlock;
    std::size_t   guard    = 0;
    while (curBlock != 0 && guard++ < kMaxDirBlockChain) {
        if (curBlock >= totalBlocks) {
            pom2::log().warn("ProDOSVol",
                "decode: directory block " + std::to_string(curBlock) +
                " is outside the volume under " + hostFolder);
            r.aborted = true;
            break;
        }
        // Cycle / alias guard: a directory block reached a second time (via
        // a next-block pointer looping back, or a subdir key_pointer aliasing
        // a block already walked) would replay its entire subtree.
        if (!w.expanded.insert(curBlock).second) {
            pom2::log().warn("ProDOSVol",
                "decode: directory block " + std::to_string(curBlock) +
                " already walked (cyclic volume) — stopping chain under " +
                hostFolder);
            ++r.dirsSkipped;
            break;
        }
        const std::uint8_t* blk = blockPtr(curBlock);

        for (std::size_t slot = 0; slot < kVolDirEntriesKN; ++slot) {
            const std::size_t off = 4 + slot * kEntryLength;
            if (off + kEntryLength > kBlockBytes) break;
            const std::uint8_t* e = blk + off;
            const std::uint8_t storage = static_cast<std::uint8_t>(e[0] >> 4);
            const std::uint8_t nameLen = e[0] & 0x0F;
            if (storage == 0 || nameLen == 0)            continue;   // empty
            if (storage == kStorageVolDir ||
                storage == kStorageSubdirHeader)         continue;   // headers

            std::string name(reinterpret_cast<const char*>(e + 1), nameLen);
            const std::uint16_t keyPtr = rd16(e + 0x11);
            if (keyPtr == 0 || keyPtr >= totalBlocks) {
                ++r.filesSkipped;
                if (isProDOSLegalName(name)) noteUnsaved(r, name);
                continue;
            }

            // Subdirectory entry → recurse.
            if (storage == kStorageSubdirEntry) {
                const std::string rawDirName = name;
                while (!name.empty() && name.back() == '.') name.pop_back();
                // The name is decoded from untrusted (guest-writable) image
                // bytes; reject anything that isn't a safe single component
                // before joining it to the host folder (path-traversal guard).
                // `hostDirStem` is that component: the name itself, or its
                // escaped form when it starts with a period.
                std::string hostDirStem = name;
                if (!isHostSafeProDOSName(name) &&
                    !escapeLeadingDot(name, hostDirStem)) {
                    pom2::log().warn("ProDOSVol",
                        "decode: skipping unsafe subdir name under " + hostFolder);
                    ++r.filesSkipped;
                    ++r.dirsSkipped;
                    // See the file branch below for the legal/illegal split.
                    if (isProDOSLegalName(name)) noteUnsaved(r, name);
                    continue;
                }
                // Refuse before touching the host filesystem: an entry whose
                // key_pointer names an already-walked block is a cycle, and
                // creating its directory would let a crafted volume mint host
                // directories for free.
                if (w.expanded.count(keyPtr) != 0) {
                    pom2::log().warn("ProDOSVol",
                        "decode: subdir '" + name + "' points at already-walked "
                        "block " + std::to_string(keyPtr) + " (cyclic volume) "
                        "— skipping");
                    ++r.dirsSkipped;
                    continue;
                }
                if (w.dirsLeft == 0) {
                    pom2::log().warn("ProDOSVol",
                        "decode: directory budget (" +
                        std::to_string(kMaxDecodeDirs) +
                        ") exhausted — host tree is partial");
                    ++r.dirsSkipped;
                    r.aborted = true;
                    return;
                }
                // The served host folder this entry came from, when there is
                // one: back into it, whatever the ProDOS spelling.
                std::string dirHost;
                bool ownSource = false;
                if (const auto d = dirSources.find(rawDirName); d != dirSources.end()) {
                    const std::string src = pom2::utf8(d->second->path.filename());
                    if (usedHostNames.count(src) == 0) { dirHost = src; ownSource = true; }
                }
                if (dirHost.empty()) {
                    bool onDisk = false;
                    const std::string sp = reuseExistingSpelling(hostDirStem, onDisk);
                    std::error_code dec;
                    dirHost = (onDisk && fs::is_directory(pom2::fsPath(hostFolder) / pom2::fsPath(sp), dec))
                        ? sp : hostDirStem;
                }
                const fs::path subDest = pom2::fsPath(hostFolder) /
                    pom2::fsPath(reserveHostDirName(usedHostNames, usedFolded, pom2::fsPath(hostFolder), dirHost, ownSource,
                        [&](const std::string& leaf) {
                            return std::any_of(dirSources.begin(), dirSources.end(), [&](const auto& d) {
                                return foldCase(pom2::utf8(d.second->path.filename())) == foldCase(leaf); });
                        }));
                if (!destStaysInsideRoot(w, subDest)) {
                    pom2::log().warn("ProDOSVol",
                        "decode: refusing subdir " + pom2::utf8(subDest) +
                        " — it resolves outside the served folder");
                    ++r.filesSkipped;
                    ++r.dirsSkipped;
                    noteUnsaved(r, name);
                    continue;
                }
                std::error_code ec;
                ensureDirectory(subDest, ec);
                if (ec) {
                    pom2::log().warn("ProDOSVol",
                        "cannot create subdir " + pom2::utf8(subDest) + ": " + ec.message());
                    ++r.filesSkipped;
                    ++r.dirsSkipped;
                    // The directory and every file in it are the guest's data
                    // and none of it lands: say so, so the save fails and the
                    // blocks stay dirty (bug hunt 2026-10-23).
                    noteUnsaved(r, name);
                    continue;
                }
                --w.dirsLeft;
                ++r.dirsCreated;
                decodeOneDir(w, keyPtr, pom2::utf8(subDest), depth + 1);
                if (w.ioFailed) return;
                continue;
            }

            if (storage != kStorageSeedling && storage != kStorageSapling &&
                storage != kStorageTree) {
                ++r.filesSkipped;                                    // weird
                if (isProDOSLegalName(name)) noteUnsaved(r, name);
                continue;
            }

            const std::uint8_t  fileType = e[0x10];
            const std::uint32_t eof      = rd24(e + 0x15);

            // One ceiling for the three storage types: SET_EOF moves the EOF
            // of a seedling or a sapling past what its blocks reach.
            // [C] Run on ProDOS 1.1.1, 1.9, 2.0.3 and 2.4.3: SET_EOF 200000
            //     on a 3000-byte sapling leaves storage type 2 and its 7
            //     blocks; past them it reads as zeros (not read on 1.9).
            // [B] ProDOS 8 TRM § 4.5.9: "no blocks are allocated". Its
            //     § B.3.3 ("no more than 128K bytes") does not hold here.
            if (eof > kTreeMaxBytes) {
                pom2::log().warn("ProDOSVol",
                    "skipping oversize file in decode: " + name);
                ++r.filesSkipped;
                if (isProDOSLegalName(name)) noteUnsaved(r, name);
                continue;
            }
            if (eof > w.readLeft) {
                pom2::log().warn("ProDOSVol",
                    "decode: " + std::to_string(kMaxDecodeReadBytes >> 20) +
                    " MB read this pass — not reading " + name);
                ++r.filesSkipped;
                if (isProDOSLegalName(name)) noteUnsaved(r, name);
                continue;
            }
            w.readLeft -= eof;   // the WRITE budget is charged at the write

            std::vector<std::uint8_t> data;
            data.reserve(eof);

            // Read one index block: 256 entries, low bytes at 0..255 and high
            // bytes at 256..511. Shared by the sapling (data blocks) and the
            // tree (a master index of index blocks).
            auto indexEntry = [&](std::size_t block, std::size_t i) -> std::uint16_t {
                const std::uint8_t* idx = blockPtr(block);
                return static_cast<std::uint16_t>(idx[i]) |
                       static_cast<std::uint16_t>(idx[256 + i]) << 8;
            };
            // Append up to `remaining` bytes of the data blocks listed in the
            // index block `block`, starting at its entry 0.
            auto appendFromIndex = [&](std::size_t block, std::size_t& remaining) {
                for (std::size_t i = 0; i < 256 && remaining > 0; ++i) {
                    const std::uint16_t db = indexEntry(block, i);
                    const std::size_t take =
                        std::min<std::size_t>(remaining, kBlockBytes);
                    if (db == 0) {
                        // Sparse hole: ProDOS reads an unallocated index entry
                        // back as a zero-filled block. Zero-fill and CONTINUE
                        // — the file's EOF terminates the read, not the hole.
                        data.insert(data.end(), take, 0u);
                    } else if (db >= totalBlocks) {
                        return false;   // genuinely out-of-range pointer
                    } else {
                        const std::uint8_t* d = blockPtr(db);
                        data.insert(data.end(), d, d + take);
                    }
                    remaining -= take;
                }
                return true;
            };

            if (storage == kStorageSeedling) {
                const std::uint8_t* d = blockPtr(keyPtr);
                const std::size_t   take = std::min<std::size_t>(eof, kBlockBytes);
                data.insert(data.end(), d, d + take);
                // [C] Run on ProDOS 1.1.1, 1.9, 2.0.3 and 2.4.3: SET_EOF past
                // $200 leaves a seedling a seedling; the rest reads as zeros.
                // [B] ProDOS 8 Technical Note #30 "Sparse Station" (May 1992),
                // § "One more thing" (text): what 2.0.1 fixed is a SECOND
                // SET_EOF on such a file, not its making.
                if (eof > kBlockBytes) data.insert(data.end(), eof - kBlockBytes, 0u);
            } else if (storage == kStorageSapling) {
                // Sapling: keyPtr → index block listing the data blocks.
                std::size_t remaining = eof;
                // What lies past the 256 entries is zeros; a bad pointer is not.
                if (appendFromIndex(keyPtr, remaining) && remaining > 0)
                    data.insert(data.end(), remaining, 0u);
            } else {
                // Tree: keyPtr → MASTER index block, whose 256 entries are
                // themselves index blocks, each listing 256 data blocks.
                // The directory entry's 24-bit EOF determines how much to read.
                std::size_t remaining = eof;
                for (std::size_t i = 0; i < 256 && remaining > 0; ++i) {
                    const std::uint16_t ib = indexEntry(keyPtr, i);
                    if (ib == 0) {
                        // A whole sparse sub-index: 256 zero blocks, or what
                        // is left of the file, whichever is shorter.
                        const std::size_t take =
                            std::min<std::size_t>(remaining, 256 * kBlockBytes);
                        data.insert(data.end(), take, 0u);
                        remaining -= take;
                        continue;
                    }
                    if (ib >= totalBlocks) break;   // out-of-range → stop
                    if (!appendFromIndex(ib, remaining)) break;
                }
            }
            // Sparse holes were zero-filled above. A short read here means
            // an invalid block pointer, so publishing it would lose data.
            if (data.size() != eof) {
                pom2::log().warn("ProDOSVol",
                    "decode: file block pointer outside the volume: " + name);
                ++r.filesSkipped;
                if (isProDOSLegalName(name)) noteUnsaved(r, name);
                continue;
            }
            const std::uint64_t guestHash = hostNameMapHash(data);   // what the guest has, as served
            if (w.convertText && fileType == 0x04)
                convertTextNewlines(data, false);

            // Compose the host filename. `rawName` keeps the entry's exact
            // spelling for the identity lookup (the build can mint a trailing
            // dot); `name` is what the host path is built from.
            const std::string rawName = name;
            while (!name.empty() && name.back() == '.') name.pop_back();
            // Reject names that aren't a safe single host component — the image
            // is guest-writable, so a crafted entry could carry '/' or '..'
            // and escape `hostFolder` (path-traversal guard).
            // A name that starts with a period has a host spelling of its own
            // (HostFileTag.h, the leading-dot escape) and is no longer one of these.
            std::string escapedStem;
            const bool escaped = !isHostSafeProDOSName(name) &&
                                 escapeLeadingDot(name, escapedStem);
            if (!escaped && !isHostSafeProDOSName(name)) {
                pom2::log().warn("ProDOSVol",
                    "decode: skipping unsafe file name under " + hostFolder);
                ++r.filesSkipped;
                // Only a name ProDOS itself could hold counts as LOST DATA.
                // `AUX` is a real file the guest has and the host refuses —
                // the user must be told, and the save must fail.
                // `../PWNED` or a name with a NUL is not a file any ProDOS
                // wrote: it is a crafted or corrupt entry, and failing every
                // future save of the volume over it would hand a hostile
                // image a way to jam the write-back for good.
                if (isProDOSLegalName(name)) noteUnsaved(r, name);
                continue;
            }
            const std::uint16_t auxType = rd16(e + 0x1F);
            // An escaped name ALWAYS carries its tag, never an extension: the
            // tag is what makes the escape count on the way back in.
            const std::string wanted = escaped
                ? escapedStem + hostFileTag(fileType, auxType)
                : hostNameForType(name, fileType, auxType);
            bool onDisk = false;
            std::string spelled = reuseExistingSpelling(wanted, onDisk);
            // The host file this entry came from, if the replay knows one.
            // Same metadata: write it in place (`README!` for `README.`).
            // Changed metadata: the entry IS that file with a new type or
            // aux type, not a new file beside it — rename, so `doc.bin`
            // turned into an AppleWorks document becomes `DOC#1A0000`
            // rather than leaving `doc.bin` to be served as a second entry
            // on the next mount. Nothing is done when the source's name is
            // already spoken for in this pass, or when the composed name
            // already exists on disk (then that file is the destination).
            fs::path renameFrom;
            bool ownSource = false;
            const auto src = sources.find(rawName);
            // What the mount served under this name, when its map says so, and
            // what it last synced since (bug hunt 2026-11-07). The guest is
            // the authority only over what it CHANGED: bytes it never touched
            // must not overwrite a host replacement whose mtime predates the
            // stamp (`cp -p`, `rsync -a`, a restore — the preserve rule below
            // cannot see it), and a lock it never touched must not undo a host
            // `chmod`. Only the metadata it changed lands on such a file.
            const HostEntry* const source =
                (src != sources.end() && src->second->mountHashed) ? src->second : nullptr;
            const std::string syncId = hostNameMapKey(pom2::fsPath(hostFolder)) + "/" + rawName;
            const SyncedState last = readSynced(w.sticky, syncId);
            const SyncedState synced = source ? last : SyncedState{};
            const bool guestUnchanged = last.known ? last.hash == guestHash
                                                   : source && source->mountHash == guestHash;
            const bool guestLocked = (e[0x1E] & 0x02) == 0;
            const bool driveLock = !source || guestLocked !=
                (synced.known ? synced.locked : (source->mountAccess & 0x02) == 0);
            // `wrote`: the host file holds `data` now. Otherwise what was last
            // known of its bytes stands: an edit made there since must still
            // read as one at the next pass.
            auto applyLock = [&](const fs::path& p, bool wrote) {
                if (driveLock) applyAccessByteToHost(p, e[0x1E]);
                if (!w.mountNames) return;
                SyncedState now{true, guestHash, guestLocked, last.hasHostHash, last.hostHash,
                                pom2::utf8(p.filename())};
                if (wrote) { now.hasHostHash = true; now.hostHash = hostNameMapHash(data); }
                writeSynced(w.sticky, syncId, now);
            };
            // Where the entry's host file is: the name the last pass gave it,
            // else the one it was served from.
            const auto onHost = [&](const std::string& leaf) {
                std::error_code xec;
                return !leaf.empty() && (fs::exists(pom2::fsPath(hostFolder) / pom2::fsPath(leaf), xec) || xec);
            };
            const std::string srcName = src != sources.end()
                ? pom2::utf8(src->second->path.filename()) : std::string();
            const std::string heldName = last.known && !last.leaf.empty() ? last.leaf : srcName;
            // Deleted on the host and unchanged by the guest: the deletion
            // stands (rewriting it brought every deleted file back).
            if (guestUnchanged && !heldName.empty() && !onHost(heldName)) continue;
            if (!heldName.empty() && usedHostNames.count(heldName) == 0) {
                const bool sameKind = src != sources.end() && src->second->fileType == fileType &&
                                      src->second->auxType == auxType;
                if ((sameKind && heldName == srcName) || (heldName == wanted && onHost(heldName))) {
                    spelled   = heldName;
                    onDisk    = true;
                    ownSource = true;
                } else if (sameKind && !onHost(srcName)) {
                    spelled    = srcName;          // the type it was served with is back
                    renameFrom = pom2::fsPath(hostFolder) / pom2::fsPath(heldName);
                } else if (!onDisk) {
                    renameFrom = pom2::fsPath(hostFolder) / pom2::fsPath(heldName);
                }
            }
            // A name that folds onto a hidden host file is taken, whatever
            // its case — the suffix below then gives the guest's file its own.
            const auto owner = owners.find(foldCase(spelled));
            if (hiddenFolded.count(foldCase(spelled)) || (owner != owners.end() && owner->second != rawName)) {
                usedHostNames.insert(spelled);
                onDisk = false;
            }
            std::string hostName =
                reserveHostName(usedHostNames, spelled, &usedFolded, ownSource);
            if (hostName != spelled) renameFrom.clear();  // suffixed: a fresh file
            fs::path dest = pom2::fsPath(hostFolder) / pom2::fsPath(hostName);
            // A host DIRECTORY of that name (the guest deleted it, which is not
            // mirrored, and made a file DATA): the tagged spelling is free.
            // Writing over the directory failed, and stopped every later save.
            if (std::error_code dec; fs::is_directory(dest, dec)) {
                hostName = reserveHostName(usedHostNames, (escaped ? escapedStem : name) +
                                           hostFileTag(fileType, auxType), &usedFolded);
                dest = pom2::fsPath(hostFolder) / pom2::fsPath(hostName);
                if (fs::is_directory(dest, dec)) {
                    ++r.filesSkipped;
                    noteUnsaved(r, name);
                    continue;
                }
            }
            // A FIFO, a device or a socket under that name, or a link to one:
            // opening it to compare blocked for ever, inside the commit every
            // block image waits behind (bug hunt 2026-12-20; the link case
            // 2026-12-22). Not written, and unsaved.
            if (hostSpecialFile(dest) || (!renameFrom.empty() && hostSpecialFile(renameFrom))) {
                pom2::log().warn("ProDOSVol", "decode: not a regular file, not written: " + pom2::utf8(dest));
                ++r.filesSkipped;
                noteUnsaved(r, name);
                continue;
            }
            // Unchanged bytes, and the entry is still that host file: keep it.
            if (guestUnchanged && ((ownSource && hostName == spelled) || !renameFrom.empty())) {
                if (renameFrom.empty()) {
                    if (destStaysInsideRoot(w, dest)) applyLock(dest, false);
                    continue;
                }
                std::error_code rec;
                if (destStaysInsideRoot(w, dest) && destStaysInsideRoot(w, renameFrom)) {
                    fs::rename(renameFrom, dest, rec);
                    if (!rec) {
                        ++r.filesWritten;
                        existingHostNames.erase(foldCase(pom2::utf8(renameFrom.filename())));
                        existingHostNames[foldCase(hostName)] = hostName;
                        applyLock(dest, false);
                        continue;
                    }
                }
            }
            // Text exchange: the volume holds CR, the decode composes LF —
            // so a host file kept in CRLF (or old-Mac CR) was rewritten on
            // the first flush although the guest never touched it (bug hunt
            // 2026-10-23). Answer in the host file's own convention.
            if (w.convertText && fileType == 0x04) {
                const fs::path& existing = renameFrom.empty() ? dest : renameFrom;
                // Only a regular file is opened (a link followed): the guard
                // above refuses the rest, and this keeps the probe safe if a
                // path to it is ever added that skips that guard.
                std::error_code rfe;
                std::ifstream in;
                if (fs::is_regular_file(existing, rfe)) in.open(existing, std::ios::binary);
                if (in.is_open() && in) {
                    std::vector<char> head(64 * 1024);
                    in.read(head.data(), static_cast<std::streamsize>(head.size()));
                    head.resize(static_cast<std::size_t>(in.gcount()));
                    bool crlf = false, loneCr = false, lf = false;
                    for (std::size_t k = 0; k < head.size(); ++k) {
                        if (head[k] == '\r') {
                            if (k + 1 < head.size() && head[k + 1] == '\n') { crlf = true; ++k; }
                            else loneCr = true;
                        } else if (head[k] == '\n') lf = true;
                    }
                    if (crlf || (loneCr && !lf)) {
                        std::vector<std::uint8_t> out;
                        out.reserve(data.size() + data.size() / 16);
                        for (std::uint8_t c : data) {
                            if (c == '\n') {
                                out.push_back('\r');
                                if (crlf) out.push_back('\n');
                            } else out.push_back(c);
                        }
                        data.swap(out);
                    }
                }
            }
            // A symlink inside the folder is served (nameHostDir) but never
            // written through (destStaysInsideRoot). Unchanged, it is no save
            // at all: refusing it failed EVERY flush, naming a file the guest
            // never touched (bug hunt 2026-10-23). Changed, it is refused.
            if (ownSource) {
                std::error_code lec;
                if (fs::is_symlink(fs::symlink_status(dest, lec)) && !lec &&
                    fs::file_size(dest, lec) == data.size() && !lec) {
                    std::ifstream current(dest, std::ios::binary);
                    std::vector<std::uint8_t> hostBytes(data.size());
                    current.read(reinterpret_cast<char*>(hostBytes.data()),
                                 static_cast<std::streamsize>(data.size()));
                    if (current && hostBytes == data) continue;
                }
            }
            if (!destStaysInsideRoot(w, dest)) {
                pom2::log().warn("ProDOSVol",
                    "decode: refusing " + pom2::utf8(dest) +
                    " — it resolves outside the served folder");
                ++r.filesSkipped;
                noteUnsaved(r, name);
                continue;
            }
            // A symlink, or a path outside the root, is not something to
            // rename: leave it alone and write a fresh file instead.
            if (!renameFrom.empty() && !destStaysInsideRoot(w, renameFrom))
                renameFrom.clear();
            // Preserve host edits made since mount. For a rename, check the
            // original file's mtime before replacing it. The date is not
            // enough: a file moved in, or restored with its date kept, is
            // older than the mount. `foreign` compares the bytes with what
            // this mount served or last wrote there.
            const bool foreign = w.mountNames &&
                hostFileIsForeign(renameFrom.empty() ? dest : renameFrom, data, last,
                                  source ? &source->mountHash : nullptr,
                                  servedDir && src != sources.end() && !source, srcName,
                                  // as it was SERVED, whatever the guest made of it
                                  w.convertText && source && source->fileType == 0x04);
            if (w.newerThan || foreign) {
                std::error_code mec;
                const fs::path& probe = renameFrom.empty() ? dest : renameFrom;
                const auto mtime = fs::last_write_time(probe, mec);
                const std::string key = pom2::utf8(probe.lexically_normal());
                const bool sticky = w.sticky && w.sticky->count(key) != 0;
                if (sticky || foreign || (!mec && w.newerThan && mtime > *w.newerThan)) {
                    if (w.sticky) w.sticky->insert(key);
                    if (renameFrom.empty()) {
                        std::error_code sec;
                        if (fs::file_size(probe, sec) == data.size() && !sec) {
                            std::ifstream current(probe, std::ios::binary);
                            std::vector<std::uint8_t> hostBytes(data.size());
                            current.read(reinterpret_cast<char*>(hostBytes.data()),
                                         static_cast<std::streamsize>(data.size()));
                            if (current && hostBytes == data) continue;
                        }
                    }
                    // The next folder scan skips the hidden tree of guest copies.
                    std::error_code relEc;
                    const fs::path relative = fs::relative(
                        pom2::fsPath(hostFolder), w.rootReal, relEc);
                    const fs::path baseCopy = w.rootReal / ".pom2-conflicts" /
                        relative / pom2::fsPath(hostName);
                    if (relEc || !destStaysInsideRoot(w, baseCopy)) {
                        noteUnsaved(r, name);
                        ++r.filesSkipped;
                        continue;
                    }
                    ensureDirectory(baseCopy.parent_path(), relEc);
                    if (relEc) {
                        r.error = "cannot create conflict folder: " + relEc.message();
                        w.ioFailed = true;
                        return;
                    }
                    if (data.size() > w.bytesLeft) {   // MED-4: charged at the write
                        pom2::log().warn("ProDOSVol",
                            "decode: " + std::to_string(kMaxLogicalBytes >> 20) +
                            " MB written this pass — no conflict copy of " + name);
                        noteUnsaved(r, name);
                        ++r.filesSkipped;
                        continue;
                    }
                    fs::path copy;
                    std::string conflictError;
                    for (unsigned suffix = 0; suffix < 10000; ++suffix) {
                        const fs::path candidate = suffix == 0 ? baseCopy :
                            pom2::fsPath(pom2::utf8(baseCopy) + "." + std::to_string(suffix));
                        if (!destStaysInsideRoot(w, candidate)) break;
                        const auto saved = writeFileAtomic(
                            candidate, data, conflictError, true);
                        if (saved == FileWriteResult::Error) {
                            r.error = conflictError;
                            w.ioFailed = true;
                            return;
                        }
                        if (saved != FileWriteResult::Exists) {
                            copy = candidate;
                            break;
                        }
                    }
                    if (copy.empty()) {
                        r.error = "cannot reserve a conflict copy for " + hostName;
                        w.ioFailed = true;
                        return;
                    }
                    w.bytesLeft -= data.size();
                    ++r.filesConflicted;
                    if (r.conflictNames.size() < 4)
                        r.conflictNames.push_back(name);
                    pom2::log().warn("ProDOSVol", "host kept " +
                        pom2::utf8(probe) + "; guest copy stored at " +
                        pom2::utf8(copy));
                    ++r.filesSkipped;
                    continue;
                }
            }
            // The write budget bounds what the host is MADE to write. A file
            // whose bytes the host already holds costs nothing (MED-4); one
            // that would be written past the budget is refused before its
            // rename, so a refusal leaves the host file exactly as it was.
            if (data.size() > w.bytesLeft &&
                !hostFileHolds(renameFrom.empty() ? dest : renameFrom, data)) {
                pom2::log().warn("ProDOSVol",
                    "decode: " + std::to_string(kMaxLogicalBytes >> 20) +
                    " MB written this pass — not writing " + name);
                ++r.filesSkipped;
                noteUnsaved(r, name);
                continue;
            }
            bool renamed = false;
            if (!renameFrom.empty()) {
                std::error_code rec;
                fs::rename(renameFrom, dest, rec);
                if (rec) {
                    pom2::log().warn("ProDOSVol",
                        "decode: cannot rename " + pom2::utf8(renameFrom) +
                        " to " + hostName + " (" + rec.message() +
                        "); writing a new file beside it");
                } else {
                    renamed = true;
                    pom2::log().info("ProDOSVol",
                        "decode: " + pom2::utf8(renameFrom.filename()) +
                        " → " + hostName + " (type/aux changed by the guest)");
                    existingHostNames.erase(
                        foldCase(pom2::utf8(renameFrom.filename())));
                    existingHostNames[foldCase(hostName)] = hostName;
                }
            }
            std::string writeErr;
            const FileWriteResult wr = writeFileAtomic(dest, data, writeErr);
            if (wr == FileWriteResult::Error) {
                r.error = writeErr;
                w.ioFailed = true;
                pom2::log().warn("ProDOSVol", "decode: " + r.error);
                return;
            }
            if (wr == FileWriteResult::Written) {
                ++r.filesWritten;
                w.bytesLeft -= std::min(w.bytesLeft, data.size());
                noteWriteTime(dest, w.stamp, w.newest);
            } else if (renamed) {
                ++r.filesWritten;          // same bytes, new metadata
            }
            // Whatever the bytes did, the entry's access byte is metadata the
            // guest may have changed on its own: a LOCK writes no data at all,
            // so this has to run on the Unchanged path too.
            applyLock(dest, true);
        }
        // Next directory block pointer is at offset 2 of every dir block.
        curBlock = rd16(blk + 2);
    }
    if (curBlock != 0 && curBlock < totalBlocks && guard > kMaxDirBlockChain) {
        // Never silent: entries past here are the guest's and none lands.
        pom2::log().warn("ProDOSVol",
            "decode: directory chain longer than the volume under " + hostFolder);
        r.aborted = true;
    }
}

}  // namespace

bool isProDOSLegalName(const std::string& name)
{
    // [B] ProDOS 8 Technical Reference Manual § 2.1 "Using Files" (p. 10,
    // page image of the typeset edition): a name "may contain capital letters
    // (A-Z), digits (0-9), and periods (.), and it must begin with a letter.
    // Lowercase letters are automatically converted to uppercase."
    // What a directory entry can hold: 1..15 characters of [A-Za-z0-9.],
    // never "." or "..". The MLI is stricter in two ways — capitals only, and
    // a letter first — and neither is applied here: a tool may write
    // lowercase into an entry, and A2osX writes `.PROFILE` (HostFileTag.h, the leading-dot
    // escape). This is the widest
    // set a well-formed entry presents, and the line between "a file the
    // guest really has" and "bytes no ProDOS wrote".
    if (name.empty() || name.size() > 15) return false;
    if (name == "." || name == "..")     return false;
    for (unsigned char c : name) {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                        (c >= '0' && c <= '9') || c == '.';
        if (!ok) return false;
    }
    return true;
}

bool isHostSafeProDOSName(const std::string& name)
{
    // A decoded entry name becomes a single host path component, so it must
    // not be empty, "." / "..", over-length, or contain anything outside the
    // ProDOS-legal set (which excludes '/', '\\', NUL → blocks traversal).
    if (!isProDOSLegalName(name)) return false;
    // A LEADING dot is refused too: the guest writes these bytes, and
    // `.bashrc` / `.git` / `.DS_Store` planted in the served folder are files
    // the host acts on and the next scan hides (buildVolumeFromFolder's own
    // filter skips dotfiles, so the user never sees what was left behind).
    // Refused AS A HOST COMPONENT — the entry itself is not lost: the decode
    // writes it under the escaped spelling (HostFileTag.h), because a guest
    // can legitimately own such a name (A2osX's `.PROFILE`).
    if (name.front() == '.') return false;
    // Windows DOS-device names. `CON`, `PRN`, `AUX`, `NUL`, `COM1`-`COM9`,
    // `LPT1`-`LPT9` are reserved in EVERY directory and with ANY extension:
    // `AUX.txt` opens the serial port, not a file. They are also perfectly
    // legal ProDOS names — `AUX` is one a guest would plausibly write — so a
    // write-back that met one on Windows opened a device and either hung on
    // it or wrote the volume's bytes to a port. Refused for all platforms so
    // a host folder decoded on Linux stays decodable on Windows (and vice
    // versa): a name that is safe on one machine and a device on another is
    // not a portable store.
    std::string stem = name.substr(0, name.find('.'));
    for (char& c : stem)
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    // `sanitiseProDOSName` keeps these out of the volume on the way in, so a
    // name that reaches here is one the guest minted itself.
    return !isDosDeviceStem(stem);
}

ProDOSDecodeResult decodeVolumeToFolder(
    const std::vector<std::uint8_t>& image,
    const std::string& hostFolder,
    const std::filesystem::file_time_type* preserveNewerThan,
    std::set<std::string>* stickyPreserved,
    bool convertText,
    const HostNameMap* mountNames)
{
    ProDOSDecodeResult r;

    if (image.size() < (kMinFirstDataBlock * kBlockBytes)) {
        r.error = "volume image too small (need ≥ "
                  + std::to_string(kMinFirstDataBlock * kBlockBytes) + " bytes)";
        return r;
    }
    if ((image.size() % kBlockBytes) != 0) {
        r.error = "volume image is not a whole number of 512-byte blocks";
        return r;
    }
    const std::size_t totalBlocks = image.size() / kBlockBytes;

    std::error_code ec;
    ensureDirectory(pom2::fsPath(hostFolder), ec);
    if (ec) {
        r.error = "cannot create host folder '" + hostFolder + "': " + ec.message();
        return r;
    }

    // Each directory owns at least one block, so the volume bounds the walk (STORAGE-014 #4).
    DecodeWalk walk{ image, totalBlocks, {}, std::max(kMaxDecodeDirs, totalBlocks),
                     kMaxLogicalBytes, kMaxDecodeReadBytes, r, false,
                     preserveNewerThan, stickyPreserved, convertText, {},
                     fs::file_time_type::clock::now(), {} };
    // Resolve the existing root once for all destination checks.
    walk.mountNames = mountNames;
    walk.rootReal = fs::weakly_canonical(pom2::fsPath(hostFolder), ec);
    if (ec || walk.rootReal.empty()) {
        r.error = "cannot resolve host folder '" + hostFolder + "'";
        return r;
    }
    decodeOneDir(walk, /*firstBlock=*/2, hostFolder, /*depth=*/0);

    // The stamp the caller must adopt. Every file the walk wrote carries
    // EXACTLY `walk.stamp` (noteWriteTime sets it), so the next decode's
    // `mtime > stamp` test is false for all of them — no clock comparison is
    // involved and none of them can read as a host edit. `walk.newest` only
    // moves if setting a timestamp failed somewhere, in which case the old
    // approximation is still applied on top.
    r.completedAt = walk.stamp;
    if (walk.newest > r.completedAt) r.completedAt = walk.newest;
    r.completedAtValid = true;

    if (walk.ioFailed) return r;

    if (r.aborted) {
        r.error = "volume directory walk incomplete (invalid block pointer or decode limit)";
    }

    // Report the files skipped so the caller can keep the volume dirty for
    // retry. Successfully written files stay on disk.
    if (r.filesUnsaved > 0) {
        std::string names;
        for (const auto& n : r.unsavedNames) {
            if (!names.empty()) names += ", ";
            names += n;
        }
        if (r.filesUnsaved > r.unsavedNames.size()) names += ", …";
        if (!r.error.empty()) r.error += ". ";
        r.error += std::to_string(r.filesUnsaved) +
                   " file(s) could not be written to '" + hostFolder +
                   "': " + names;
    }
    if (!r.error.empty()) {
        pom2::log().warn("ProDOSVol", "decode: " + r.error);
        return r;
    }
    r.ok = true;
    return r;
}

} // namespace pom2
