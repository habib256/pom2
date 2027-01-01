// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "LegacyCatalog.h"
#include "CpmDiskFs.h"
#include <algorithm>
#include <array>
#include <numeric>

namespace pom2 {
namespace {
uint16_t word(const uint8_t* p) { return p[0] | uint16_t(p[1]) << 8; }

bool validChar(unsigned char ch) { return ch >= 32 && ch < 127 && ch != '/'; }
bool validName(const std::string& name)
{
    return !name.empty() && std::all_of(name.begin(), name.end(), validChar);
}
// A name is shown, not judged: a control character, $7F or a '/' becomes '?'
// (BlockVolumeMap.cpp's nameOf does the same) instead of refusing the disk.
// An empty one stays empty: DiskCatalog lists it as "(blank)".
std::string shownName(std::string name)
{
    for (char& ch : name) if (!validChar(static_cast<unsigned char>(ch))) ch = '?';
    return name;
}
std::string rdosName(const uint8_t* p)
{
    std::string name;
    for (unsigned i = 0; i < 24; ++i) name += char(p[i] & 127);
    while (!name.empty() && name.back() == ' ') name.pop_back();
    return name;
}
}

// [E] Wilderness' catalog layout, read off the owner's disk images, no
// document: five 32-byte entries at +$60 of the first four logical sectors,
// $C1 Applesoft / $C2 binary, count, track, sector, 27-byte name. Logical
// sectors count down from DOS sector 15 of each track, and the game and the
// demo number tracks oppositely (both are tried). Settled by: a disassembly
// of Wilderness' loader (grade C).
bool LegacyCatalog::smallDos(const std::vector<uint8_t>& image)
{
    if (image.size()!=143360) return false;
    for (bool reverse : {false,true}) {
        LegacyCatalog result;
        result.format="SmallDOS";
        result.volume="Wilderness";
        result.data.resize(image.size());
        for (unsigned n=0;n<560;++n) {
            const unsigned track=reverse ? 34-n/16 : n/16;
            const auto offset=(track*16+15-n%16)*256;
            std::copy_n(image.begin()+offset,256,result.data.begin()+n*256);
        }
        if (word(result.data.data())!=6 || word(result.data.data()+2)) continue;
        for (unsigned i=0;i<20;++i) {
            const auto* e=result.data.data()+256*(i/5)+96+32*(i%5);
            if (e[0]!=0xc1 && e[0]!=0xc2) continue;
            const unsigned start=e[2]*16+e[3];
            if (e[4] || !e[1] || e[3]>=16 || start+e[1]>560) return false;
            std::string name;
            for (int j=5;j<32;++j) name+=char(e[j]&127);
            while (!name.empty() && name.back()==' ') name.pop_back();
            if (!validName(name)) return false;
            const bool basic=e[0]==0xc1;
            result.entries.push_back({name,start*256,256u*e[1],uint8_t(basic?0xfc:6),uint16_t(basic?0x801:0)});
        }
        if (result.entries.empty()) continue;
        *this=std::move(result);
        return true;
    }
    return false;
}

namespace {
constexpr unsigned kPascalFiles = 77;
std::string upperName(std::string n)
{
    for (char& c : n) if (c >= 'a' && c <= 'z') c -= 32;
    return n;
}
void putWord(uint8_t* b, size_t n) { b[0] = uint8_t(n); b[1] = uint8_t(n >> 8); }
uint8_t* pascalEntry(std::vector<uint8_t>& blocks, size_t i) { return blocks.data() + 1024 + 26*(i+1); }

// The entry `name` designates, as a read finds it. -1 with `error` when the
// directory cannot be edited, or when no entry or more than one has the name.
int pascalIndex(const LegacyCatalog& disk, const std::string& name, std::string& error)
{
    if (disk.format != "Pascal") { error = "Not a Pascal volume"; return -1; }
    int found = -1;
    for (size_t i = 0; i < disk.entries.size(); ++i) {
        // A damaged entry hides where the files really end: write nothing.
        if (!disk.entries[i].readable) { error = "The Pascal directory has a damaged entry"; return -1; }
        if (disk.entries[i].name != name) continue;
        if (found >= 0) { error = "Two Pascal files are named " + name; return -1; }
        found = int(i);
    }
    if (found < 0) error = name + ": no such Pascal file";
    return found;
}
void dropPascalEntry(std::vector<uint8_t>& blocks, size_t index, size_t count)
{
    std::copy(pascalEntry(blocks, index+1), pascalEntry(blocks, count), pascalEntry(blocks, index));
    std::fill_n(pascalEntry(blocks, count-1), 26, uint8_t(0));
    putWord(blocks.data() + 1024 + 16, count-1);
}
// The volume's own end (EOV) may lie past the image (Wizardry IV says 2048 on
// a 280-block disk): the image is the bound too.
size_t pascalLimit(const std::vector<uint8_t>& blocks)
{
    return std::min<size_t>(word(blocks.data() + 1024 + 14), blocks.size()/512);
}
}

bool LegacyCatalog::pascalName(std::string& name)
{
    name = upperName(std::move(name));
    return validName(name) && name.size() <= 15 && name.find_first_of(" :$,=?[]#") == std::string::npos;
}

// [C] The disk "APPLE1:" of a Pascal 1.1 set holds PR#1 and UNIT#1.
bool LegacyCatalog::pascalNameKept(const std::string& name)
{
    return validName(name) && name.size() <= 15 && name.find_first_of(":?") == std::string::npos;
}

LegacyCatalog::PascalRoom LegacyCatalog::pascalRoom() const
{
    PascalRoom room;
    if (format != "Pascal") return room;
    size_t from = 6;
    const auto gap = [&](size_t to) {
        if (to <= from) return;
        room.blocks += unsigned(to-from);
        room.largest = std::max(room.largest, unsigned(to-from));
    };
    for (const auto& e : entries) if (e.readable) {
        gap(e.offset/512);
        from = (e.offset + e.length + 511)/512;
    }
    gap(pascalLimit(data));
    room.entries = kPascalFiles - unsigned(std::min<size_t>(kPascalFiles, entries.size()));
    return room;
}

// [B] Apple II Pascal 1.3 manual p. IV-15 (page image): the 26-byte entry,
// dlastbyte 1..512, so a file holds at least one byte.
// [C] UCSD Pascal II.0 source (jdykstra/ucsd-psystem-os @ f0a8e66f), system.b.text
// ENTERTEMP: entries in block order; system.a.text FETCHDIR: an entry with no bytes used
// is removed, and the directory rewritten, when a volume new to its unit is read.
// [D] CiderPress II 3134148d DiskArc/FS/Pascal-notes.md: the same for Apple's, at boot.
bool LegacyCatalog::writePascal(std::string name, uint8_t kind, const std::vector<uint8_t>& bytes,
                                bool replace, uint16_t date, std::string& error)
{
    if (format != "Pascal" || data.size() < 3072) { error = "Not a Pascal volume"; return false; }
    if (auto typed = name; pascalName(typed)) name = std::move(typed);
    else if (!pascalNameKept(name)) { error = "Invalid Pascal name (1-15 characters): " + name; return false; }
    if (bytes.empty()) { error = "Pascal cannot store an empty file"; return false; }
    int old = -1;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (!entries[i].readable) { error = "The Pascal directory has a damaged entry"; return false; }
        if (upperName(entries[i].name) != upperName(name)) continue;
        if (!replace) { error = "Pascal file already exists"; return false; }
        if (old >= 0) { error = "Two Pascal files are named " + name; return false; }
        old = int(i);
    }
    auto copy = data;
    size_t files = entries.size();
    if (old >= 0) dropPascalEntry(copy, size_t(old), files--);
    if (files >= kPascalFiles) { error = "The Pascal directory is full (77 files)"; return false; }

