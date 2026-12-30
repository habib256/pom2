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

// DOS 3.3 file system — see Dos33DiskFs.h.

#include "Dos33DiskFs.h"
#include "hgrpaint/HgrPageTag.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <set>

namespace pom2::dos33fs {

namespace {

constexpr int kTracks = 35;
constexpr int kSectors = 16;
constexpr int kVtocTrack = 17;
constexpr int kPairsPerList = 122;
constexpr int kEntriesPerSector = 7;
constexpr int kEntryBytes = 35;
constexpr int kFirstEntry = 0x0B;

/// Position in a ProDOS-order track of DOS 3.3 sector d.
constexpr uint8_t kDosToProdos[16] = {
    0, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 15 };

std::string upper(std::string s)
{
    for (auto& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string rtrim(std::string s)
{
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

/// The catalog as DOS reads it. [C] DOS 3.3 System Master 680-0210-A (file
/// offsets $1CD4 and $20EE, that is $ADD4 CATALOG and $B1EE the file manager's
/// search) and DOS 3.2, the same bytes: LDA $B4C6,X / BEQ / BMI on the entry's
/// track byte. $00 ends the whole catalog, sectors after it included; bit 7
/// set is a deleted file ([B] Beneath Apple DOS ch. 4: DELETE writes $FF).
constexpr bool endsCatalog(const uint8_t* e) { return e[0] == 0; }
constexpr bool deletedEntry(const uint8_t* e) { return (e[0] & 0x80) != 0; }

std::string entryName(const uint8_t* e)
{
    std::string n;
    for (int i = 3; i < 33; ++i) n.push_back(char(e[i] & 0x7F));
    while (!n.empty() && n.back() == ' ') n.pop_back();
    return n;
}

FileInfo catalogInfo(const uint8_t* entry)
{
    FileInfo info;
    info.name = entryName(entry);
    info.type = entry[2] & 0x7f;
    info.locked = (entry[2] & 0x80) != 0;
    info.sectors = entry[33] | entry[34] << 8;
    return info;
}

} // namespace

SectorOrder orderForPath(const std::string& path)
{
    const auto dot = path.find_last_of('.');
    const std::string ext = dot == std::string::npos ? "" : upper(path.substr(dot + 1));
    return ext == "PO" ? SectorOrder::Prodos : SectorOrder::Dos;
}

char typeLetter(uint8_t t)
{
    switch (t & 0x7F) {
        case 0x00: return 'T';
        case 0x01: return 'I';
        case 0x02: return 'A';
        case 0x04: return 'B';
        case 0x08: return 'S';
        case 0x10: return 'R';
        // [C] DOS 3.3 System Master, CATALOG type table at file offset $22A7.
        case 0x20: return 'A';
        case 0x40: return 'B';
        default:   return '?';
    }
}

uint8_t* Dos33Disk::sector(int track, int sec)
{
    const int pos = order_ == SectorOrder::Dos ? sec : kDosToProdos[sec];
    return image_.data() + (std::size_t(track) * sectors_ + std::size_t(pos)) * 256;
}

const uint8_t* Dos33Disk::sector(int track, int sec) const
{
    return const_cast<Dos33Disk*>(this)->sector(track, sec);
}

bool Dos33Disk::openLegacy(std::vector<uint8_t> image)
{
    int tracks = 35, sectors = 13;
    if (image.size() == 50 * 32 * 256) { tracks = 50; sectors = 32; }
    if (image.size() != size_t(tracks * sectors * 256)) return false;
    const auto* v = image.data() + kVtocTrack * sectors * 256;
    if (v[1] != kVtocTrack || !v[2] || v[2] >= sectors || v[0x27] != kPairsPerList ||
        v[0x34] != tracks || v[0x35] != sectors || v[0x36] != 0 || v[0x37] != 1) return false;
    tracks_ = tracks;
    sectors_ = sectors;
    order_ = SectorOrder::Dos;
    orderOverridden_ = false;
    image_ = std::move(image);
    return true;
}

bool Dos33Disk::open(std::vector<uint8_t> image, SectorOrder order, std::string& error)
{
    if (image.size() != kImageBytes) {
        error = "not a 140 KB 5.25\" image";
        return false;
    }
    tracks_ = kTracks;
    sectors_ = kSectors;
    image_ = std::move(image);
    order_ = order;
    orderOverridden_ = false;
    const uint8_t* v = sector(kVtocTrack, 0);
    // [B] Beneath Apple DOS, ch. 4, VTOC layout. The DOS 3.3 System Master
    // stores 23 10 00 01 here: 35 tracks, 16 sectors, 256 bytes per sector.
    if (v[0x34] != kTracks || v[0x35] != kSectors || v[0x36] != 0x00 || v[0x37] != 0x01
        || v[0x01] >= kTracks || v[0x02] >= kSectors || v[0x27] != kPairsPerList) {
        error = "no DOS 3.3 VTOC on track 17";
        return false;
    }
    settleOrder();
    return true;
}

// Disks in circulation declare 32, 36 or 40 tracks, swap the two bytes of the
// sector size ($00 $01 → $01 $00), or carry a DOS 3.2 VTOC (13 sectors) on a
// disk converted to 16. [F] Which tools wrote them is not known; their
// catalogs and files read, which is all this asks: a chain that starts on
// track 17 and has no broken link, and one file that reads.
bool Dos33Disk::openUnusual(std::vector<uint8_t> image, SectorOrder order)
{
    if (image.size() != kImageBytes) return false;
    Dos33Disk disk;
    disk.image_ = std::move(image);
    disk.order_ = order;
    const uint8_t* v = disk.sector(kVtocTrack, 0);
    if (v[0x01] != kVtocTrack || !v[0x02] || v[0x02] >= kSectors || v[0x03] > 4) return false;
    disk.settleOrder();
    std::string error;
    const auto files = disk.list(&error);
    if (!error.empty()) return false;
    bool reads = false;
    for (const auto& f : files) {
        std::vector<uint8_t> raw;
        reads = reads || (disk.readFile(f.name, raw, error) && !raw.empty());
    }
    if (!reads) return false;
    *this = std::move(disk);
    return true;
}

void Dos33Disk::settleOrder()
{
    // The extension is only a hint: DOS 3.3 masters named `.po` exist, and
    // the VTOC cannot tell the orders apart (track 17 sector 0; sectors 0
    // and 15 are fixed points of the skew), so it passes either way and the
    // wrong order then WRITES to the wrong sectors. The catalog chain can
    // tell: INIT links each catalog sector to the one below it on the same
    // track ([B] Beneath Apple DOS ch. 4), so the second link of the chain
    // read in the right order steps down by one, and in the wrong order
    // lands on another sector (for INIT's 17/15 → 17/14 → 17/13, the wrong
    // order reads DOS sector 1, which ends the chain). The same rule as
    // DiskImage's sniff (DiskImage.cpp, "a DOS 3.3 disk under the wrong
    // extension"). A chain that says nothing (one sector, or not
    // descending in either order) keeps the extension's order.
    const auto descends = [&](SectorOrder o) {
        const SectorOrder saved = order_;
        order_ = o;
        const uint8_t* v = sector(kVtocTrack, 0);
        const uint8_t* c0 = sector(v[0x01], v[0x02]);
        const int t1 = c0[0x01], s1 = c0[0x02];
        bool ok = false;
        if (t1 > 0 && t1 < kTracks && s1 > 0 && s1 < kSectors) {
            const uint8_t* c1 = sector(t1, s1);
            ok = c1[0x01] == t1 && c1[0x02] + 1 == s1;
        }
        order_ = saved;
        return ok;
    };
    const SectorOrder order = order_;
    const SectorOrder other = order == SectorOrder::Dos ? SectorOrder::Prodos : SectorOrder::Dos;
    if (!descends(order) && descends(other)) {
        order_ = other;
        orderOverridden_ = true;
    }
}

int Dos33Disk::volume() const { return sector(kVtocTrack, 0)[0x06]; }

bool Dos33Disk::isFree(int track, int sec) const
{
    const uint8_t* v = sector(kVtocTrack, 0);
    const int bit = sec + 32 - sectors_;
    return (v[0x38 + track * 4 + 3 - bit/8] >> (bit & 7)) & 1;
}

void Dos33Disk::setFree(int track, int sec, bool free)
{
    uint8_t& byte = sector(kVtocTrack, 0)[0x38 + track * 4 + (sec >= 8 ? 0 : 1)];
    const uint8_t bit = uint8_t(1u << (sec & 7));
    byte = free ? uint8_t(byte | bit) : uint8_t(byte & ~bit);
}

int Dos33Disk::freeSectors() const
{
    int n = 0;
    for (int t = 0; t < tracks_; ++t)
        for (int s = 0; s < sectors_; ++s) n += isFree(t, s);
    return n;
}

std::vector<FileInfo> Dos33Disk::list() const
{
    return list(nullptr);
}

std::vector<FileInfo> Dos33Disk::list(std::string* error) const
{
    if (error) error->clear();
    std::vector<FileInfo> out;
    const uint8_t* v = sector(kVtocTrack, 0);
    int t = v[0x01], s = v[0x02];
    std::set<int> seen;
    while (t && t < tracks_ && s < sectors_ && seen.insert(t * sectors_ + s).second) {
        const uint8_t* c = sector(t, s);
        for (int i = 0; i < kEntriesPerSector; ++i) {
            const uint8_t* e = c + kFirstEntry + i * kEntryBytes;
            if (endsCatalog(e)) return out;
            if (deletedEntry(e)) continue;
            out.push_back(catalogInfo(e));
        }
        t = c[0x01]; s = c[0x02];
    }
    if (t && error) {
        *error = "Broken or cyclic DOS 3.3 catalog link at track " + std::to_string(t) +
                 ", sector " + std::to_string(s);
        out.clear();
    }
    return out;
}

bool Dos33Disk::findEntry(const std::string& name, Entry& at) const
{
    // The catalog's names are compared right-trimmed (entryName), so the
    // asked-for one is too: "FOO " must find FOO, not miss it and let
    // writeFile create a second FOO that DOS never sees.
    // The exact name first; else one that differs by case only, and then only
    // when the disk has a single such spelling: GAME and Game are two files
    // for DOS, and taking the first deleted, replaced or extracted the other.
    const std::string exact = rtrim(name), want = upper(exact);
    const uint8_t* v = sector(kVtocTrack, 0);
    int t = v[0x01], s = v[0x02];
    std::set<int> seen;
    std::string folded;
    bool found = false, ambiguous = false;
    while (t && t < tracks_ && s < sectors_ && seen.insert(t * sectors_ + s).second) {
        const uint8_t* c = sector(t, s);
        for (int i = 0; i < kEntriesPerSector; ++i) {
            const uint8_t* e = c + kFirstEntry + i * kEntryBytes;
            if (endsCatalog(e)) return found && !ambiguous;
            if (deletedEntry(e)) continue;
            const std::string listed = entryName(e);
            const Entry here{ t, s, kFirstEntry + i * kEntryBytes };
            if (listed == exact) { at = here; return true; }
            if (upper(listed) != want) continue;
            if (!found) { found = true; folded = listed; at = here; }
            else if (listed != folded) ambiguous = true;
        }
        t = c[0x01]; s = c[0x02];
    }
    return found && !ambiguous;
}

bool Dos33Disk::fileChain(const uint8_t* e, std::vector<std::pair<int, int>>& lists,
                          std::vector<std::pair<int, int>>& data) const
{
    if (chain(e[0], e[1], lists, data)) return true;
    // Leftover bytes after the last pair of a program or a binary: its header
    // gives its length, and the pairs before the first bad one cover it (a
    // Beagle Bros disk in circulation; DOS itself stops at the length).
    const std::size_t good = std::size_t(std::find(data.begin(), data.end(),
                                                   std::pair<int, int>{0, 0}) - data.begin());
    const int type = e[2] & 0x7F;
    if (!good || (type != 0x01 && type != 0x02 && type != 0x04)) return false;
    const uint8_t* head = sector(data[0].first, data[0].second);
    const std::size_t bytes = type == 0x04 ? 4u + (head[2] | head[3] << 8)
                                           : 2u + (head[0] | head[1] << 8);
    const std::size_t needed = (bytes + 255) / 256;
    if (needed > good) return false;
    data.resize(good);
    return true;
}

bool Dos33Disk::chain(int t, int s, std::vector<std::pair<int, int>>& lists,
                      std::vector<std::pair<int, int>>& data) const
{
    std::vector<uint8_t> used(tracks_ * sectors_);
    const auto claim = [&](int track, int sector) {
        if (track >= tracks_ || sector >= sectors_) return false;
        auto& allocated = used[track * sectors_ + sector];
        if (allocated) return false;
        allocated = true;
        return true;
    };
    // File sectors must not alias the VTOC or the catalog, even on a volume
    // whose catalog does not use INIT's usual track-17 layout.
    claim(kVtocTrack, 0);
    const auto* vtoc = sector(kVtocTrack, 0);
    int catalogTrack = vtoc[1], catalogSector = vtoc[2];
    while (catalogTrack && claim(catalogTrack, catalogSector)) {
        const auto* entry = sector(catalogTrack, catalogSector);
        catalogTrack = entry[1];
        catalogSector = entry[2];
    }
    // DOS looks at the TRACK byte alone, here and in a pair: [C] DOS 3.3 $AF72, $B0FF;
    // [B] Beneath Apple DOS ch. 4, "or zero if no more T/S List sectors".
    while (t) {
        if (!claim(t, s)) return false;
        lists.push_back({ t, s });
        const uint8_t* l = sector(t, s);
        const std::size_t base = std::size_t(l[0x05] | l[0x06] << 8);
        for (int i = 0; i < kPairsPerList; ++i) {
            const int dt = l[0x0C + 2 * i], ds = l[0x0D + 2 * i];
            if (dt == 0) continue;
            if (!claim(dt, ds)) return false;
            const auto index = base + std::size_t(i);
            if (data.size() <= index) data.resize(index + 1, {0, 0});
            if (data[index] != std::pair<int, int>{0, 0}) return false;
            data[index] = {dt, ds};
        }
        t = l[0x01]; s = l[0x02];
    }
    return true;
}

bool Dos33Disk::readFile(const std::string& name, std::vector<uint8_t>& raw,
                         std::string& error, FileInfo* info) const
{
    Entry at;
    if (!findEntry(name, at)) { error = name + ": not found"; return false; }
    const uint8_t* e = sector(at.track, at.sec) + at.offset;
    std::vector<std::pair<int, int>> lists, data;
    if (!fileChain(e, lists, data)) { error = name + ": damaged T/S list"; return false; }
    raw.clear();
    raw.reserve(data.size() * 256);
    for (const auto& [t, s] : data) {
        if (t == 0 && s == 0) { raw.insert(raw.end(), 256, 0); continue; }
        const uint8_t* d = sector(t, s);
        raw.insert(raw.end(), d, d + 256);
    }
    if (info) *info = catalogInfo(e);
    return true;
}

std::vector<uint8_t> Dos33Disk::payload(uint8_t type, const std::vector<uint8_t>& raw,
                                        uint16_t* loadAddress)
{
    auto word = [&](std::size_t o) {
        return o + 1 < raw.size() ? std::size_t(raw[o] | raw[o + 1] << 8) : std::size_t(0);
    };
    switch (type & 0x7F) {
        case 0x00: {
            // A sequential file ends at its first $00. A RANDOM-ACCESS one
            // is fixed-length records whose unused bytes are $00 (and whose
            // never-written sectors are 0/0 holes), so text follows that
            // first $00 ([B] Beneath Apple DOS ch. 4/6). Cutting there kept
            // record 0 only; keep up to the last non-zero byte instead —
            // DOS stores no record length, so the zeros are the layout.
            const auto z = std::find(raw.begin(), raw.end(), uint8_t(0));
            const auto last = std::find_if(raw.rbegin(), raw.rend(),
                                           [](uint8_t b) { return b != 0; }).base();
            return { raw.begin(), last > z ? last : z };
        }
        case 0x01: case 0x02: {
            // `begin() + 2` is only defined for 2 <= size(): a T/S list whose
            // 122 pairs are all (0,0) leaves `raw` EMPTY, and the resulting
            // iterator is UB — harmless in a release build, an abort under
            // _LIBCPP_HARDENING_MODE / _GLIBCXX_ASSERTIONS / UBSan, which is
            // what the nightly sanitizer job runs. `n` was already 0 here.
            if (raw.size() < 2) return {};
            const std::size_t n = std::min(word(0), raw.size() - 2);
            return { raw.begin() + 2, raw.begin() + 2 + std::ptrdiff_t(n) };
        }
        case 0x04: {
            // Some DOS disks store a tagged HGR page as a B file without
            // the four-byte DOS header. The first bytes are pixels.
            if (hgrpaint::isTaggedHgrPage(raw)) {
                if (loadAddress) *loadAddress = 0;
                return raw;
            }
            if (loadAddress) *loadAddress = uint16_t(word(0));
            if (raw.size() < 4) return {};
            const std::size_t n = std::min(word(2), raw.size() - 4);
            return { raw.begin() + 4, raw.begin() + 4 + std::ptrdiff_t(n) };
        }
        default:
            return raw;
    }
}

std::vector<uint8_t> Dos33Disk::textToDos(const std::vector<uint8_t>& host)
{
    std::vector<uint8_t> out;
    for (std::size_t i = 0; i < host.size(); ++i) {
        uint8_t c = host[i];
        if (c == '\r') {
            if (i + 1 < host.size() && host[i + 1] == '\n') continue;
            c = '\n';
        }
        // $00 stays $00: it is no character DOS can print, and it is the
        // padding between a random-access file's records (`payload`).
        out.push_back(c == '\n' ? 0x8D : c == 0 ? uint8_t(0) : uint8_t(c | 0x80));
    }
    return out;
}

std::vector<uint8_t> Dos33Disk::textFromDos(const std::vector<uint8_t>& dos)
{
    std::vector<uint8_t> out;
    for (uint8_t b : dos) {
        const uint8_t c = b & 0x7F;
        out.push_back(c == 0x0D ? uint8_t('\n') : c);
    }
    return out;
}

bool Dos33Disk::editEntry(const std::string& name, const std::string& newName, bool locked, std::string& error)
{
    Entry at, other;
    if (sectors_ != kSectors || !findEntry(name, at)) { error = "No writable DOS entry"; return false; }
    auto* e = sector(at.track, at.sec) + at.offset;
    const auto up = rtrim(upper(newName));
    if (up != upper(name)) {
        if (e[2] & 0x80) { error = "Unlock before renaming"; return false; }
        if (up.empty() || up.size() > 30 || up.front() < 'A' || up.front() > 'Z' ||
            std::any_of(up.begin(), up.end(), [](unsigned char ch){ return ch < 32 || ch >= 127 || ch == ','; }) ||
            findEntry(up, other)) { error = "Invalid or duplicate DOS name"; return false; }
        for (size_t i = 0; i < 30; ++i) e[3+i] = i < up.size() ? uint8_t(up[i] | 128) : 0xa0;
    }
    e[2] = uint8_t((e[2]&127) | (locked ? 128 : 0));
    return true;
}

bool Dos33Disk::removeFile(const std::string& name, std::string& error)
{
    if (sectors_ != kSectors) { error = "Read-only DOS volume"; return false; }
    Entry at;
    if (!findEntry(name, at)) { error = name + ": not found"; return false; }
    uint8_t* e = sector(at.track, at.sec) + at.offset;
    if (e[2] & 0x80) { error = name + ": locked"; return false; }
    std::vector<std::pair<int, int>> lists, data;
    if (!fileChain(e, lists, data)) { error = name + ": damaged T/S list"; return false; }
    for (const auto& [t, s] : lists) setFree(t, s, true);
    for (const auto& [t, s] : data) if (t || s) setFree(t, s, true);
    // DOS's DELETE: the T/S list track moves to the name's last byte.
    e[32] = e[0];
    e[0] = 0xFF;
    return true;
}

bool Dos33Disk::writeFile(const std::string& name, FileType type,
                          const std::vector<uint8_t>& data, uint16_t loadAddress,
                          std::string& error)
{
    if (sectors_ != kSectors) { error = "Read-only DOS volume"; return false; }
    // Space-padded on disk: a trailing blank is padding, not the name.
    const std::string up = rtrim(upper(name));
    // Printable ASCII only. The catalog keeps 7 bits per character (high bit
    // set) and findEntry compares on those 7 bits, so a UTF-8 "CAFé" was
    // stored as "CAFC)": a second put of the same name added a SECOND entry
    // DOS never reaches, and get/rm by the typed name said "not found" (bug
    // hunt 2026-11-17).
    const bool printable = std::all_of(up.begin(), up.end(), [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return u >= 0x20 && u < 0x7F;
    });
    if (up.empty() || up.size() > 30 || !std::isalpha(static_cast<unsigned char>(up[0]))
        || up.find(',') != std::string::npos || !printable) {
        error = name + ": a DOS 3.3 name is 1-30 printable ASCII characters, "
                       "starting with a letter, no comma";
        return false;
    }
    // The bytes the file will hold.
    std::vector<uint8_t> raw;
    switch (type) {
        case FileType::Text:
            raw = data;
            raw.push_back(0);
            break;
        case FileType::Integer: case FileType::Applesoft:
            raw = { uint8_t(data.size()), uint8_t(data.size() >> 8) };
            raw.insert(raw.end(), data.begin(), data.end());
            break;
        case FileType::Binary:
            raw = { uint8_t(loadAddress), uint8_t(loadAddress >> 8),
                    uint8_t(data.size()), uint8_t(data.size() >> 8) };
            raw.insert(raw.end(), data.begin(), data.end());
            break;
        default:
            raw = data;
            break;
    }
    if (data.size() > 0xFFFF && type != FileType::Text) { error = name + ": too large"; return false; }

    const std::vector<uint8_t> backup = image_;   // all-or-nothing
    auto fail = [&](const std::string& why) { image_ = backup; error = why; return false; };

    Entry at;
    if (findEntry(up, at)) {
        if (sector(at.track, at.sec)[at.offset + 2] & 0x80) return fail(name + ": locked");
        if (!removeFile(up, error)) return fail(error);
    }

    const std::size_t dataSectors = std::max<std::size_t>(1, (raw.size() + 255) / 256);
    const std::size_t listSectors = (dataSectors + kPairsPerList - 1) / kPairsPerList;
    // What the catalog says is in use, whatever the bitmap says. DOS's own
    // allocator trusts the bitmap; this tool promises not to damage a file,
    // and a VTOC out of step with the catalog (a program that wrote without
    // updating it, or an rm of one of two cross-linked files) handed a
    // catalogued file's sectors to the new one (bug hunt 2026-12-09).
    std::array<bool, kTracks * kSectors> taken{};
    taken[kVtocTrack * kSectors] = true;
    // [C] DOS 3.3, run on such a disk: CATALOG stops at the first entry whose
    // track byte is 0. What follows is not a file for it:
    // a whole entry there still keeps its sectors, a damaged one is no reason
    // to refuse the disk.
    int endMarks = 0;
    uint8_t* damagedPastEnd = nullptr;   // the first before a second end mark
    {
        const uint8_t* v = sector(kVtocTrack, 0);
        int t = v[0x01], s = v[0x02];
        std::set<int> seen;
        while (t && t < kTracks && s < kSectors && seen.insert(t * 16 + s).second) {
            taken[std::size_t(t * kSectors + s)] = true;
            const uint8_t* c = sector(t, s);
            for (int i = 0; i < kEntriesPerSector; ++i) {
                const uint8_t* e = c + kFirstEntry + i * kEntryBytes;
                if (e[0] == 0) ++endMarks;
                if (endsCatalog(e) || deletedEntry(e)) continue;
                std::vector<std::pair<int, int>> fileLists, fileData;
                const bool whole = fileChain(e, fileLists, fileData);
                // A title line of the catalog points at the catalog itself or
                // outside the disk: it claims no sector.
                if (!whole && fileLists.empty()) continue;
                if (!whole && endMarks) {
                    if (endMarks == 1 && !damagedPastEnd)
                        damagedPastEnd = sector(t, s) + (e - c);
                    continue;
                }
                if (!whole)
                    return fail(entryName(e) + ": damaged T/S list; the free space "
                                "on this disk cannot be trusted");
                for (const auto& [lt, ls] : fileLists) taken[std::size_t(lt * kSectors + ls)] = true;
                for (const auto& [dt, ds] : fileData)
                    if (dt || ds) taken[std::size_t(dt * kSectors + ds)] = true;
            }
            t = c[0x01]; s = c[0x02];
        }
    }
    const auto available = [&](int t, int s) {
        return isFree(t, s) && !taken[std::size_t(t * kSectors + s)];
    };
    // DOS allocates outward from the catalog track: 18 up, then 16 down.
    std::vector<std::pair<int, int>> free;
    for (int t = 18; t < kTracks; ++t)
        for (int s = kSectors - 1; s >= 0; --s) if (available(t, s)) free.push_back({ t, s });
    for (int t = 16; t >= 1; --t)
        for (int s = kSectors - 1; s >= 0; --s) if (available(t, s)) free.push_back({ t, s });
    if (free.size() < dataSectors + listSectors) return fail("disk full");

    // A free catalog slot.
    Entry slot{ -1, -1, -1 };
    {
        const uint8_t* v = sector(kVtocTrack, 0);
        int t = v[0x01], s = v[0x02];
        std::set<int> seen;
        while (t && t < kTracks && s < kSectors && seen.insert(t * 16 + s).second && slot.track < 0) {
            const uint8_t* c = sector(t, s);
            for (int i = 0; i < kEntriesPerSector && slot.track < 0; ++i) {
                const uint8_t* e = c + kFirstEntry + i * kEntryBytes;
                if (endsCatalog(e) || deletedEntry(e)) slot = { t, s, kFirstEntry + i * kEntryBytes };
            }
            t = c[0x01]; s = c[0x02];
        }
    }
    if (slot.track < 0) return fail("catalog full");
    // Filling the end mark makes DOS read on (it writes no new one, [C] $B212-
    // $B222), so a file behind it is listed again, as under DOS. End the
    // catalog again only before a damaged entry it would meet.
    if (sector(slot.track, slot.sec)[slot.offset] == 0 && damagedPastEnd) *damagedPastEnd = 0;

    std::size_t next = 0;
    std::vector<std::pair<int, int>> lists(free.begin(), free.begin() + std::ptrdiff_t(listSectors));
    next = listSectors;
    for (const auto& [t, s] : lists) {
        setFree(t, s, false);
        std::fill_n(sector(t, s), 256, 0);
    }
    for (std::size_t i = 0; i < dataSectors; ++i) {
        const auto [t, s] = free[next++];
        setFree(t, s, false);
        uint8_t* d = sector(t, s);
        std::fill_n(d, 256, 0);
        const std::size_t off = i * 256;
        if (off < raw.size())
            std::copy_n(raw.begin() + std::ptrdiff_t(off), std::min<std::size_t>(256, raw.size() - off), d);
        uint8_t* l = sector(lists[i / kPairsPerList].first, lists[i / kPairsPerList].second);
        l[0x0C + 2 * (i % kPairsPerList)] = uint8_t(t);
        l[0x0D + 2 * (i % kPairsPerList)] = uint8_t(s);
    }
    for (std::size_t k = 0; k < lists.size(); ++k) {
        uint8_t* l = sector(lists[k].first, lists[k].second);
        const std::size_t base = k * kPairsPerList;
        l[0x05] = uint8_t(base); l[0x06] = uint8_t(base >> 8);
        if (k + 1 < lists.size()) { l[0x01] = uint8_t(lists[k + 1].first); l[0x02] = uint8_t(lists[k + 1].second); }
    }

    uint8_t* e = sector(slot.track, slot.sec) + slot.offset;
    std::fill_n(e, kEntryBytes, 0);
    e[0] = uint8_t(lists[0].first);
    e[1] = uint8_t(lists[0].second);
    e[2] = uint8_t(type);
    for (int i = 0; i < 30; ++i)
        e[3 + i] = uint8_t((i < int(up.size()) ? up[std::size_t(i)] : ' ') | 0x80);
    const std::size_t count = dataSectors + listSectors;
    e[33] = uint8_t(count); e[34] = uint8_t(count >> 8);
    return true;
}

} // namespace pom2::dos33fs
