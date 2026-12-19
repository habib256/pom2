// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "LegacyCatalog.h"
#include "CpmDiskFs.h"
#include <algorithm>
#include <array>
#include <numeric>

namespace pom2 {
namespace {
uint16_t word(const uint8_t* p) { return p[0] | uint16_t(p[1]) << 8; }

bool validName(const std::string& name)
{
    return !name.empty() && std::all_of(name.begin(), name.end(), [](unsigned char ch) {
        return ch >= 32 && ch < 127 && ch != '/';
    });
}
std::string rdosName(const uint8_t* p)
{
    std::string name;
    for (unsigned i = 0; i < 24; ++i) name += char(p[i] & 127);
    while (!name.empty() && name.back() == ' ') name.pop_back();
    return name;
}
}

// Wilderness stores five directory entries in the tail of each of the
// first four logical sectors. The game and demo number tracks oppositely.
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

bool LegacyCatalog::appendPascal(std::string name,const std::vector<uint8_t>& bytes,std::string& error)
{
    if (format!="Pascal" || data.size()<3072 || !validName(name) || name.size()>15 ||
        name.find_first_of(" :$,=?[]#")!=std::string::npos || entries.size()>=77) {
        error="Invalid Pascal name or full directory"; return false;
    }
    const auto fold=[](std::string n) {
        for (char& c:n) if (c>='a' && c<='z') c-=32;
        return n;
    };
    name=fold(name);
    for (const auto& entry:entries) if (fold(entry.name)==name) {
        error="Pascal file already exists";return false;
    }
    auto copy=data;
    auto* h=copy.data()+1024;
    auto* entry=h+26*(entries.size()+1);
    const unsigned start=word(entry-26+2);
    const size_t count=std::max<size_t>(1,(bytes.size()+511)/512);
    if (start+count>word(h+14)) {error="Not enough contiguous Pascal space";return false;}
    const auto put=[](uint8_t* b,size_t n){b[0]=uint8_t(n);b[1]=uint8_t(n>>8);};
    std::fill_n(entry,26,0);
    put(h+16,entries.size()+1);
    put(entry,start);
    put(entry+2,start+count);
    entry[4]=5; // untyped DATA, no Pascal text header synthesized
    entry[6]=uint8_t(name.size());
    std::copy(name.begin(),name.end(),entry+7);
    put(entry+22,bytes.size()-512*(count-1));
    std::fill_n(copy.begin()+start*512,count*512,0);
    std::copy(bytes.begin(),bytes.end(),copy.begin()+start*512);
    LegacyCatalog checked;
    if (!checked.pascalVolume(copy) || checked.entries.back().length!=bytes.size()) {
        error="Pascal verification failed";return false;
    }
    *this=std::move(checked);
    return true;
}

// [D] Casso c57c591, PascalVolume.cpp, IsFound and CollectEntries.
bool LegacyCatalog::pascalVolume(const std::vector<uint8_t>& blocks)
{
    if (blocks.size() < 3072 || blocks.size() % 512) return false;
    const auto* header = blocks.data() + 1024;
    const auto total = word(header + 14), count = word(header + 16);
    if (word(header) || word(header + 2) != 6 || word(header + 4) ||
        header[6] < 1 || header[6] > 7 || total < 6 || total > blocks.size()/512 ||
        count > 2048 / 26 - 1) return false;
    LegacyCatalog disk;
    disk.format = "Pascal";
    disk.volume.assign(reinterpret_cast<const char*>(header + 7), header[6]);
    if (!validName(disk.volume)) return false;
    unsigned previous = 6;
    for (unsigned i = 1; i <= count; ++i) {
        const auto* p = header + 26 * i;
        unsigned first = word(p), end = word(p + 2), last = word(p + 22);
        if (!p[6] || p[6] > 15 || first < previous || end <= first ||
            end > total || last > 512) return false;
        std::string name(reinterpret_cast<const char*>(p + 7), p[6]);
        if (!validName(name)) return false;
        disk.entries.push_back({name, first * 512, (end-first-1)*512 + last,
                                uint8_t(p[4] & 15), 0});
        previous = end;
    }
    disk.data = blocks;
    *this = std::move(disk);
    return true;
}

// [D] Casso c57c591, RdosVolume.cpp, DetectLayout and GetUnit.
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
        auto name = rdosName(p);
        unsigned first = word(p+30), count = p[25], length = word(p+28);
        if (!validName(name)) return false;
        const unsigned needed = (length + 255) / 256;
        const bool readable = first + count <= valid.size() && needed <= count &&
            std::all_of(valid.begin() + first, valid.begin() + first + needed,
                        [](bool available) { return available; });
        disk.entries.push_back({name, first*256, length, uint8_t(p[24] & 127), word(p+26), readable});
    }
    if (disk.entries.empty()) return false;
    *this = std::move(disk);
    return true;
}