    const size_t count = (bytes.size()+511)/512, limit = pascalLimit(copy);
    size_t slot = 0, start = 6;
    for (; slot < files; ++slot) {
        const auto* e = pascalEntry(copy, slot);
        if (start + count <= word(e)) break;
        start = word(e+2);
    }
    if (start + count > limit) { error = "Not enough contiguous Pascal space for " + name; return false; }
    auto* entry = pascalEntry(copy, slot);
    std::copy_backward(entry, pascalEntry(copy, files), pascalEntry(copy, files+1));
    std::fill_n(entry, 26, uint8_t(0));
    putWord(copy.data() + 1024 + 16, files+1);
    putWord(entry, start);
    putWord(entry+2, start+count);
    entry[4] = kind;
    entry[6] = uint8_t(name.size());
    std::copy(name.begin(), name.end(), entry+7);
    putWord(entry+22, bytes.size() - 512*(count-1));
    putWord(entry+24, date);
    std::fill_n(copy.begin() + start*512, count*512, uint8_t(0));
    std::copy(bytes.begin(), bytes.end(), copy.begin() + start*512);

    LegacyCatalog checked;
    if (!checked.pascalVolume(copy) || checked.entries.size() != files+1 ||
        !std::all_of(checked.entries.begin(), checked.entries.end(), [](const Entry& e) { return e.readable; }) ||
        checked.entries[slot].name != name || checked.entries[slot].length != bytes.size()) {
        error = "Pascal verification failed";
        return false;
    }
    *this = std::move(checked);
    return true;
}

