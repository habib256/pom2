// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later

#include "archive_content.hpp"

#include "AtomicFileReplace.h"
#include "ExchangeMedia.h"
#include "ReadWholeFile.h"
#include "SevenZipArchive.h"
#include "ZipMember.h"
#include "portable_name.hpp"
#include "playlist_lines.hpp"
#include "pom2/core.hpp"
#include "Utf8Path.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <exception>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

// Nothing here throws (archive_content.hpp): every failure leaves `error`.
// And nothing here trusts the archive (bug hunt 2026-11-25): its names become
// portable leaves before they touch the file system (no folder, no drive
// letter, no device name, CP437 read as CP437), its sizes are capped in
// total, a member that cannot be used is skipped rather than failing the
// disks beside it, and the cache folder is written as the save folder is:
// no planted link is followed.

namespace pom2::libretro {
namespace {
namespace fs = std::filesystem;

constexpr std::size_t kMaxMember = 40u << 20;      // a 32 MiB hard disk and its 2IMG header
constexpr std::size_t kMaxArchive = 256u << 20;    // the archive, read whole
constexpr std::size_t kMaxUnpacked = 256u << 20;   // every member, unpacked
constexpr std::size_t kMaxEntries = 4096;          // central-directory names looked at
constexpr std::size_t kMaxDisks = 64;              // disks kept from one archive

std::string lower(std::string text)
{
    for (char& c : text)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    return text;
}

// The extension of a raw name, lowercased, from the bytes: no path is built
// from a name that may not be UTF-8.
std::string suffixOf(const std::string& name)
{
    const auto dot = name.find_last_of('.');
    return dot == std::string::npos ? std::string() : lower(name.substr(dot));
}

enum class Kind { None, Disk, Playlist, Program, Tape, Exchange };

Kind kindOf(const std::string& name)
{
    static const char* const kDisks[] = {".dsk", ".do", ".po", ".nib", ".woz", ".d13", ".2mg", ".2img", ".hdv"};
    const auto suffix = suffixOf(name);
    if (std::find(std::begin(kDisks), std::end(kDisks), suffix) != std::end(kDisks)) return Kind::Disk;
    if (suffix == ".m3u") return Kind::Playlist;
    if (suffix == ".bin" || suffix == ".bas") return Kind::Program;
    if (suffix == ".wav" || suffix == ".aci") return Kind::Tape;
    if (suffix == ".image" || pom2::exchange::hasExchangeExtension(name)) return Kind::Exchange;
    return Kind::None;
}

// A member name's last component, raw: no folders, no parent references.
std::string leafName(const std::string& member)
{
    const auto slash = member.find_last_of("/\\");
    std::string leaf = slash == std::string::npos ? member : member.substr(slash + 1);
    if (leaf.empty() || leaf == "." || leaf == "..") return {};
    return leaf;
}

// A member path with '/' separators, "." and ".." resolved, lowercased: the
// key a playlist inside the zip finds its disks by.
std::string memberKey(const std::string& path, bool fold = true)
{
    std::vector<std::string> parts;
    std::string part;
    for (const char c : path + "/") {
        if (c != '/' && c != '\\') { part += c; continue; }
        if (part == "..") { if (!parts.empty()) parts.pop_back(); }
        else if (!part.empty() && part != ".") parts.push_back(part);
        part.clear();
    }
    std::string key;
    for (const auto& p : parts) key += (key.empty() ? "" : "/") + p;
    return fold ? lower(key) : key;
}

std::string trimmed(const std::string& text)
{
    const auto first = text.find_first_not_of(" \t\r");
    if (first == std::string::npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

// Case-blind, numbers by value: "Disk 2" before "Disk 10", "boot" before "Data".
bool naturalLess(const std::string& a, const std::string& b)
{
    std::size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        const auto ca = static_cast<unsigned char>(a[i]), cb = static_cast<unsigned char>(b[j]);
        if (std::isdigit(ca) && std::isdigit(cb)) {
            std::size_t ei = i, ej = j;
            while (ei < a.size() && std::isdigit(static_cast<unsigned char>(a[ei]))) ++ei;
            while (ej < b.size() && std::isdigit(static_cast<unsigned char>(b[ej]))) ++ej;
            auto na = a.substr(i, ei - i), nb = b.substr(j, ej - j);
            na.erase(0, std::min(na.find_first_not_of('0'), na.size() - 1));
            nb.erase(0, std::min(nb.find_first_not_of('0'), nb.size() - 1));
            if (na.size() != nb.size()) return na.size() < nb.size();
            if (na != nb) return na < nb;
            i = ei;
            j = ej;
            continue;
        }
        const auto la = std::tolower(ca), lb = std::tolower(cb);
        if (la != lb) return la < lb;
        ++i;
        ++j;
    }
    return a.size() - i < b.size() - j;
}

std::vector<std::uint8_t> readAll(const fs::path& path, std::string& error)
{
    std::error_code status;
    const auto size = fs::file_size(path, status);
    if (status || size > kMaxArchive) {
        error = status ? "Cannot read archive " + pom2::utf8(path) : pom2::utf8(path.filename()) + " is too large";
        return {};
    }
    std::vector<std::uint8_t> bytes;
    if (pom2::readWholeFile(path, bytes) != pom2::FileRead::Ok)
        error = "Cannot read archive " + pom2::utf8(path);
    return bytes;
}

// A directory of the cache, never a planted link (as disk_storage.cpp checks
// the save folder: a link would send the unpacked bytes anywhere).
bool safeDirectory(const fs::path& directory, std::string& error)
{
    std::error_code status;
    fs::create_directories(directory, status);
    const auto type = fs::symlink_status(directory, status);
    if (status || !fs::is_directory(type)) {
        error = "Cannot use the archive cache " + pom2::utf8(directory);
        return false;
    }
    return true;
}

// The unpacked file, as the archive's: a temporary beside it renamed over it,
// so a planted link at the name is replaced, never followed.
bool writeMember(const fs::path& path, const std::vector<std::uint8_t>& bytes, bool keepExisting,
                 std::string& error)
{
    std::error_code status;
    const auto type = fs::symlink_status(path, status);
    if (keepExisting && fs::is_regular_file(type)) {
        std::error_code links;
        if (fs::hard_link_count(path, links) == 1 && !links) {
            // Preserve a player's edits, but restore a lost, zero-byte copy.
            if (bytes.empty() || fs::file_size(path, status) != 0 || status) return true;
        }
    }
    // A link planted at the name is removed, not followed: the temporary
    // would otherwise be made beside its target.
    if (fs::is_symlink(type)) fs::remove(path, status);
    const auto temporary = tempSiblingPath(path);
    if (!prepareTempPath(temporary, status)) {
        error = "Cannot unpack to " + pom2::utf8(path) + ": " + status.message();
        return false;
    }
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!out) {
            error = "Cannot unpack to " + pom2::utf8(path);
            fs::remove(temporary, status);
            return false;
        }
    }
    fs::rename(temporary, path, status);
    if (status) {
        error = "Cannot unpack to " + pom2::utf8(path) + ": " + status.message();
        std::error_code ignored;
        fs::remove(temporary, ignored);
        return false;
    }
    return true;
}

std::string nameKey(const std::string& name) { return lower(composedUtf8(name)); }

// One archive's unpacking: the names it claims, what it wrote, the totals.
struct Unpack {
    fs::path folder;
    bool unchanged = false;                 // the archive is the one unpacked here before
    std::map<std::string, unsigned> next;   // lowercased leaf -> next number
    std::set<std::string> taken;            // lowercased leaves written
    std::size_t unpacked = 0;
    std::string firstFailure;