namespace {
// [D] Casso c57c591, GutenbergVolume::WalkChain. Some originals have
// obsolete backward links. Current-sector coordinates still identify each hop.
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
            const auto name = gutenbergName(p+i, 12);
            if (!validName(name)) return false;
            const auto offset = static_cast<uint32_t>(disk.data.size());
            std::vector<unsigned> chain;
            const bool readable = gutenbergChain(image, gutenbergLink(p[i+12]),
                                                 gutenbergLink(p[i+13]), chain);
            if (readable) {
                if (offset + chain.size()*250 > image.size()) return false;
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
    // [D] Casso c57c591, InfocomVolume::MakeOrders. Check each interpreter's
    // possible track order against the header, file bounds and story checksum.
    constexpr unsigned numbering[][16] = {
        {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15},
        {0,7,14,6,13,5,12,4,11,3,10,2,9,1,8,15},
        {0,14,13,12,11,10,9,8,7,6,5,4,3,2,1,15},
        {0,13,11,9,7,5,3,1,14,12,10,8,6,4,2,15}
    };
    LegacyCatalog disk;
    for (unsigned track : {3u, 4u}) {
        for (const auto& map : numbering) for (unsigned start = 0; start < 16; ++start) {
            const auto* h = image.data() + (track*16+map[start])*256;
            const unsigned v = h[0];
            if (v < 1 || v > 8 || ((v <= 3) != (track == 3))) continue;
            const auto be = [h](unsigned i) { return unsigned(h[i])*256 + h[i+1]; };
            const unsigned length = be(26) * (v <= 3 ? 2 : v <= 5 ? 4 : 8);
            if (length <= 64 || length > (35-track)*4096 || be(14) < 64 || be(14) > length ||
                be(4) < be(14) || be(4) >= length || be(8) < 64 || be(8) >= length ||
                be(10) < 64 || be(10) >= be(14) || be(12) < 64 || be(12) >= be(14) ||
                be(24) >= length) continue;
            for (unsigned step = 1; step < 16; step += 2) {
                std::vector<uint8_t> story;
                story.reserve(length);
                for (unsigned pos = 0; pos < length; pos += 256) {
                    const unsigned s = map[(start + (pos/256)*step) % 16];
                    const auto begin = image.begin() + (track+pos/4096)*4096 + s*256;
                    story.insert(story.end(), begin, begin+std::min(256u, length-pos));
                }
                if ((std::accumulate(story.begin()+64, story.end(), 0u) & 65535) != be(28)) continue;
                // The additive checksum alone cannot resolve every permutation.
                // A verified candidate must also contain a bounded dictionary.
                const size_t dict = be(8);
                const size_t fields = dict + 1 + story[dict];
                if (fields + 3 > length || story[fields] < (v <= 3 ? 4 : 6)) continue;
                const unsigned count = unsigned(story[fields+1])*256 + story[fields+2];
                const unsigned words = (count & 0x8000) ? 65536-count : count;
                if (words > (length-fields-3)/story[fields]) continue;
                if (!disk.data.empty() && disk.data != story) return false;
                if (disk.data.empty()) disk.data = std::move(story);
            }
        }
    }
    if (disk.data.empty()) return false;
    disk.format = "Infocom";
    disk.volume = "Story disk";
    disk.entries.push_back({"STORY.Z"+std::to_string(disk.data[0]), 0,
                            uint32_t(disk.data.size()), 0, 0});
    *this = std::move(disk);
    return true;
}
}