bool LegacyCatalog::removePascal(const std::string& name, std::string& error)
{
    const int index = pascalIndex(*this, name, error);
    if (index < 0) return false;
    auto copy = data;
    dropPascalEntry(copy, size_t(index), entries.size());
    LegacyCatalog checked;
    if (!checked.pascalVolume(copy) || checked.entries.size() + 1 != entries.size()) {
        error = "Pascal verification failed";
        return false;
    }
    *this = std::move(checked);
    return true;
}

bool LegacyCatalog::renamePascal(const std::string& name, std::string newName, std::string& error)
{
    const int index = pascalIndex(*this, name, error);
    if (index < 0) return false;
    if (!pascalName(newName)) { error = "Invalid Pascal name (1-15 characters): " + newName; return false; }
    for (size_t i = 0; i < entries.size(); ++i)
        if (int(i) != index && upperName(entries[i].name) == newName) {
            error = "Pascal file already exists";
            return false;
        }
    auto copy = data;
    auto* entry = pascalEntry(copy, size_t(index));
    std::fill_n(entry+6, 16, uint8_t(0));
    entry[6] = uint8_t(newName.size());
    std::copy(newName.begin(), newName.end(), entry+7);
    LegacyCatalog checked;
    if (!checked.pascalVolume(copy) || checked.entries[size_t(index)].name != newName) {
        error = "Pascal verification failed";
        return false;
    }
    *this = std::move(checked);
    return true;
}

bool LegacyCatalog::krunchPascal(std::string& error)
{
    if (format != "Pascal" || data.size() < 3072) { error = "Not a Pascal volume"; return false; }
    auto copy = data;
    size_t to = 6, end = 6;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (!entries[i].readable) { error = "The Pascal directory has a damaged entry"; return false; }
        auto* e = pascalEntry(copy, i);
        const size_t first = word(e), next = word(e+2);
        // Down only, in the order of the disk: no file is written over.
        if (first < end || next <= first || next > data.size()/512) {
            error = "The files of this Pascal disk overlap or are out of order";
            return false;
        }
        // A .BAD file marks damaged blocks and stays on them. [B] Apple II Pascal
        // 1.3 manual p. II-69 (page image): they "will not be shifted during a
        // Krunch operation". [C] UCSD Pascal II.0 source (jdykstra/ucsd-psystem-os
        // @ f0a8e66f), filer.e.text: Krunch skips kind 1, XDSKFILE.
        if ((e[4] & 0x0F) == 1) { to = end = next; continue; }
        std::copy(data.begin() + first*512, data.begin() + next*512, copy.begin() + to*512);
        putWord(e, to);
        to += next - first;
        putWord(e+2, to);
        end = next;
    }
    LegacyCatalog checked;
    bool same = checked.pascalVolume(copy) && checked.entries.size() == entries.size();
    for (size_t i = 0; same && i < entries.size(); ++i) {
        const auto& a = entries[i];
        const auto& b = checked.entries[i];
        same = b.readable && a.name == b.name && a.type == b.type && a.length == b.length &&
            std::equal(data.begin() + a.offset, data.begin() + a.offset + a.length, checked.data.begin() + b.offset);
    }
    if (!same) { error = "Pascal verification failed"; return false; }
    if (copy == data) { error = "The files are already together: only .BAD files, which stay in place, part the free blocks"; return false; }
    *this = std::move(checked);
    return true;
}

// [B] Apple II Pascal 1.3 manual p. IV-15: the volume entry of the directory,
// blocks 2 to 5; the files start at block 6.
std::vector<uint8_t> LegacyCatalog::blankPascal(unsigned blocks, std::string name, uint16_t date, std::string& error)
{
    if (!pascalName(name) || name.size() > 7) {
        error = "A Pascal volume name is 1 to 7 characters, without : $ , = ? [ ] #";
        return {};
    }
    if (blocks < 7 || blocks > 32767) { error = "Invalid Pascal volume size"; return {}; }
    std::vector<uint8_t> image(size_t(blocks) * 512, 0);
    auto* v = image.data() + 1024;
    putWord(v+2, 6);
    v[6] = uint8_t(name.size());
    std::copy(name.begin(), name.end(), v+7);
    putWord(v+14, blocks);
    putWord(v+20, date);
    return image;
}