    // A unique leaf: "GAME.DSK", then "GAME (2).DSK", "GAME (3).DSK"...
    std::string claim(const std::string& leaf)
    {
        const auto dot = leaf.find_last_of('.');
        const auto stem = dot == std::string::npos || dot == 0 ? leaf : leaf.substr(0, dot);
        const auto extension = dot == std::string::npos || dot == 0 ? std::string() : leaf.substr(dot);
        // Compared as a case-blind, normalising volume would: "Énigme" in
        // its composed and decomposed forms is one file on macOS.
        auto& n = next[nameKey(leaf)];
        std::string name = leaf;
        while (!taken.insert(nameKey(name)).second)
            name = stem + " (" + std::to_string(++n + 1) + ")" + extension;
        return name;
    }

    // `fresh`: written whatever is there (a playlist, which the load
    // rewrites: kept, the next load would re-read its own output).
    bool write(const std::string& leaf, const std::vector<std::uint8_t>& bytes, std::string& error,
               bool fresh = false)
    {
        unpacked += bytes.size();
        if (unpacked > kMaxUnpacked) {
            error = "the archive unpacks to more than 256 MiB";
            return false;
        }
        // An archive unpacked here before keeps its files: with no save
        // folder a disk is played in place, and its progress is there.
        return writeMember(folder / pom2::fsPath(leaf), bytes, unchanged && !fresh, error);
    }
};

// A ShrinkIt archive, a DiskCopy image or a .image: the disks it holds,
// written into the folder. A .image that is not DiskCopy 4.2 is a raw block
// image, which the drives take as a .po.
std::vector<fs::path> convertExchange(Unpack& unpack, const std::string& name, const std::vector<std::uint8_t>& bytes,
                                      std::string& error, std::vector<std::string>* rawNames = nullptr,
                                      std::map<fs::path, fs::path>* previousForms = nullptr)
{
    std::vector<pom2::exchange::Image> images;
    std::string note, failure;
    if (!pom2::exchange::convert(name, bytes, images, note, failure)) {
        const bool rawImage = suffixOf(name) == ".image" && !bytes.empty() && bytes.size() % 512 == 0 &&
                              bytes.size() <= kMaxMember;
        if (!rawImage) {
            error = hostLeafName(name) + ": " + failure;
            return {};
        }
        const auto dot = name.find_last_of('.');
        images.push_back({name.substr(0, dot) + ".po", bytes});
    }
    std::vector<fs::path> paths;
    for (const auto& image : images) {
        // A DiskCopy image a core of v1.2.4 to v1.3.0 unpacked as NAME.po is
        // NAME.2mg now (its format byte kept). Played in place, the .po
        // holds the player's writes: while the archive is the one unpacked
        // here before, it stays the disk. Otherwise the .2mg, with the .po's
        // name noted for the save folder (StorageNames::previousOriginal).
        // A NAME.2mg already there was written by this rule, so the NAME.po
        // beside it is another member of the archive, not an old form: taken
        // for one, it replaced the disk and the .2mg was deleted with the
        // player's writes.
        const bool twoImg = image.name.size() > 4 && image.name.compare(image.name.size() - 4, 4, ".2mg") == 0;
        const std::string poName = twoImg ? image.name.substr(0, image.name.size() - 4) + ".po" : std::string();
        if (twoImg && unpack.unchanged) {
            std::error_code status;
            const auto poLeaf = hostSafeLeaf(poName);
            const auto type = fs::symlink_status(unpack.folder / pom2::fsPath(poLeaf), status);
            std::error_code none;
            const bool convertedHere = fs::is_regular_file(
                fs::symlink_status(unpack.folder / pom2::fsPath(hostSafeLeaf(image.name)), none));
            if (!status && fs::is_regular_file(type) && !convertedHere) {
                const auto leaf = unpack.claim(poLeaf);
                paths.push_back(unpack.folder / pom2::fsPath(leaf));
                if (rawNames) rawNames->push_back(poName);
                continue;
            }
        }
        const auto leaf = unpack.claim(hostSafeLeaf(image.name));
        if (!unpack.write(leaf, image.bytes, error)) return {};
        paths.push_back(unpack.folder / pom2::fsPath(leaf));
        if (rawNames) rawNames->push_back(twoImg ? poName : image.name);
        if (twoImg && previousForms)
            (*previousForms)[unpack.folder / pom2::fsPath(leaf)] = unpack.folder / pom2::fsPath(hostSafeLeaf(poName));
    }
    return paths;
}

// The members of a .7z, read in the order the unpacking goes (by name) at one
// decode per block. Reading a member decodes its whole solid block and the
// reader keeps only the last one (SevenZipArchive.h), while names can go back
// and forth between blocks (7-Zip's -ms=e gives each extension its own:
// "Game.dsk", "Game.m3u", "Game2.dsk"), and each switch decoded a block again
// — counted now against the reader's limit, which would have cut the archive
// short. So a read that leaves a block whose members are still to come takes
// that block out of the reader and keeps it (`takeBlock`) until its last one
// is read: no block is decoded twice, and what is in memory at once is never
// more than the blocks decoded, which the reader's limit bounds. Copying the
// members still to come out of the block held them beside the decoded block,
// up to twice its size. Nothing is kept while the reads stay in one block,
// the common case.
class SevenZipMembers {
public:
    /// `wanted`: the members the unpacking may ask for. A member asked for
    /// that is not in it is read all the same, only without this help.
    SevenZipMembers(pom2::SevenZipArchive& seven, const std::vector<std::size_t>& wanted) : seven_(seven)
    {
        for (const auto index : wanted) {
            const auto block = blockOf(index);
            if (block != pom2::SevenZipArchive::kNoBlock && pending_.insert(index).second) ++toCome_[block];
        }
    }

