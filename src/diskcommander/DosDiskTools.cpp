// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "DosDiskTools.h"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <set>

namespace pom2::dos33fs {
namespace {

constexpr int kVtocTrack = 17, kEntries = 7, kEntryBytes = 35, kFirstEntry = 0x0B;
using Sectors = std::vector<std::pair<int, int>>;

std::string place(int track, int sector)
{
    char text[40];
    std::snprintf(text, sizeof text, "track $%02X sector $%02X", track, sector);
    return text;
}

// A name as a line of text: catalogs in circulation hold control characters.
std::string shown(std::string name)
{
    for (char& c : name) if (static_cast<unsigned char>(c) < 32 || c == 127) c = '?';
    return name.empty() ? "(blank)" : name;
}

FileInfo infoOf(const uint8_t* e)
{
    FileInfo info;
    for (int i = 3; i < 33; ++i) info.name += char(e[i] & 0x7F);
    while (!info.name.empty() && info.name.back() == ' ') info.name.pop_back();
    info.type = e[2] & 0x7F;
    info.locked = e[2] & 0x80;
    info.sectors = e[33] | e[34] << 8;
    return info;
}

// Every catalog entry, and whether the catalog's end mark came before it.
// False when a link of the catalog is broken.
bool walk(const std::function<const uint8_t*(int, int)>& sector, int tracks, int sectors,
          const std::function<void(int, int)>& onSector, const std::function<void(const uint8_t*, bool)>& onEntry)
{
    const uint8_t* v = sector(kVtocTrack, 0);
    int t = v[1], s = v[2];
    std::set<int> seen;
    bool ended = false;
    while (t && t < tracks && s < sectors && seen.insert(t * sectors + s).second) {
        onSector(t, s);
        const uint8_t* c = sector(t, s);
        for (int i = 0; i < kEntries; ++i) {
            const uint8_t* e = c + kFirstEntry + i * kEntryBytes;
            if (!e[0]) ended = true;
            else onEntry(e, ended);
        }
        t = c[1]; s = c[2];
    }
    return !t || ended;
}

} // namespace

DiskSurvey::DiskSurvey(const Dos33Disk& disk)
{
    tracks = disk.tracks_;
    sectors = disk.sectors_;
    const auto count = std::size_t(tracks * sectors);
    use.assign(count, Use::Free);
    owner.assign(count, -1);
    markedFree.resize(count);
    for (std::size_t i = 0; i < count; ++i) markedFree[i] = disk.isFree(int(i) / sectors, int(i) % sectors);
    const auto at = [&](int t, int s) { return std::size_t(t * sectors + s); };

    complete = true;
    use[at(kVtocTrack, 0)] = Use::Vtoc;
    std::vector<std::vector<uint8_t>> entries;
    std::vector<bool> hidden;
    const bool whole = walk([&](int t, int s) { return disk.sector(t, s); }, tracks, sectors,
        [&](int t, int s) { if (use[at(t, s)] == Use::Free) use[at(t, s)] = Use::Catalog; },
        [&](const uint8_t* e, bool ended) {
            if (e[0] & 0x80) return;   // deleted
            entries.emplace_back(e, e + kEntryBytes);
            hidden.push_back(ended);
        });
    if (!whole) { complete = false; problems.push_back("The catalog has a broken link: files after it are not seen."); }

    for (std::size_t n = 0; n < entries.size(); ++n) {
        const auto* e = entries[n].data();
        const auto info = infoOf(e);
        Sectors lists, data;
        const bool reads = disk.fileChain(e, lists, data);
        // A title line of the catalog points at the catalog or outside the disk.
        if (!reads && lists.empty()) continue;
        if (!reads && hidden[n]) continue;   // what is left behind the end mark
        const int index = int(files.size());
        const auto title = shown(info.name);
        files.push_back(info.name + (hidden[n] ? " (after the end of the catalog)" : ""));
        if (!reads) {
            complete = false;
            problems.push_back(title + ": damaged track/sector list");
        }
        std::set<int> sharedWith;
        int free = 0, reached = 0;
        const auto claim = [&](const Sectors& list, Use kind) {
            for (const auto& [t, s] : list) {
                if (!t && !s) continue;   // a hole
                const auto i = at(t, s);
                ++reached;
                if (owner[i] >= 0) { sharedWith.insert(owner[i]); continue; }
                owner[i] = index;
                use[i] = kind;
                free += markedFree[i];
            }
        };
        claim(lists, Use::List);
        claim(data, Use::Data);
        for (const int other : sharedWith)
            problems.push_back(title + ": shares sectors with " + shown(files[std::size_t(other)]));
        if (free) problems.push_back(title + ": " + std::to_string(free) +
                                     " of its sectors are marked free, so DOS may write over them");
        if (reads && !hidden[n] && reached != info.sectors)
            problems.push_back(title + ": the catalog says " + std::to_string(info.sectors) +
                               " sectors, the file has " + std::to_string(reached));
    }

    for (std::size_t i = 0; i < count; ++i) {
        const int track = int(i) / sectors;
        if (use[i] != Use::Free) { exposed += markedFree[i]; continue; }
        if (markedFree[i]) continue;
        // INIT keeps tracks 0 to 2 for DOS, and the whole of the catalog's.
        use[i] = track < 3 ? Use::Boot : track == kVtocTrack ? Use::Catalog : Use::Unclaimed;
        unclaimed += use[i] == Use::Unclaimed;
    }
    if (markedFree[at(kVtocTrack, 0)]) problems.push_back("The VTOC itself is marked free.");
}

const char* DiskSurvey::name(Use use)
{
    switch (use) {
        case Use::Free:      return "free";
        case Use::Unclaimed: return "marked used, claimed by no file";
        case Use::Boot:      return "DOS or a boot program";
        case Use::Vtoc:      return "VTOC";
        case Use::Catalog:   return "catalog";
        case Use::List:      return "track/sector list";
        case Use::Data:      return "file";
    }
    return "";
}

std::string DiskSurvey::describe(std::size_t index) const
{
    std::string text = place(int(index) / sectors, int(index) % sectors) + "  " + name(use[index]);
    if (owner[index] >= 0) text += "  " + shown(files[std::size_t(owner[index])]);
    if (use[index] != Use::Free && markedFree[index]) text += "  (marked free)";
    return text;
}

int DiskSurvey::sectorsOf(int index) const { return int(std::count(owner.begin(), owner.end(), index)); }

bool DiskSurvey::repairMap(Dos33Disk& disk, bool freeUnclaimed, std::string& error)
{
    if (disk.sectors_ != 16 || disk.tracks_ != 35) { error = "Only a 35-track, 16-sector DOS 3.3 disk can be repaired"; return false; }
    const DiskSurvey survey(disk);
    if (freeUnclaimed && !survey.complete) {
        error = "A file or the catalog is damaged: what looks unclaimed may belong to it";
        return false;
    }
    for (std::size_t i = 0; i < survey.use.size(); ++i) {
        const int t = int(i) / 16, s = int(i) % 16;
        if (survey.use[i] == Use::Unclaimed) { if (freeUnclaimed) disk.setFree(t, s, true); }
        else if (survey.use[i] != Use::Free && survey.markedFree[i]) disk.setFree(t, s, false);
    }
    const DiskSurvey after(disk);
    if (after.exposed || (freeUnclaimed && after.unclaimed) || after.files != survey.files) {
        error = "The repaired map does not check";
        return false;
    }
    error.clear();
    return true;
}

std::vector<DeletedFile> DiskSurvey::deletedFiles(const Dos33Disk& disk)
{
    const DiskSurvey survey(disk);
    std::vector<DeletedFile> out;
    std::vector<Sectors> chains;
    walk([&](int t, int s) { return disk.sector(t, s); }, disk.tracks_, disk.sectors_, [](int, int) {},
         [&](const uint8_t* e, bool ended) {
             if (e[0] != 0xFF || ended) return;
             DeletedFile f;
             f.entry.assign(e, e + kEntryBytes);
             f.track = f.entry[0] = e[32];
             f.sector = e[1];
             f.entry[32] = 0xA0;
             f.info = infoOf(f.entry.data());
             if (!f.track || f.track >= disk.tracks_ || f.sector >= disk.sectors_) return;
             Sectors lists, data;
             f.reused = !disk.fileChain(f.entry.data(), lists, data);
             lists.insert(lists.end(), data.begin(), data.end());
             lists.erase(std::remove(lists.begin(), lists.end(), std::pair<int, int>{0, 0}), lists.end());
             f.found = int(lists.size());
             for (const auto& [t, s] : lists) {
                 const auto i = std::size_t(t * survey.sectors + s);
                 f.reused = f.reused || !survey.markedFree[i] || survey.use[i] != Use::Free;
             }
             f.reused = f.reused || lists.empty();
             out.push_back(std::move(f));
             chains.push_back(std::move(lists));
         });
    // Two deleted files that reach the same sector: one was written over the
    // other, and the disk does not say which.
    std::vector<int> reached(survey.use.size());
    for (const auto& chain : chains)
        for (const auto& [t, s] : chain) ++reached[std::size_t(t * survey.sectors + s)];
    for (std::size_t n = 0; n < out.size(); ++n)
        for (const auto& [t, s] : chains[n])
            out[n].doubtful = out[n].doubtful || reached[std::size_t(t * survey.sectors + s)] > 1;
    return out;
}

bool DiskSurvey::readDeleted(const Dos33Disk& disk, const DeletedFile& file, std::vector<uint8_t>& raw,
                             std::string& error)
{
    raw.clear();
    Sectors lists, data;
    if (file.reused || file.entry.size() != std::size_t(kEntryBytes) ||
        !disk.fileChain(file.entry.data(), lists, data)) {
        error = file.info.name + ": its sectors hold something else now";
        return false;
    }
    for (const auto& [t, s] : data) {
        if (!t && !s) { raw.insert(raw.end(), 256, 0); continue; }
        const uint8_t* bytes = disk.sector(t, s);
        raw.insert(raw.end(), bytes, bytes + 256);
    }
    error.clear();
    return true;
}

std::vector<uint8_t> DiskSurvey::dosOrder(const Dos33Disk& disk)
{
    std::vector<uint8_t> out;
    out.reserve(disk.image_.size());
    for (int t = 0; t < disk.tracks_; ++t)
        for (int s = 0; s < disk.sectors_; ++s) {
            const uint8_t* bytes = disk.sector(t, s);
            out.insert(out.end(), bytes, bytes + 256);
        }
    return out;
}

} // namespace pom2::dos33fs