bool LegacyCatalog::appendPascal(std::string name, const std::vector<uint8_t>& bytes, std::string& error)
{
    if (!pascalName(name)) { error = "Invalid Pascal name (1-15 characters): " + name; return false; }
    return writePascal(std::move(name), kPascalData, bytes, false, 0, error);
}

// [B] Apple II Pascal 1.3 manual p. IV-15 (page image): directory at block 2,
// maxdir 77, volume id ≤ 7, title ≤ 15, dlastblk = block after the last,
// dlastbyte 1..512, filekind 0..8.
// [B] Apple Pascal Operating System Reference Manual, Filer Z(ero, "DUPLICATE
// DIR ?" (OCR text): "The Apple Pascal system does not support duplicate
// directories": the directory is blocks 2-5 and the first file is at 6.
// [D] Casso c57c591 CassoEmuCore/Machines/Apple2/Common/PascalVolume.cpp:84-121
// IsFound (an EOV past the disk is clamped: Wizardry IV says 2048) and
// :469-521 ReadEntries (a bad entry is listed as damaged).
bool LegacyCatalog::pascalVolume(const std::vector<uint8_t>& blocks)
{
    if (blocks.size() < 3072 || blocks.size() % 512) return false;
    const auto* header = blocks.data() + 1024;
    const unsigned eov = word(header + 14), count = word(header + 16);
    if (word(header) || word(header + 2) != 6 || word(header + 4) ||
        header[6] < 1 || header[6] > 7 || eov < 6 || count > 2048 / 26 - 1) return false;
    const unsigned total = std::min<unsigned>(eov, unsigned(blocks.size() / 512));
    LegacyCatalog disk;
    disk.format = "Pascal";
    disk.volume.assign(reinterpret_cast<const char*>(header + 7), header[6]);
    if (!validName(disk.volume)) return false;
    unsigned previous = 6;   // only a valid entry moves it on
    for (unsigned i = 1; i <= count; ++i) {
        const auto* p = header + 26 * i;
        unsigned first = word(p), end = word(p + 2), last = word(p + 22);
        if (!p[6] || p[6] > 15 || first < previous || end <= first ||
            end > total || last > 512) {
            disk.entries.push_back({"(entry " + std::to_string(i) + ")", 0, 0,
                                    uint8_t(p[4] & 15), 0, false});
            continue;
        }
        std::string name(reinterpret_cast<const char*>(p + 7), p[6]);
        disk.entries.push_back({shownName(name), first * 512, (end-first-1)*512 + last,
                                uint8_t(p[4] & 15), 0});
        previous = end;
    }
    disk.data = blocks;
    *this = std::move(disk);
    return true;
}

