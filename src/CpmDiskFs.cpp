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

#include "CpmDiskFs.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <map>
#include <utility>

namespace pom2::cpmfs {

namespace {

constexpr uint8_t kDeleted = 0xE5;
constexpr int kRecordsPerExtent = 128;
constexpr int kRecordsPerBlock  = kBlockBytes / 128;
constexpr int kBlocksPerExtent  = 16;
constexpr int kDirBlocks        = 2;   // AL0 = $C0 (CpmDiskFs.h)

// Free: $E5, or 32 zero bytes — a directory sector the formatter never
// wrote (ALS 3.01C Disks 2 and 3 end in one). CP/M would read such an entry
// as a user-0 file with a name of NULs and no blocks; nothing can open it.
bool unused(const uint8_t* e)
{
    if (e[0] == kDeleted) return true;
    for (int i = 0; i < 32; ++i) if (e[i]) return false;
    return true;
}

// CP/M 3's entries that hold no blocks: the directory label (user $20), an
// SFCB (user $21, date stamps for the three entries before it) and an XFCB (a
// file's password, user $10 + its own). Their bytes 16-31 are a password or
// stamps, never allocation: [B] DRI, CP/M 3 Programmer's Guide (Jan. 1983)
// § 2.3.6, Fig. 2-1, pp. 42-43 (OCR text); the ALS card's CP/M Plus writes all
// three. An XFCB holds no records (byte 15): cpm60k.dsk's user-31 entry does,
// and its blocks count.
bool cpm3Meta(const uint8_t* e)
{
    return e[0] == 0x20 || e[0] == 0x21 || ((e[0] & 0xF0) == 0x10 && e[15] == 0);
}

// A user number 0-31, eleven printable name bytes (attribute bits masked) and
// block numbers inside the disk.
bool wellFormed(const uint8_t* e)
{
    if (e[0] > 31 || e[15] > 0x80) return false;
    for (int i = 1; i <= 11; ++i) {
        const uint8_t c = e[i] & 0x7F;
        if (c < 0x20 || c >= 0x7F) return false;
    }
    return std::all_of(e + 16, e + 32, [](uint8_t b) { return b <= kMaxReadBlock; });
}

// An entry that names a file. In slots 0-47 `open` has checked every one;
// slots 48-63 can hold anything, since CP/M never reads them.
bool holdsFile(const uint8_t* e) { return !unused(e) && !cpm3Meta(e) && wellFormed(e); }

int extentNumber(const uint8_t* e) { return (e[12] & 0x1F) + 32 * (e[14] & 0x3F); }

// Another system's structure on a disk whose CP/M directory reads as empty.
// An all-free directory is not proof of CP/M: `unused` takes 32 zero bytes
// as free, and track 3 is all zeros on a lightly used DOS 3.3 disk (DOS
// allocates from track 18 outward and reaches track 3 last) and on a freshly
// formatted 140 KB ProDOS volume (blocks 24-31). `pom2_cpm put` on either
// used to write a CP/M directory over the other system's data. A disk CP/M
// formatted is $E5 throughout, which matches neither test below.
//
// [B] Beneath Apple DOS ch. 4, the VTOC (track 17, sector 0): $27 = 122
//     T/S pairs per list, $34 = 35 tracks, $35 = 16 sectors, $36-$37 = 256
//     bytes per sector — the checks Dos33Disk::open makes.
// [B] ProDOS 8 Technical Reference Manual § B.2.2, the volume directory
//     header (block 2, from byte 4): storage type $F with a non-zero name
//     length, entry_length $27 and entries_per_block $0D.
// Both are looked for in all three sector orders, as the directory is.
const uint8_t* sectorIn(const std::vector<uint8_t>& img, SectorOrder o, int track, int dosSector)
{
    const int pos = o == SectorOrder::Prodos ? kDosToProdos[dosSector]
                  : o == SectorOrder::Cpm    ? kDosToCpm[dosSector]
                  : dosSector;
    return img.data() + (size_t(track) * 16 + size_t(pos)) * 256;
}

const char* foreignFileSystem(const std::vector<uint8_t>& img)
{
    // ProDOS block 2's first half is ProDOS-order position 4 of track 0.
    int prodosPos4 = 0;
    for (int d = 0; d < 16; ++d) if (kDosToProdos[d] == 4) prodosPos4 = d;
    for (const SectorOrder o : { SectorOrder::Dos, SectorOrder::Prodos, SectorOrder::Cpm }) {
        const uint8_t* v = sectorIn(img, o, 17, 0);
        if (v[0x27] == 122 && v[0x34] == 35 && v[0x35] == 16 && v[0x36] == 0x00
            && v[0x37] == 0x01 && v[0x01] < 35 && v[0x02] < 16)
            return "a DOS 3.3 VTOC on track 17";
        const uint8_t* h = sectorIn(img, o, 0, prodosPos4) + 4;
        if ((h[0] >> 4) == 0x0F && (h[0] & 0x0F) != 0 && h[0x1F] == 0x27 && h[0x20] == 0x0D)
            return "a ProDOS volume directory in block 2";
    }
    return nullptr;
}

std::string displayName(const uint8_t* e)
{
    std::string base, ext;
    for (int i = 1; i <= 8; ++i)  base.push_back(char(e[i] & 0x7F));
    for (int i = 9; i <= 11; ++i) ext.push_back(char(e[i] & 0x7F));
    while (!base.empty() && base.back() == ' ') base.pop_back();
    while (!ext.empty() && ext.back() == ' ') ext.pop_back();
    return ext.empty() ? base : base + "." + ext;
}

bool sameName(const uint8_t* e, const std::string& name11)
{
    // Case-insensitive: the request is upper-cased (toDirName), but a
    // directory can hold lower-case bytes (MBASIC's SAVE "foo" keeps them),
    // and `ls` listed such a file that get / rm could not find and put did
    // not replace (bug hunt 2026-12-09).
    for (int i = 0; i < 11; ++i)
        if (std::toupper(e[1 + i] & 0x7F) != std::toupper(uint8_t(name11[size_t(i)])))
            return false;
    return true;
}

} // namespace

SectorOrder orderForPath(const std::string& path)
{
    const auto dot = path.find_last_of('.');
    std::string ext = dot == std::string::npos ? std::string() : path.substr(dot + 1);
    for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (ext == "po") return SectorOrder::Prodos;
    if (ext == "cpm") return SectorOrder::Cpm;
    return SectorOrder::Dos;
}

bool CpmDisk::toDirName(const std::string& name, std::string& out11)
{
    // CCP's delimiters (CP/M 2.2 CCP `delim`) plus the wildcards: a file
    // named with one of them can be written but never typed again.
    static const char* kBad = "<>.,;:=?*[]%|()/\\ ";
    const auto dot = name.find('.');
    std::string base = name.substr(0, dot);
    std::string ext  = dot == std::string::npos ? std::string() : name.substr(dot + 1);
    if (base.empty() || base.size() > 8 || ext.size() > 3) return false;
    out11.assign(11, ' ');
    auto put = [&](const std::string& s, size_t at) {
        for (size_t i = 0; i < s.size(); ++i) {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            if (c < 0x21 || c > 0x7E || std::strchr(kBad, c)) return false;
            out11[at + i] = char(std::toupper(c));
        }
        return true;
    };
    return put(base, 0) && put(ext, 8);
}

uint8_t* CpmDisk::sector(int track, int dosSector)
{
    const int pos = order_ == SectorOrder::Prodos ? kDosToProdos[dosSector]
                  : order_ == SectorOrder::Cpm    ? kDosToCpm[dosSector]
                  : dosSector;
    return image_.data() + (size_t(track) * 16 + size_t(pos)) * 256;
}

const uint8_t* CpmDisk::sector(int track, int dosSector) const
{
    return const_cast<CpmDisk*>(this)->sector(track, dosSector);
}

// Block b = 4 consecutive logical sectors of the data area. The track
// wraps modulo 35: the 60K system's blocks 128-139 are tracks 0-2.
void CpmDisk::readBlock(int block, uint8_t* out) const
{
    for (int i = 0; i < 4; ++i) {
        const int n = block * 4 + i;
        const int track = (kReservedTracks + n / 16) % 35;
        std::memcpy(out + i * 256, sector(track, kSkew[n % 16]), 256);
    }
}

void CpmDisk::writeBlock(int block, const uint8_t* in)
{
    for (int i = 0; i < 4; ++i) {
        const int n = block * 4 + i;
        const int track = (kReservedTracks + n / 16) % 35;
        std::memcpy(sector(track, kSkew[n % 16]), in + i * 256, 256);
    }
}

void CpmDisk::loadDirectory()
{
    uint8_t buf[kDirBlocks * kBlockBytes];
    for (int b = 0; b < kDirBlocks; ++b) readBlock(b, buf + b * kBlockBytes);
    std::memcpy(dir_, buf, sizeof dir_);
}

void CpmDisk::storeDirectory()
{
    uint8_t buf[kDirBlocks * kBlockBytes];
    std::memcpy(buf, dir_, sizeof dir_);
    for (int b = 0; b < kDirBlocks; ++b) writeBlock(b, buf + b * kBlockBytes);
}

std::vector<uint8_t> CpmDisk::imageInOrder(SectorOrder order) const
{
    if (image_.empty()) return {};
    CpmDisk out;
    out.image_.assign(image_.size(), 0);
    out.order_ = order;
    for (int t = 0; t < 35; ++t)
        for (int s = 0; s < 16; ++s)
            std::memcpy(out.sector(t, s), sector(t, s), 256);
    return out.image_;
}

namespace {
const char* orderName(SectorOrder o)
{
    return o == SectorOrder::Prodos ? "ProDOS" : o == SectorOrder::Cpm ? "CP/M" : "DOS";
}
uint8_t orderBit(SectorOrder o) { return uint8_t(1u << int(o)); }
}  // namespace

// A file's first record as this order reads it: never written (128 bytes of
// $E5 from CP/M's format, or of $00 from a tool that formatted only the
// directory) means this order is not the one the files were written in.
// [F] A heuristic: a file whose first record really is 128 $E5 or $00 bytes
// sets the right order aside too. Zeros are common in a real file (a picture,
// a table), so `open` does not let them alone rule out an order: `zeros` false
// asks about $E5 only. A file that really begins with 128 $E5 bytes, on a
// nearly empty disk, can still be read and written in the wrong order; so can one
// that begins with zeros, on a disk whose name gives another order.
bool CpmDisk::firstRecordNeverWritten(bool zeros) const
{
    uint8_t blk[kBlockBytes];
    for (const auto& e : dir_) {
        if (!holdsFile(e) || extentNumber(e) != 0 || !e[15] || !e[16]) continue;
        readBlock(e[16], blk);
        if (std::all_of(blk, blk + 128, [](uint8_t b) { return b == kDeleted; }) ||
            (zeros && std::all_of(blk, blk + 128, [](uint8_t b) { return b == 0; }))) return true;
    }
    return false;
}

std::string CpmDisk::ambiguityNote() const
{
    if (!ambiguousOrders_) return {};
    std::string orders;
    for (const SectorOrder o : { SectorOrder::Dos, SectorOrder::Prodos, SectorOrder::Cpm })
        if (ambiguousOrders_ & orderBit(o)) orders += std::string(orders.empty() ? "" : ", ") + orderName(o);
    return "the CP/M directory reads the same in " + orders + " order, and a write in the "
           "wrong one lands on another file's sectors, so writes are refused, and what is read may be wrong: rename the "
           "image .dsk (DOS order), .po (ProDOS) or .cpm (CP/M order) and name the order "
           "(pom2_cpm --order dos|prodos|cpm)";
}

bool CpmDisk::open(std::vector<uint8_t> image, SectorOrder order, std::string& error,
                   bool orderKnown)
{
    order_ = namedOrder_ = order;
    orderOverridden_ = false;
    ambiguousOrders_ = 0;
    if (image.size() != kImageBytes) {
        image_.clear();
        error = "not a 140 KB 5.25\" image (" + std::to_string(image.size()) + " bytes)";
        return false;
    }
    image_ = std::move(image);
    // An entry is either free or well formed; a DOS 3.3 or ProDOS disk fails
    // this on its first one. Returns the number of files, or -1 when the
    // directory is not CP/M's. `slots`: all 64 first, since garbage in the
    // last sixteen usually betrays a wrong sector order; then, when no order
    // passes with written files, the 48 CP/M reads, where only a directory with files counts.
    int slots = kDirSlots;
    auto directoryIn = [&](SectorOrder o) {
        order_ = o;
        loadDirectory();
        int files = 0;
        for (int i = 0; i < slots; ++i) {
            const uint8_t* e = dir_[i];
            if (unused(e) || cpm3Meta(e)) continue;
            if (!wellFormed(e)) return -1;
            ++files;
        }
        return files || slots == kDirSlots ? files : -1;
    };
    const SectorOrder all[] = { SectorOrder::Dos, SectorOrder::Prodos, SectorOrder::Cpm };
    // The extension names an order; the directory proves one. A CP/M disk
    // saved as `.po` (or `.dsk` in CP/M order) used to be refused outright
    // (bug hunt 2026-11-07). Then the first order with files won, the
    // extension's: on a nearly empty disk the wrong order reads the SAME
    // directory (sectors 0 and 15 are fixed points of every skew; the others
    // hold $E5), and `put` wrote a DOS-order disk named .po in ProDOS order —
    // over the one sector of its only file (bug hunt 2026-12-22). Every order
    // is read now; see `open` in the header for the rule.
    int named = directoryIn(order);
    if (orderKnown) {
        if (named < 0) { slots = kDirEntries; named = directoryIn(order); }
        if (named > 0 || (named == 0 && !foreignFileSystem(image_))) return true;
        error = named == 0 ? std::string("no CP/M files, and the disk holds ")
                                 + foreignFileSystem(image_) + ": not a CP/M disk"
                           : std::string("no CP/M directory on track 3 in ")
                                 + orderName(order) + " order";
        image_.clear();
        return false;
    }
    uint8_t withFiles = 0, written = 0, zeroed = 0;
    auto tryOrder = [&](SectorOrder o) {
        if (directoryIn(o) <= 0) return;
        withFiles |= orderBit(o);
        if (!firstRecordNeverWritten(true)) written |= orderBit(o);
        else if (!firstRecordNeverWritten(false)) zeroed |= orderBit(o);
    };
    for (const SectorOrder o : all) tryOrder(o);
    if (!written && named < 0) {
        slots = kDirEntries;
        for (const SectorOrder o : all) tryOrder(o);
    }
    uint8_t fits = written ? written : withFiles;
    // The order the name gives is out: for $E5 the disk is misnamed; for zeros
    // alone, the file may begin with them. The other order was then taken
    // without a word, and a write in it destroyed the file (bug hunt 2026-12-30).
    if (written && !(written & orderBit(order))) fits |= zeroed;
    if (fits) {
        SectorOrder pick = order;
        if (!(fits & orderBit(order)))
            for (const SectorOrder o : all)
                if (fits & orderBit(o)) { pick = o; break; }
        orderOverridden_ = pick != order;
        if (fits & (fits - 1)) ambiguousOrders_ = fits;
        directoryIn(pick);
        return true;
    }
    if (named == 0) {
        // Empty: the extension's order — unless the "empty" directory is
        // another system's zeros (foreignFileSystem), which a write would
        // overwrite.
        if (const char* other = foreignFileSystem(image_)) {
            error = std::string("no CP/M files, and the disk holds ") + other
                  + ": not a CP/M disk";
            image_.clear();
            order_ = order;
            return false;
        }
        directoryIn(order);
        return true;
    }
    error = "no CP/M directory on track 3 (wrong sector order, or not a CP/M disk)";
    image_.clear();
    order_ = order;
    return false;
}

std::vector<bool> CpmDisk::usedBlocks() const
{
    std::vector<bool> used(kMaxReadBlock + 1, false);
    for (int b = 0; b < kDirBlocks; ++b) used[size_t(b)] = true;
    for (const auto& e : dir_) {
        if (!holdsFile(e)) continue;
        for (int i = 16; i < 32; ++i)
            if (e[i]) used[e[i]] = true;
    }
    return used;
}

int CpmDisk::freeBlocks() const
{
    if (image_.empty()) return 0;
    const auto used = usedBlocks();
    return int(std::count(used.begin(), used.begin() + kDataBlocks, false));
}

std::vector<int> CpmDisk::entriesOf(int user, const std::string& name11, bool unseen) const
{
    const int from = unseen ? kDirEntries : 0, to = unseen ? kDirSlots : kDirEntries;
    std::vector<int> out;
    if (image_.empty() || user < 0 || user > 15) return out;
    // The exact bytes first; else the case-insensitive match, but only when
    // every entry it finds carries the SAME 11 bytes — FOO.BAS and foo.BAS
    // side by side are two files, and merging them deleted both on rm and
    // interleaved their extents on get (bug hunt 2026-12-09, round 4).
    const auto exact = [&name11](const uint8_t* e) {
        for (int k = 0; k < 11; ++k)
            if ((e[1 + k] & 0x7F) != uint8_t(name11[size_t(k)])) return false;
        return true;
    };
    for (int i = from; i < to; ++i)
        if (holdsFile(dir_[i]) && dir_[i][0] == user && exact(dir_[i])) out.push_back(i);
    if (out.empty()) {
        for (int i = from; i < to; ++i)
            if (holdsFile(dir_[i]) && dir_[i][0] == user && sameName(dir_[i], name11))
                out.push_back(i);
        for (int i : out)
            for (int k = 1; k <= 11; ++k)
                if ((dir_[i][k] & 0x7F) != (dir_[out.front()][k] & 0x7F)) return {};
    }
    std::sort(out.begin(), out.end(), [this](int a, int b) {
        return extentNumber(dir_[a]) < extentNumber(dir_[b]);
    });
    return out;
}

std::vector<FileInfo> CpmDisk::list() const
{
    std::vector<FileInfo> files;
    if (image_.empty()) return files;
    // User and half of the directory, then name.
    std::map<std::pair<int, std::string>, size_t> index;
    std::map<size_t, int> firstExtent, lastExtent;
    // The blocks of the files CP/M sees: a stranded file that names one of
    // them has been written over.
    std::vector<bool> seen(kMaxReadBlock + 1, false);
    for (int s = 0; s < kDirEntries; ++s)
        if (holdsFile(dir_[s]))
            for (int i = 16; i < 32; ++i) seen[dir_[s][i]] = true;
    seen[0] = false;                            // 0 is "no block"
    for (int slot = 0; slot < kDirSlots; ++slot) {
        const uint8_t* e = dir_[slot];
        if (!holdsFile(e) || e[0] > 15) continue;   // free, label, system pseudo-file
        const std::string name = displayName(e);
        const auto key = std::make_pair(int(e[0]) + (slot >= kDirEntries ? 32 : 0), name);
        auto it = index.find(key);
        if (it == index.end()) {
            it = index.emplace(key, files.size()).first;
            FileInfo f;
            f.user = e[0];
            f.name = name;
            f.stranded = slot >= kDirEntries;
            files.push_back(f);
            firstExtent[it->second] = extentNumber(e);
            lastExtent[it->second] = -1;
        }
        FileInfo& f = files[it->second];
        if (f.stranded)
            for (int i = 16; i < 32; ++i) f.overwritten |= seen[e[i]];
        // t1' read-only, t2' SYS: bit 7 of the type bytes ([B], anyReadOnly).
        f.readOnly |= (e[9] & 0x80) != 0;
        f.system |= (e[10] & 0x80) != 0;
        for (int i = 16; i < 32; ++i) if (e[i]) ++f.blocks;
        const int x = extentNumber(e);
        firstExtent[it->second] = std::min(firstExtent[it->second], x);
        if (x > lastExtent[it->second]) {
            lastExtent[it->second] = x;
            f.bytes = uint32_t(x * kRecordsPerExtent + e[15]) * 128u;
        }
    }
    for (size_t i = 0; i < files.size(); ++i)
        if (files[i].stranded) {
            files[i].firstByte = uint32_t(firstExtent[i] * kRecordsPerExtent) * 128u;
            files[i].bytes -= files[i].firstByte;
        }
    return files;
}

std::string CpmDisk::strandedNote() const
{
    std::string names;
    bool part = false;
    for (const auto& f : list()) {
        if (!f.stranded) continue;
        names += (names.empty() ? "" : ", ") + std::to_string(f.user) + ":" + f.name;
        if (f.firstByte) names += " (a part, from byte " + std::to_string(f.firstByte) + ")";
        if (f.overwritten) names += " (partly overwritten)";
        part |= f.firstByte != 0;
    }
    if (names.empty()) return {};
    return "CP/M reads 48 directory entries and does not see these files, whose entries come "
           "after: " + names + ". It may write over them. Save each with pom2_cpm -u USER IMAGE "
           "get --unseen NAME HOSTFILE (or from the N-unseen folder in Disk Commander), delete it with "
           "pom2_cpm -u USER IMAGE rm --unseen NAME, then put it back under a name no other file has: a file "
           "CP/M sees under the same name is another file, and put would replace it"
         + (part ? ". A part may be the end of the file CP/M sees under that name: take both "
                   "with --binary and join them if they belong together" : "");
}

std::string CpmDisk::noSuchFile(int user, const std::string& name, bool unseen) const
{
    std::string n11;
    const bool other = toDirName(name, n11) && !entriesOf(user, n11, !unseen).empty();
    return name + ": no such file in user " + std::to_string(user)
         + (unseen ? " past the directory entries CP/M reads"
            : other ? " (there is one CP/M does not see: pom2_cpm --unseen)" : "");
}

std::vector<int> CpmDisk::locate(int user, const std::string& name, bool unseen,
                                 std::string& error) const
{
    // The name exactly as `list()` gives it first: the request below is
    // upper-cased, and a directory can hold format.COM beside FORMAT.COM, or
    // a name with a character the CCP would not take.
    const int from = unseen ? kDirEntries : 0, to = unseen ? kDirSlots : kDirEntries;
    std::vector<int> entries;
    if (!image_.empty() && user >= 0 && user <= 15)
        for (int i = from; i < to; ++i)
            if (holdsFile(dir_[i]) && dir_[i][0] == user && displayName(dir_[i]) == name)
                entries.push_back(i);
    std::sort(entries.begin(), entries.end(), [this](int a, int b) {
        return extentNumber(dir_[a]) < extentNumber(dir_[b]);
    });
    if (entries.empty()) {
        std::string n11;
        if (!toDirName(name, n11)) { error = "invalid CP/M file name: " + name; return {}; }
        entries = entriesOf(user, n11, unseen);
        if (entries.empty()) error = noSuchFile(user, name, unseen);
    }
    return entries;
}

bool CpmDisk::readFile(int user, const std::string& name, std::vector<uint8_t>& out,
                       std::string& error, bool unseen) const
{
    const auto entries = locate(user, name, unseen, error);
    if (entries.empty()) return false;
    const uint8_t* last = dir_[entries.back()];
    const int first = unseen ? extentNumber(dir_[entries.front()]) : 0;
    const size_t records = size_t(extentNumber(last) - first) * kRecordsPerExtent + last[15];
    out.assign(records * 128, 0x1A);
    uint8_t blk[kBlockBytes];
    for (int idx : entries) {
        const uint8_t* e = dir_[idx];
        const size_t base = size_t(extentNumber(e) - first) * kRecordsPerExtent * 128;
        for (int j = 0; j < kBlocksPerExtent; ++j) {
            if (!e[16 + j]) continue;          // a hole reads as ^Z
            const size_t at = base + size_t(j) * kBlockBytes;
            if (at >= out.size()) break;
            readBlock(e[16 + j], blk);
            std::memcpy(out.data() + at, blk, std::min<size_t>(kBlockBytes, out.size() - at));
        }
    }
    return true;
}

namespace {
// [B] Digital Research, CP/M 2.0 Interface Guide (1979) p. 6, the FCB (page
//     image): "t1' = 1 => Read/Only file, t2' = 1 => SYS file, no DIR list";
//     t1' is the high bit of the first type byte, directory byte 9.
// [B] CP/M Operating System Manual (July 1982), STAT (PDF p. 21, text layer):
//     "When a file is marked R/O, subsequent attempts to erase or write into
//     the file result in ... Bdos Err on d: File R/O".
// The DOS 3.3 sibling refuses its locked files the same way.
bool anyReadOnly(const std::vector<int>& entries, const uint8_t (*dir)[32])
{
    for (int idx : entries)
        if (dir[idx][9] & 0x80) return true;
    return false;
}
std::string readOnlyError(const std::string& name)
{
    return name + ": read-only (the CP/M R/O attribute; clear it in CP/M with "
                  "STAT " + name + " $R/W)";
}

// CP/M Plus keeps a file's password in an XFCB (user $10+n, same name) and its
// date stamps and password mode in the SFCB, ten bytes for each of the three
// entries before it. [B] DRI, CP/M 3 Programmer's Guide (text): function 19,
// "Directory XFCBs that were owned by the deleted files are also removed from
// the directory"; table 2-6, the SFCB. [B] DRI BDOS30.ASM (cpm3_src.zip):
// `rename` renames the XFCB, `make0` clears the ten bytes, `delete13` the mode.
std::vector<int> passwordEntries(const uint8_t (*dir)[32], int user, const uint8_t* entry)
{
    std::vector<int> found;
    for (int i = 0; i < kDirEntries; ++i) {
        const uint8_t* e = dir[i];
        bool same = e[0] == (0x10 | user) && e[15] == 0;
        for (int k = 1; k <= 11 && same; ++k) same = !((e[k] ^ entry[k]) & 0x7F);
        if (same) found.push_back(i);
    }
    return found;
}
uint8_t* stampsOf(uint8_t (*dir)[32], int idx)
{
    uint8_t* sfcb = dir[idx | 3];
    return (idx & 3) != 3 && sfcb[0] == 0x21 ? sfcb + 1 + 10 * (idx & 3) : nullptr;
}
}  // namespace

bool CpmDisk::removeFile(int user, const std::string& name, std::string& error, bool unseen)
{
    if (ambiguousOrders_) { error = ambiguityNote(); return false; }
    // The name as `list()` gives it: format.COM beside FORMAT.COM is another file.
    const auto entries = locate(user, name, unseen, error);
    if (entries.empty()) return false;
    if (!unseen && anyReadOnly(entries, dir_)) { error = readOnlyError(name); return false; }
    if (!unseen) {
        const uint8_t* n = dir_[entries.front()];
        for (int i : passwordEntries(dir_, user, n)) dir_[i][0] = kDeleted;
    }
    for (int idx : entries) {
        dir_[idx][0] = kDeleted;
        if (uint8_t* s = stampsOf(dir_, idx)) s[8] = 0;   // its password mode
    }
    storeDirectory();
    return true;
}

bool CpmDisk::renameFile(int user, const std::string& name, int newUser, const std::string& newName,
                         std::string& error)
{
    if (ambiguousOrders_) { error = ambiguityNote(); return false; }
    if (newUser < 0 || newUser > 15) { error = "user number must be 0-15"; return false; }
    const auto entries = locate(user, name, false, error);
    if (entries.empty()) return false;
    if (anyReadOnly(entries, dir_)) { error = readOnlyError(name); return false; }
    std::string n11;
    if (!toDirName(newName, n11)) { error = "invalid CP/M file name: " + newName; return false; }
    // Whatever the case: two names CP/M could not tell apart are refused.
    for (int i = 0; i < kDirEntries; ++i)
        if (holdsFile(dir_[i]) && dir_[i][0] == newUser && sameName(dir_[i], n11) &&
            std::find(entries.begin(), entries.end(), i) == entries.end()) {
            error = newName + ": already exists in user " + std::to_string(newUser);
            return false;
        }
    // The password follows its file, over any left under the new name.
    auto renamed = entries;
    std::array<uint8_t, 12> wanted{};
    std::copy(n11.begin(), n11.end(), wanted.begin() + 1);
    const auto passwords = passwordEntries(dir_, user, dir_[entries.front()]);
    for (int i : passwordEntries(dir_, newUser, wanted.data()))
        if (std::find(passwords.begin(), passwords.end(), i) == passwords.end()) dir_[i][0] = kDeleted;
    renamed.insert(renamed.end(), passwords.begin(), passwords.end());
    for (int idx : renamed) {
        dir_[idx][0] = uint8_t(newUser | (dir_[idx][0] & 0x10));
        for (int k = 0; k < 11; ++k)   // the high bits are the attributes
            dir_[idx][1 + k] = uint8_t((dir_[idx][1 + k] & 0x80) | uint8_t(n11[size_t(k)]));
    }
    storeDirectory();
    return true;
}

bool CpmDisk::setAttributes(int user, const std::string& name, bool readOnly, bool system,
                            std::string& error)
{
    if (ambiguousOrders_) { error = ambiguityNote(); return false; }
    const auto entries = locate(user, name, false, error);
    if (entries.empty()) return false;
    for (int idx : entries) {
        dir_[idx][9]  = uint8_t((dir_[idx][9]  & 0x7F) | (readOnly ? 0x80 : 0));
        dir_[idx][10] = uint8_t((dir_[idx][10] & 0x7F) | (system ? 0x80 : 0));
    }
    storeDirectory();
    return true;
}

bool CpmDisk::writeFile(int user, const std::string& name,
                        const std::vector<uint8_t>& data, std::string& error)
{
    std::string n11;
    if (image_.empty()) { error = "no open CP/M disk"; return false; }
    if (ambiguousOrders_) { error = ambiguityNote(); return false; }
    if (user < 0 || user > 15) { error = "user number must be 0-15"; return false; }
    if (!toDirName(name, n11)) { error = "invalid CP/M file name: " + name; return false; }
    const auto existing = entriesOf(user, n11);
    if (anyReadOnly(existing, dir_)) { error = readOnlyError(name); return false; }

    // Work on copies so a disk-full or directory-full refusal changes nothing.
    uint8_t dir[kDirSlots][32];
    std::memcpy(dir, dir_, sizeof dir);
    uint8_t systemBit = 0;
    for (int idx : existing) {
        systemBit |= dir[idx][10] & 0x80;
        dir[idx][0] = kDeleted;
    }

    std::vector<bool> used(kMaxReadBlock + 1, false);
    for (int b = 0; b < kDirBlocks; ++b) used[size_t(b)] = true;
    for (const auto& e : dir)
        if (holdsFile(e))
            for (int i = 16; i < 32; ++i) if (e[i]) used[e[i]] = true;

    const size_t records = (data.size() + 127) / 128;
    const size_t blocks  = (records + kRecordsPerBlock - 1) / kRecordsPerBlock;
    const size_t extents = std::max<size_t>(1, (blocks + kBlocksPerExtent - 1) / kBlocksPerExtent);

    std::vector<int> freeList;
    for (int b = kDirBlocks; b < kDataBlocks; ++b) if (!used[size_t(b)]) freeList.push_back(b);
    if (freeList.size() < blocks) {
        error = "disk full: " + name + " needs " + std::to_string(blocks) + " KB, "
              + std::to_string(freeList.size()) + " KB free";
        return false;
    }
    std::vector<int> slots;   // only those CP/M reads
    for (int i = 0; i < kDirEntries; ++i) if (unused(dir[i])) slots.push_back(i);
    if (slots.size() < extents) {
        error = "directory full (" + std::to_string(kDirEntries) + " entries)";
        return false;
    }

    std::vector<uint8_t> padded(blocks * kBlockBytes, 0x1A);
    if (!data.empty()) std::memcpy(padded.data(), data.data(), data.size());
    for (size_t b = 0; b < blocks; ++b)
        writeBlock(freeList[b], padded.data() + b * kBlockBytes);

    for (size_t x = 0; x < extents; ++x) {
        uint8_t* e = dir[slots[x]];
        std::memset(e, 0, 32);
        if (uint8_t* s = stampsOf(dir, slots[x])) std::memset(s, 0, 10);
        e[0] = uint8_t(user);
        std::memcpy(e + 1, n11.data(), 11);
        e[10] |= systemBit;
        e[12] = uint8_t(x & 0x1F);
        e[14] = uint8_t(x >> 5);
        const size_t first = x * kRecordsPerExtent;
        e[15] = uint8_t(std::min<size_t>(kRecordsPerExtent, records - std::min(records, first)));
        for (int j = 0; j < kBlocksPerExtent; ++j) {
            const size_t b = x * kBlocksPerExtent + size_t(j);
            if (b < blocks) e[16 + j] = uint8_t(freeList[b]);
        }
    }
    std::memcpy(dir_, dir, sizeof dir_);
    storeDirectory();
    return true;
}

// ---------------------------------------------------------- text exchange

std::vector<uint8_t> CpmDisk::textToCpm(const std::vector<uint8_t>& host)
{
    std::vector<uint8_t> out;
    out.reserve(host.size() + host.size() / 16 + 1);
    for (size_t i = 0; i < host.size(); ++i) {
        const uint8_t c = host[i];
        if (c == 0x1A) break;
        if (c == '\r') {
            if (i + 1 < host.size() && host[i + 1] == '\n') ++i;   // CRLF
            out.push_back('\r'); out.push_back('\n');
        } else if (c == '\n') {
            out.push_back('\r'); out.push_back('\n');
        } else {
            out.push_back(c);
        }
    }
    out.push_back(0x1A);   // ^Z: where the text ends, since CP/M 2.2 keeps
                           // no byte count. writeFile pads the rest.
    return out;
}

std::vector<uint8_t> CpmDisk::textFromCpm(const std::vector<uint8_t>& cpm)
{
    size_t end = cpm.size();
    for (size_t i = 0; i < cpm.size(); ++i)
        if (cpm[i] == 0x1A) { end = i; break; }
    std::vector<uint8_t> out;
    out.reserve(end);
    for (size_t i = 0; i < end; ++i) {
        if (cpm[i] == '\r') {
            if (i + 1 < end && cpm[i + 1] == '\n') ++i;
            out.push_back('\n');
        } else {
            out.push_back(cpm[i]);
        }
    }
    return out;
}

// ------------------------------------------- what is text, and its name

namespace {

/// The part of `name` after its last '.', upper-cased; empty when none.
std::string extensionOf(const std::string& name)
{
    const size_t dot = name.rfind('.');
    if (dot == std::string::npos) return {};
    std::string e = name.substr(dot + 1);
    for (auto& c : e) c = char(std::toupper(static_cast<unsigned char>(c)));
    return e;
}

} // namespace

bool extensionMeansText(const std::string& name)
{
    static const char* const kTextExts[] = {
        "ASM", "MAC", "LIB",            // sources, macro libraries
        "PRN", "SYM",                   // listings, symbol tables
        "HEX",                          // Intel HEX
        "SUB",                          // SUBMIT command files
        "DOC", "TXT", "ME",             // documents (READ.ME)
        "FOR", "COB", "PAS", "C", "H",  // compiler sources
        "BAK",                          // ED's backup of a text file
    };
    const std::string e = extensionOf(name);
    if (e.empty()) return false;
    for (const char* k : kTextExts)
        if (e == k) return true;
    return false;
}

std::string hostNameForCpm(const std::string& cpmName, bool asText)
{
    if (!asText) return cpmName;
    if (extensionOf(cpmName) == "TXT") return cpmName;   // never doubled
    return cpmName + ".TXT";
}

std::string cpmNameFromHost(const std::string& hostName, bool& isText)
{
    // Only the leaf matters; a caller may hand a path.
    std::string leaf = hostName;
    const size_t slash = leaf.find_last_of("/\\");
    if (slash != std::string::npos) leaf.erase(0, slash + 1);

    if (extensionOf(leaf) != "TXT") {
        isText = extensionMeansText(leaf);
        return leaf;
    }
    isText = true;
    // `PROG.ASM.TXT` → `PROG.ASM`: the marker comes off because what is
    // left has an extension of its own. `README.TXT` keeps it, because
    // stripping it would leave CP/M a name with none.
    const std::string without = leaf.substr(0, leaf.size() - 4);
    return extensionOf(without).empty() ? leaf : without;
}

} // namespace pom2::cpmfs