    bool read(std::size_t index, std::vector<std::uint8_t>& out, std::string& failure)
    {
        const auto block = blockOf(index);
        if (pending_.erase(index) != 0) --toCome_[block];
        if (const auto kept = kept_.find(block); kept != kept_.end()) {
            const bool ok = seven_.extract(*kept->second, index, out, failure, kMaxMember);
            if (toCome_[block] == 0) kept_.erase(kept);   // its last member: freed
            return ok;
        }
        const auto cached = seven_.cachedBlock();
        if (block != pom2::SevenZipArchive::kNoBlock && cached != pom2::SevenZipArchive::kNoBlock &&
            block != cached && toCome_[cached] != 0)
            kept_[cached] = seven_.takeBlock();
        return seven_.extract(index, out, failure, kMaxMember);
    }

private:
    std::uint32_t blockOf(std::size_t index) const
    {
        return index < seven_.entries().size() ? seven_.entries()[index].block : pom2::SevenZipArchive::kNoBlock;
    }

    pom2::SevenZipArchive& seven_;
    std::set<std::size_t> pending_;                    // wanted, not read yet
    std::map<std::uint32_t, std::size_t> toCome_;      // by block: its pending members
    std::map<std::uint32_t, std::shared_ptr<const pom2::SevenZipArchive::Block>> kept_;
};

} // namespace