// [C] RDOS 3.3 disassembly (6502disassembly.com/a2-rdos/RDOS33.html): Catalog
// $B104 reads track 1, 32-byte entries (name +$00/24, type +$18, sectors +$19,
// load address +$1A, length +$1C, first sector +$1E); DoDel $B5CD writes $80 at
// +$00; FindFileName $B6C7 stops at a name of $00; skew table $085A: ProDOS.
// [D] RDOS 2.1, and a T file ending at its first $00: Casso c57c591
// CassoEmuCore/Machines/Apple2/Common/RdosVolume.cpp:254 DetectLayout, :114
// GetUnit, :370-392 ReadBytes; CiderPress II 3134148d DiskArc/FS/RDOS-notes.md.
bool LegacyCatalog::rdos(const std::vector<uint8_t>& image, const std::vector<bool>& present)
{
    const unsigned stride = image.size() == 35*13*256 ? 13 : 16;
    if (image.size() != 35*stride*256 || (!present.empty() && present.size() != 35*stride))
        return false;
    const auto* header = image.data() + stride*256;
    const auto system = rdosName(header);
    if ((system.rfind("RDOS ", 0) != 0 && system != "SSI SAVE GAME DISK RDOS" &&
         system != " >-SSI GAME SAVE DISK-<") || word(header + 30)) return false;
    const unsigned sectors = stride == 13 || header[25] == 26 ||
        (header[25] != 32 && system.rfind("RDOS 2", 0) == 0) ? 13 : 16;
    constexpr uint8_t physicalToDos[] = {0,7,14,6,13,5,12,4,11,3,10,2,9,1,8,15};
    LegacyCatalog disk;
    disk.format = stride == 13 ? "RDOS32" : sectors == 13 ? "RDOS3" : "RDOS33";
    disk.volume = system;
    std::vector<bool> valid;
    for (unsigned track = 0; track < 35; ++track) {
        for (unsigned s = 0; s < sectors; ++s) {
            unsigned index = s;
            if (stride == 16)
                index = sectors == 13 ? physicalToDos[s] : cpmfs::kDosToProdos[s];
            const unsigned unit = track*stride + index;
            valid.push_back(present.empty() || present[unit]);
            disk.data.insert(disk.data.end(), image.begin()+unit*256, image.begin()+(unit+1)*256);
        }
    }
    const unsigned slots = (sectors == 13 ? 11 : 16)*8;
    for (unsigned i = 0; i < slots; ++i) {
        if (!valid[sectors + i/8]) return false;
        const auto* p = disk.data.data() + sectors*256 + i*32;
        if (!p[0]) break;
        if (p[0] == 0x80) continue;
        const auto name = shownName(rdosName(p));
        const unsigned first = word(p+30), count = p[25], length = word(p+28);
        const uint8_t type = p[24] & 127;
        const unsigned needed = (length + 255) / 256;
        const bool readable = first + count <= valid.size() && needed <= count &&
            std::all_of(valid.begin() + first, valid.begin() + first + needed,
                        [](bool available) { return available; });
        // A T file's catalog length is its whole pre-sized extent, and the
        // text ends at its first $00 (RDOS-notes.md, "File Types"). The entry
        // keeps the extent: that is what CiderPress II 1.2.0 extracts, and
        // the reference test compares against it (disk_catalog_reference).
        disk.entries.push_back({name, first*256, length, type, word(p+26), readable});
    }
    if (disk.entries.empty()) return false;
    *this = std::move(disk);
    return true;
}

namespace {
// [D] Casso c57c591 CassoEmuCore/Machines/Apple2/Common/GutenbergVolume.cpp:74-122
// WalkChain; [D] CiderPress II 3134148d DiskArc/FS/Gutenberg-notes.md. Some
// originals have obsolete backward links. Current-sector coordinates still
// identify each hop.
unsigned gutenbergLink(uint8_t b)
{
    const unsigned n = b & 0x7f;
    return n == 0x40 ? 0 : n;
}

bool gutenbergChain(const std::vector<uint8_t>& image, unsigned track, unsigned sector,
                    std::vector<unsigned>& chain)
{
    std::array<bool, 560> seen{};
    while (track < 35 && sector < 16) {
        const unsigned unit = track*16 + sector;
        const auto* p = image.data() + unit*256;
        if (seen[unit] || gutenbergLink(p[2]) != track || gutenbergLink(p[3]) != sector)
            return false;
        seen[unit] = true;
        chain.push_back(unit);
        if (p[4] & 0x80) return true;
        track = gutenbergLink(p[4]);
        sector = gutenbergLink(p[5]);
    }
    return false;
}

std::string gutenbergName(const uint8_t* p, size_t count)
{
    std::string name;
    for (size_t i = 0; i < count; ++i) name += char(p[i] & 127);
    while (!name.empty() && name.back() == ' ') name.pop_back();
    return name;
}
}

bool LegacyCatalog::gutenberg(const std::vector<uint8_t>& image)
{
    if (image.size() != 143360) return false;
    std::vector<unsigned> directory;
    if (!gutenbergChain(image, 17, 7, directory) || directory.size() > 64) return false;
    LegacyCatalog disk;
    disk.format = "Gutenberg";
    const auto* first = image.data() + directory.front()*256;
    disk.volume = gutenbergName(first+6, 9);
    if (gutenbergName(first+16, 12) != "DIR") return false;
    for (unsigned unit : directory) {
        const auto* p = image.data() + unit*256;
        for (unsigned i = 15; i < 256; i += 16) if (p[i] != 0x8d) return false;
        for (unsigned i = 16; i < 256; i += 16) {
            if (p[i] == 0xa0) continue;
            const auto name = shownName(gutenbergName(p+i, 12));
            const auto offset = static_cast<uint32_t>(disk.data.size());
            std::vector<unsigned> chain;
            bool readable = gutenbergChain(image, gutenbergLink(p[i+12]),
                                           gutenbergLink(p[i+13]), chain);
            // Entries may share sectors, so the files together can outgrow
            // the disk. A hostile directory (960 entries of one 559-sector
            // chain) is held to 16 disks' worth: past it, listed unreadable.
            if (readable && offset + chain.size()*250 > 16 * image.size()) readable = false;
            if (readable) {
                for (unsigned sector : chain) {
                    const auto begin = image.begin() + sector*256;
                    disk.data.insert(disk.data.end(), begin+6, begin+256);
                }
            }
            disk.entries.push_back({name, offset, uint32_t(disk.data.size()-offset),
                                    uint8_t(p[i+14] & 127), 0, readable});
        }
    }
    *this = std::move(disk);
    return true;
}