bool isArchive(const std::filesystem::path& path)
{
    const auto name = pom2::utf8(path.filename());
    const auto suffix = suffixOf(name);
    return suffix == ".zip" || suffix == ".7z" || suffix == ".gz" || kindOf(name) == Kind::Exchange;
}

std::filesystem::path unpackArchive(const std::filesystem::path& archive, const std::filesystem::path& cacheRoot,
                                    std::string& error, ArchiveNotes* notes)
{
    error.clear();
    if (notes) *notes = {};
    std::error_code status;
    const auto absolute = pom2::utf8(fs::absolute(archive, status));
    const auto digest = pom2::Core::sha256(reinterpret_cast<const std::uint8_t*>(absolute.data()),
                                           absolute.size());
    const auto bytes = readAll(archive, error);
    if (!error.empty()) return {};

    Unpack unpack;
    unpack.folder = cacheRoot / pom2::fsPath(digest.substr(0, 24));
    // The folders this code owns are checked for planted links; the one
    // above them is the player's (a symlinked system or saves "pom2" folder
    // is theirs to make).
    if (!safeDirectory(cacheRoot, error) || !safeDirectory(unpack.folder, error)) return {};
    // Which archive was unpacked here: the same bytes keep their files (and
    // any progress made in them), new bytes unpack afresh.
    // The marker is removed before the first file is written and written
    // back last: an unpack cut short never leaves another archive's files
    // certified. Its "2" is this unpacker's format: a later fix to a
    // conversion unpacks again.
    const auto archiveHash = "2 " + pom2::Core::sha256(bytes.data(), bytes.size());
    const auto marker = unpack.folder / ".archive";
    {
        std::error_code links;
        const bool regular = fs::is_regular_file(fs::symlink_status(marker, status)) &&
                             fs::hard_link_count(marker, links) == 1 && !links;
        std::string recorded;
        if (regular) {
            std::ifstream in(marker, std::ios::binary);
            char buffer[128] = {};
            in.read(buffer, sizeof buffer - 1);
            recorded.assign(buffer, static_cast<std::size_t>(in.gcount()));
            recorded = trimmed(recorded.substr(0, recorded.find('\n')));
        }
        unpack.unchanged = regular && recorded == archiveHash;
        if (!unpack.unchanged) {
            fs::remove(marker, status);
            if (fs::exists(fs::symlink_status(marker, status))) {
                error = "Cannot use the archive cache " + pom2::utf8(unpack.folder);
                return {};
            }
        }
    }
    // Where libretro v1.2.3 unpacked each file (the member's raw name, a
    // .gz's stored name first): its disk saves are found by those paths.
    const auto legacyPath = [&](const std::string& rawLeaf) {
        try {
#ifdef _MSC_VER
            // v1.2.3's Windows core (MSVC) built this path from the narrow
            // string, read in the ANSI code page: "Énigme" in UTF-8 became
            // other characters, and its saves are named from those.
            return unpack.folder / fs::path(rawLeaf);
#else
            return unpack.folder / pom2::fsPath(rawLeaf);
#endif
        } catch (const std::exception&) {
            return fs::path();
        }
    };
    const auto noteLegacy = [&](const fs::path& now, const std::string& rawLeaf) {
        if (!notes) return;
        const auto old = legacyPath(rawLeaf);
        if (!old.empty() && old != now) notes->legacy[now] = old;
    };

    std::vector<fs::path> disks, programs, tapes;
    std::vector<std::pair<fs::path, std::string>> playlists;   // written copy, member path
    std::size_t firstPlaylistAt = SIZE_MAX;                    // the first one in the zip's own order
    std::map<std::string, std::string> writtenExact;           // member path as spelt -> leaf written
    std::map<std::string, std::string> written;                // member key -> leaf written
    const auto remember = [&](const std::string& member, const std::string& leaf) {
        const auto key = memberKey(member, false);
        writtenExact[key] = leaf;
        auto [it, added] = written.emplace(nameKey(archiveNameUtf8(key)), leaf);
        if (!added && it->second != leaf) it->second.clear();  // ambiguous fallback
    };
    const auto skip = [&unpack](const std::string& failure) {
        if (unpack.firstFailure.empty()) unpack.firstFailure = failure;
    };
    const auto keep = [&](Kind kind, const fs::path& path, const std::string& member) {
        if (kind == Kind::Disk) disks.push_back(path);
        else if (kind == Kind::Playlist) playlists.emplace_back(path, member);
        else if (kind == Kind::Program) programs.push_back(path);
        else if (kind == Kind::Tape) tapes.push_back(path);
    };

    const auto archiveName = pom2::utf8(archive.filename());
    if (kindOf(archiveName) == Kind::Exchange) {
        std::vector<std::string> raw;
        disks = convertExchange(unpack, archiveName, bytes, error, &raw, notes ? &notes->previousForm : nullptr);
        if (!error.empty()) return {};
        for (std::size_t i = 0; i < disks.size(); ++i) noteLegacy(disks[i], raw[i]);
    } else if (suffixOf(archiveName) == ".gz") {
        std::vector<std::uint8_t> out;
        std::string name, failure;
        if (!pom2::gunzip(bytes, out, failure, kMaxMember, &name)) {
            error = hostLeafName(archiveName) + ": " + failure;
            return {};
        }
        // The archive's own name first ("Game.dsk.gz" is Game.dsk, renamed or
        // not), then the name stored inside it.
        // A stored exchange name first ("files.shk" in a renamed .gz): the
        // conversion names its volume from it, as v1.2.3 did.
        auto leaf = pom2::utf8(archive.stem());
        if (kindOf(leafName(name)) == Kind::Exchange || kindOf(leaf) == Kind::None) leaf = leafName(name);
        // No usable name at all (gzip -n, a renamed file): a floppy's size
        // says what it is.
        if (kindOf(leaf) == Kind::None && out.size() == 143360) leaf = pom2::utf8(archive.stem()) + ".dsk";
        if (kindOf(leaf) == Kind::None && (out.size() == 409600 || out.size() == 819200))
            leaf = pom2::utf8(archive.stem()) + ".po";
        // v1.2.3 took the stored name first.
        const auto legacyLeaf = leafName(name).empty() ? pom2::utf8(archive.stem()) : leafName(name);
        const auto kind = kindOf(leaf);
        if (kind == Kind::Exchange) {
            std::vector<std::string> raw;
            disks = convertExchange(unpack, leaf, out, error, &raw,   // "Game.shk.gz"
                                    notes ? &notes->previousForm : nullptr);
            if (!error.empty()) return {};
            for (std::size_t i = 0; i < disks.size(); ++i) noteLegacy(disks[i], raw[i]);
        } else if (kind == Kind::None || kind == Kind::Playlist) {
            error = hostLeafName(archiveName) + " holds no Apple II disk image";
            return {};
        } else {
            const auto stored = unpack.claim(hostSafeLeaf(leaf));
            if (!unpack.write(stored, out, error)) return {};
            keep(kind, unpack.folder / pom2::fsPath(stored), leaf);
            noteLegacy(unpack.folder / pom2::fsPath(stored), legacyLeaf);
        }
    } else {
        // A .zip or a .7z: the same members, the same rules. A 7z entry
        // rides in a ZipEntry, its index in the archive as `centralOffset`
        // — below, that field is only ever the member's place in the
        // archive's own order, which the index is too.
        const bool sevenZip = suffixOf(archiveName) == ".7z";
        pom2::SevenZipArchive seven;
        std::vector<pom2::ZipEntry> entries;
        std::string failure;
        if (sevenZip) {
            // kMaxUnpacked bounds each block and every decode in all: a few
            // KB of archive can name thousands of blocks of 256 MiB each.
            if (!seven.open(bytes, failure, kMaxUnpacked, kMaxEntries)) {
                error = hostLeafName(archiveName) + ": " + failure;
                return {};
            }
            for (std::size_t i = 0; i < seven.entries().size(); ++i)
                if (!seven.entries()[i].directory) entries.push_back({seven.entries()[i].name, i});
        } else if (!pom2::listZipEntries(bytes, entries, failure)) {
            error = hostLeafName(archiveName) + ": " + failure;
            return {};
        }
        if (entries.size() > kMaxEntries) {
            error = hostLeafName(archiveName) + " holds too many files";
            return {};
        }
        // By path, so the same members give the same names however the zip
        // orders them ("GAME.DSK" and "GAME (2).DSK" do not swap on a repack).
        // Before the sort: the first spelling, in the zip's own order, of
        // each name that differs from another by case only.
        std::map<std::string, std::pair<std::size_t, std::string>> firstSpelling;
        for (const auto& entry : entries) {
            const auto leaf = leafName(entry.name);
            if (leaf.empty()) continue;
            auto [it, fresh] = firstSpelling.try_emplace(nameKey(leaf), entry.centralOffset, leaf);
            if (!fresh && entry.centralOffset < it->second.first) it->second = {entry.centralOffset, leaf};
        }
        std::stable_sort(entries.begin(), entries.end(), [](const pom2::ZipEntry& a, const pom2::ZipEntry& b) {
            const auto ka = memberKey(a.name), kb = memberKey(b.name);
            return ka != kb ? ka < kb : a.name < b.name;
        });
        // What the loop below may read, for the .7z's block keeping: the
        // members it does not skip on their name. Only a hint — a ShrinkIt
        // that holds several disks reaches the 64-disk cap sooner, one that
        // fails later — so a member outside it is still read, by itself.
        std::vector<std::size_t> wanted;
        if (sevenZip) {
            std::size_t diskLike = 0;
            for (const auto& entry : entries) {
                const auto leaf = leafName(entry.name);
                const auto kind = kindOf(leaf);
                if (leaf.empty() || leaf.front() == '.' || kind == Kind::None) continue;
                if ((kind == Kind::Disk || kind == Kind::Exchange) && diskLike++ >= kMaxDisks) continue;
                wanted.push_back(entry.centralOffset);
            }
        }
        SevenZipMembers sevenMembers(seven, wanted);
        for (const auto& entry : entries) {
            const auto leaf = leafName(entry.name);
            const auto kind = kindOf(leaf);
            if (leaf.empty() || leaf.front() == '.' || kind == Kind::None) continue;
            if ((kind == Kind::Disk || kind == Kind::Exchange) && disks.size() >= kMaxDisks) {
                skip(hostLeafName(archiveName) + " holds more than 64 disks: the others were left out");
                continue;
            }
            std::vector<std::uint8_t> out;
            const bool read = sevenZip ? sevenMembers.read(entry.centralOffset, out, failure)
                                       : pom2::readZipEntry(bytes, entry, out, failure, kMaxMember);
            if (!read) {
                skip(hostLeafName(leaf) + ": " + failure);   // an extra that cannot be read: the disks still load
                continue;
            }
            if (kind == Kind::Disk && out.empty()) {
                skip(hostLeafName(leaf) + " is empty");
                continue;
            }
            if (kind == Kind::Exchange) {
                std::string converted;
                std::vector<std::string> raw;
                auto paths = convertExchange(unpack, leaf, out, converted, &raw,
                                             notes ? &notes->previousForm : nullptr);
                if (!converted.empty()) {
                    if (unpack.unpacked > kMaxUnpacked) { error = converted; return {}; }
                    skip(converted);
                    continue;
                }
                if (!paths.empty()) remember(entry.name, pom2::utf8(paths.front().filename()));
                for (std::size_t i = 0; i < paths.size(); ++i) noteLegacy(paths[i], raw[i]);
                for (auto& path : paths) disks.push_back(std::move(path));
                continue;
            }
            const auto name = unpack.claim(hostSafeLeaf(leaf));
            if (!unpack.write(name, out, error, kind == Kind::Playlist)) {
                if (unpack.unpacked > kMaxUnpacked) return {};
                skip(error);   // a name this host refuses, a full disk: the other members still load
                error.clear();
                continue;
            }
            remember(entry.name, name);
            if (kind == Kind::Playlist && entry.centralOffset < firstPlaylistAt) {
                // v1.2.3 took the first playlist of the zip, not of the sort.
                firstPlaylistAt = entry.centralOffset;
                playlists.insert(playlists.begin(), {unpack.folder / pom2::fsPath(name), entry.name});
            } else {
                keep(kind, unpack.folder / pom2::fsPath(name), entry.name);
            }
            noteLegacy(unpack.folder / pom2::fsPath(name), leaf);
            if (notes) {
                const auto twin = firstSpelling.find(nameKey(leaf));
                if (twin != firstSpelling.end() && twin->second.second != leaf)
                    notes->legacyTwin[unpack.folder / pom2::fsPath(name)] = legacyPath(twin->second.second);
            }
        }
    }

    // The playlist written for several disks: its name claimed before the
    // cleanup below, and v1.2.3's ("<archive>.m3u") noted for its saves.
    const auto generatedList = unpack.folder / pom2::fsPath(unpack.claim(hostSafeLeaf(pom2::utf8(archive.stem()) + ".m3u")));
    noteLegacy(generatedList, pom2::utf8(archive.stem()) + ".m3u");
    // Files a previous archive at this path left, which this one did not
    // write. Kept: what the core itself leaves beside a disk played in place
    // (a diverted ".guest-" copy, a ".recovered" surface, a temporary of a
    // write in flight, locks and records).
    {
        std::vector<fs::path> stale;
        for (fs::directory_iterator it(unpack.folder, status), end; !status && it != end; it.increment(status)) {
            const auto name = pom2::utf8(it->path().filename());
            std::error_code ignored;
            const bool ours = name == ".archive" || unpack.taken.count(nameKey(name)) ||
                              name.find(".guest-") != std::string::npos || name.find(".recovered") != std::string::npos ||
                              name.find(".pom2tmp") != std::string::npos || suffixOf(name) == ".lock" ||
                              suffixOf(name) == ".source";
            if (!ours && fs::is_regular_file(it->symlink_status(ignored))) stale.push_back(it->path());
        }
        for (const auto& path : stale) fs::remove(path, status);
    }
    if (notes && !unpack.firstFailure.empty()) notes->notice = unpack.firstFailure;
    if (!unpack.unchanged) {
        std::vector<std::uint8_t> record(archiveHash.begin(), archiveHash.end());
        record.push_back('\n');
        writeMember(marker, record, false, error);
        error.clear();   // only an optimisation: a missing marker unpacks again next time
    }

    // The zip's own playlist, when it names disks the zip holds: its entries
    // become the names they were written under, "./" first so that a name
    // starting with '#' or a blank is a disk, not a comment.
    if (!playlists.empty()) {
        const auto& [path, member] = playlists.front();
        const auto slash = member.find_last_of("/\\");
        const std::string base = slash == std::string::npos ? std::string() : member.substr(0, slash + 1);
        std::string text, rewritten, pendingInfo;
        if (pom2::readWholeFile(path, text, kMaxMember) != pom2::FileRead::Ok) {
            error = "Cannot read playlist " + pom2::utf8(path);
            return {};
        }
        const auto omit = [&] {
            pendingInfo.clear();
            if (notes && notes->notice.empty())
                notes->notice = "Skipped invalid, missing or ambiguous playlist entries";
        };
        std::size_t mapped = 0;
        std::string_view line;
        for (playlist::Lines lines(text); lines.next(line);) {
            if (line.empty()) continue;
            if (line.find('\0') != std::string_view::npos) { omit(); continue; }
            if (line.substr(0, 8) == "#EXTINF:") { pendingInfo = std::string(line) + "\n"; continue; }
            if (line.front() == '#') { rewritten.append(line).push_back('\n'); continue; }
            const auto bar = line.find('|');
            const std::string entry(playlist::trim(line.substr(0, bar)));
            if (entry.empty()) { omit(); continue; }
            const auto key = memberKey(base + entry, false);
            std::string leaf;
            if (auto exact = writtenExact.find(key); exact != writtenExact.end())
                leaf = exact->second;
            else if (auto match = written.find(nameKey(archiveNameUtf8(key))); match != written.end())
                leaf = match->second;
            if (leaf.empty() || kindOf(leaf) != Kind::Disk) { omit(); continue; }
            if (++mapped > playlist::maxDisks) {
                error = "Too many disks in playlist " + pom2::utf8(path);
                return {};
            }
            rewritten += pendingInfo + "./" + leaf;
            if (bar != std::string_view::npos) rewritten.append(line.substr(bar));
            rewritten.push_back('\n');
            pendingInfo.clear();
        }
        if (mapped) {
            if (!writeMember(path, std::vector<std::uint8_t>(rewritten.begin(), rewritten.end()), false, error))
                return {};
            return path;
        }
        // A playlist that names nothing the zip holds: the disks themselves.
    }
    if (disks.empty()) {
        if (!programs.empty() || !tapes.empty()) {
            auto& found = programs.empty() ? tapes : programs;
            std::sort(found.begin(), found.end(), [](const fs::path& a, const fs::path& b) {
                return naturalLess(pom2::utf8(a.filename()), pom2::utf8(b.filename()));
            });
            return found.front();
        }
        error = unpack.firstFailure.empty() ? hostLeafName(archiveName) + " holds no Apple II disk image"
                                            : unpack.firstFailure;
        return {};
    }
    if (disks.size() == 1) return disks.front();
    // Several disks: a playlist in natural order, so Disc Control can swap them.
    std::sort(disks.begin(), disks.end(), [](const fs::path& a, const fs::path& b) {
        return naturalLess(pom2::utf8(a.filename()), pom2::utf8(b.filename()));
    });
    disks.erase(std::unique(disks.begin(), disks.end()), disks.end());
    std::string playlist;
    for (const auto& disk : disks) playlist += "./" + pom2::utf8(disk.filename()) + "\n";
    if (!writeMember(generatedList, std::vector<std::uint8_t>(playlist.begin(), playlist.end()), false, error))
        return {};
    return generatedList;
}

} // namespace pom2::libretro