bool LegacyCatalog::infocom(const std::vector<uint8_t>& image)
{
    if (image.size() != 143360) return false;
    // [D] Casso c57c591 CassoEmuCore/Machines/Apple2/Common/InfocomVolume.cpp:55
    // MakeOrders, :103 TryOrder, :153 TryFindStory: the first order that
    // verifies, plain first — the checksum cannot tell apart orders that agree
    // on the last track's sectors. [C] Infocom's own interpreters
    // (erkyrath/infocom-zcode-terps @ d5ac95a8, apple/): the game starts on track 3
    // (oldzip GAMETRK, ezip ZTRKF) or 4 (xzip ZTRKF); ezip's INTLVE table is the
    // fourth numbering below, start 0, step 1. [B] Z-Machine Standards 1.1 § 11: $1A
    // length ÷2 (v1-3) ÷4 (v4-5) ÷8 (v6+), $1C checksum, both "3+".
    // The orders: a start and an odd step, in DOS, physical, ProDOS or
    // inverse physical numbering, enumerated in Casso's sequence.
    constexpr unsigned numbering[][16] = {
        {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15},
        {0,7,14,6,13,5,12,4,11,3,10,2,9,1,8,15},
        {0,14,13,12,11,10,9,8,7,6,5,4,3,2,1,15},
        {0,13,11,9,7,5,3,1,14,12,10,8,6,4,2,15}
    };
    const auto tryOrder = [&image](unsigned track, const unsigned* map, unsigned start,
                                   unsigned step, std::vector<uint8_t>& story) {
        const auto* h = image.data() + (track*16+map[start])*256;
        const unsigned v = h[0];
        if (v < 1 || v > 8 || ((v <= 3) != (track == 3))) return false;
        const auto be = [h](unsigned i) { return unsigned(h[i])*256 + h[i+1]; };
        const unsigned length = be(26) * (v <= 3 ? 2 : v <= 5 ? 4 : 8);
        if (length <= 64 || length > (35-track)*4096 || be(14) < 64 || be(14) > length ||
            be(4) < be(14) || be(4) >= length || be(8) < 64 || be(8) >= length ||
            be(10) < 64 || be(10) >= be(14) || be(12) < 64 || be(12) >= be(14) ||
            be(24) >= length) return false;
        story.clear();
        story.reserve(length);
        for (unsigned pos = 0; pos < length; pos += 256) {
            const unsigned s = map[(start + (pos/256)*step) % 16];
            const auto begin = image.begin() + (track+pos/4096)*4096 + s*256;
            story.insert(story.end(), begin, begin+std::min(256u, length-pos));
        }
        if ((std::accumulate(story.begin()+64, story.end(), 0u) & 65535) != be(28)) return false;
        // The additive checksum alone cannot resolve every permutation.
        // A verified candidate must also contain a bounded dictionary.
        const size_t dict = be(8);
        const size_t fields = dict + 1 + story[dict];
        if (fields + 3 > length || story[fields] < (v <= 3 ? 4 : 6)) return false;
        const unsigned count = unsigned(story[fields+1])*256 + story[fields+2];
        const unsigned words = (count & 0x8000) ? 65536-count : count;
        return words <= (length-fields-3)/story[fields];
    };
    LegacyCatalog disk;
    const auto found = [&] {
        for (unsigned track : {3u, 4u})
            for (const auto& map : numbering)
                for (unsigned step = 1; step < 16; step += 2)
                    for (unsigned start = 0; start < 16; ++start)
                        if (tryOrder(track, map, start, step, disk.data)) return true;
        return false;
    };
    if (!found()) return false;
    disk.format = "Infocom";
    disk.volume = "Story disk";
    disk.entries.push_back({"STORY.Z"+std::to_string(disk.data[0]), 0,
                            uint32_t(disk.data.size()), 0, 0});
    *this = std::move(disk);
    return true;
}
}
