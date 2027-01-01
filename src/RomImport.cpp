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

#include "RomImport.h"
#include "ZipMember.h"

#include "Logger.h"
#include "ResourcePaths.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string_view>

namespace fs = std::filesystem;

namespace pom2 {

namespace {

bool readBounded(const fs::path& path, std::size_t cap,
                 std::vector<std::uint8_t>& out, std::string& err)
{
    std::error_code ec;
    const auto n = fs::file_size(path, ec);
    if (ec) { err = "cannot stat: " + ec.message(); return false; }
    if (n > cap) {
        err = std::to_string(n) + " bytes — too large to be a ROM";
        return false;
    }
    std::ifstream f(path, std::ios::binary);
    if (!f) { err = "cannot read"; return false; }
    out.resize(static_cast<std::size_t>(n));
    if (n && !f.read(reinterpret_cast<char*>(out.data()),
                     static_cast<std::streamsize>(n))) {
        err = "short read";
        return false;
    }
    return true;
}

bool hasZipExtension(const fs::path& p)
{
    std::string ext = pom2::utf8(p.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".zip";
}

bool looksLikeZip(const std::vector<std::uint8_t>& b)
{
    return b.size() >= 4 && b[0] == 'P' && b[1] == 'K' && b[2] == 3 && b[3] == 4;
}

struct Found {
    const RomFetchEntry*      entry;
    std::string               source;
    std::vector<std::uint8_t> bytes;
};

// Appletini publishes the SSI-263A's 512 active bytes as readmemh text.
// Reconstruct the zero-padded EPROM image before checking the catalog digest.
std::vector<std::uint8_t> speechRomImage(const std::vector<std::uint8_t>& input)
{
    if (input.size() < 512 * 2 || input.size() > 16384) return {};
    std::istringstream lines(std::string(input.begin(), input.end()));
    std::vector<std::uint8_t> image;
    std::string line;
    while (std::getline(lines, line)) {
        const auto comment = line.find("//");
        if (comment != std::string::npos) line.resize(comment);
        std::istringstream fields(line);
        std::string token;
        while (fields >> token) {
            unsigned byte = 0;
            const auto end = token.data() + token.size();
            const auto result = std::from_chars(token.data(), end, byte, 16);
            if (token.size() != 2 || result.ec != std::errc{} || result.ptr != end ||
                image.size() == 512) return {};
            image.push_back(static_cast<std::uint8_t>(byte));
        }
    }
    if (image.size() != 512) return {};
    image.resize(2048, 0);
    return image;
}

void scanDump(const std::vector<std::uint8_t>& bytes, const std::string& source,
              std::vector<Found>& found)
{
    const auto matches = identifyRom(bytes);
    for (const auto* e : matches) found.push_back({e, source, bytes});
    if (!matches.empty()) return;

    auto image = speechRomImage(bytes);
    for (const auto* e : identifyRom(image)) {
        if (std::string_view(e->destRel) == "roms/ssi263a.bin")
            found.push_back({e, source, std::move(image)});
    }
}

// The ][ and ][+ firmware as MAME keeps it: one file per 2 KB chip, $D000 to
// $FFFF. The download has these images whole, so the catalogue has no recipe.
// [D] MAME apple2.cpp ROM_START(apple2), ROM_START(apple2p) @ mame0287 — names
// and order; the SHA-256 of the assembled image decides.
struct ChipSet { const char* destRel; const char* chips[6]; };
constexpr ChipSet kChipSets[] = {
    { "roms/apple2.rom", { "341-0011.d0", "341-0012.d8", "341-0013.e0",
                           "341-0014.e8", "341-0015.f0", "341-0020-00.f8" } },
    // $D800 was an empty socket; the dump POM2 knows holds the 341-0012 there,
    // which only a merged set carries (under apple2jp/).
    { "roms/apple2o.rom", { "341-0016-00.d0", "341-0012.d8", "341-0001-00.e0",
                            "341-0002-00.e8", "341-0003-00.f0", "341-0004-00.f8" } },
};

/// Every catalogued dump inside one archive: each member on its own, then
/// the images built by concatenating members.
void scanArchive(const std::vector<std::uint8_t>& zip, const std::string& name,
                 std::vector<Found>& found, std::string& err)
{
    std::uintmax_t unpacked = 0;
    if (!zipUnpackedSizeWithinCap(zip, unpacked, err)) return;
    // Entries, not names: reading each by name walked the whole central
    // directory again per member — 65 535 of them froze the UI ~70 s (bug
    // hunt 2026-11-17). The first entry of a name wins, as by name.
    std::vector<ZipEntry> entries;
    if (!listZipEntries(zip, entries, err)) return;
    std::map<std::string, const ZipEntry*> have;
    for (const auto& z : entries) have.emplace(z.name, &z);

    for (const auto& z : entries) {
        const std::string& m = z.name;
        if (m.empty() || m.back() == '/') continue;
        std::vector<std::uint8_t> bytes;
        std::string memberErr;
        // A member too big, encrypted or damaged is simply not a ROM we know.
        if (!readZipEntry(zip, z, bytes, memberErr, kMaxRomImportFileBytes))
            continue;
        scanDump(bytes, name + ":" + m, found);
    }

    for (const auto& e : romFetchCatalog()) {
        if (!e.zipMember || !e.zipConcat || !have.count(e.zipMember)) continue;
        std::vector<std::uint8_t> bytes;
        std::string memberErr;
        bool ok = readZipEntry(zip, *have.at(e.zipMember), bytes, memberErr,
                               kMaxRomImportFileBytes);
        std::string source = name + ":" + e.zipMember;
        for (const char* const* m = e.zipConcat; ok && *m; ++m) {
            std::vector<std::uint8_t> more;
            const auto part = have.find(*m);
            ok = part != have.end() &&
                 readZipEntry(zip, *part->second, more, memberErr, kMaxRomImportFileBytes);
            bytes.insert(bytes.end(), more.begin(), more.end());
            source += std::string("+") + *m;
        }
        if (!ok) continue;
        const auto ids = identifyRom(bytes);
        if (std::find(ids.begin(), ids.end(), &e) != ids.end())
            found.push_back({ &e, source, std::move(bytes) });
    }

    // By the name alone: a merged set keeps a clone's chips in its own folder.
    std::map<std::string, const ZipEntry*> chips;
    for (const auto& z : entries) chips.emplace(z.name.substr(z.name.find_last_of('/') + 1), &z);
    for (const ChipSet& set : kChipSets) {
        std::vector<std::uint8_t> bytes;
        std::string memberErr;
        bool ok = true;
        for (const char* chip : set.chips) {
            std::vector<std::uint8_t> more;
            const auto part = chips.find(chip);
            ok = ok && part != chips.end() &&
                 readZipEntry(zip, *part->second, more, memberErr, kMaxRomImportFileBytes);
            bytes.insert(bytes.end(), more.begin(), more.end());
        }
        if (!ok) continue;
        for (const auto* e : identifyRom(bytes))
            if (std::string_view(e->destRel) == set.destRel)
                found.push_back({ e, name + ":" + set.chips[0] + "...", bytes });
    }
}

void install(const Found& f, const fs::path& destRoot, RomImportItem& item)
{
    item.source  = f.source;
    item.destRel = f.entry->destRel;
    item.label   = f.entry->label;

    // Already what the machine loads: nothing to write, nothing to back up.
    const std::string resolved = findResource(f.entry->destRel);
    if (!resolved.empty()) {
        std::vector<std::uint8_t> cur;
        std::string readErr;
        if (readBounded(pom2::fsPath(resolved), kMaxRomImportFileBytes, cur, readErr) &&
            cur == f.bytes) {
            item.alreadyPresent = true;
            item.installedAt    = resolved;
            return;
        }
    }

    const fs::path dest = pom2::romInstallTarget(f.entry->destRel, destRoot);   // as the download
    std::string err;
    if (!installFetchedRom(dest, *f.entry, f.bytes, err, item.backup)) {
        item.error = err;
        return;
    }
    // Saved is not USED: an earlier search root that could not be the
    // destination still wins findResource (the same check the fetch makes).
    const std::string now = findResource(f.entry->destRel);
    std::error_code eqEc;
    if (!now.empty() && !fs::equivalent(pom2::fsPath(now), dest, eqEc)) {
        item.error = "saved " + pom2::utf8(dest) + ", but " + now +
                     " is found first — remove or replace it";
        return;
    }
    item.installedAt = pom2::utf8(dest);
}

}  // namespace

std::vector<const RomFetchEntry*> identifyRom(const std::vector<std::uint8_t>& bytes)
{
    std::vector<const RomFetchEntry*> out;
    if (bytes.empty()) return out;
    std::string digest;   // computed once, and only if a size matches
    for (const auto& e : romFetchCatalog()) {
        if (!e.expectedSha256 || !*e.expectedSha256) continue;
        if (e.expectedSize && bytes.size() != e.expectedSize) continue;
        if (digest.empty()) digest = sha256Hex(bytes.data(), bytes.size());
        if (digest == e.expectedSha256) out.push_back(&e);
    }
    return out;
}

bool romImportCandidate(const fs::path& path)
{
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return false;
    if (hasZipExtension(path)) return true;
    const auto n = fs::file_size(path, ec);
    return !ec && n > 0 && n <= kMaxRomImportFileBytes;
}

RomImportResult importRoms(const std::vector<fs::path>& inputs,
                           const fs::path& destRoot)
{
    RomImportResult r;
    std::vector<Found> found;

    for (const auto& in : inputs) {
        const std::string name = pom2::utf8(in.filename());
        const std::size_t before = found.size();
        std::vector<std::uint8_t> bytes;
        std::string err;
        const std::size_t cap = hasZipExtension(in) ? kMaxUnpackedZipBytes
                                                    : kMaxRomImportFileBytes;
        if (!readBounded(in, cap, bytes, err)) {
            r.unrecognised.push_back(name + " (" + err + ")");
            continue;
        }
        if (looksLikeZip(bytes)) {
            scanArchive(bytes, name, found, err);
        } else {
            scanDump(bytes, name, found);
        }
        if (found.size() == before)
            r.unrecognised.push_back(err.empty() ? name : name + " (" + err + ")");
    }

    std::set<std::string> done;
    for (const auto& f : found) {
        if (!done.insert(f.entry->destRel).second) continue;
        RomImportItem item;
        install(f, destRoot, item);
        if (!item.error.empty()) {
            ++r.failed;
            log().warn("ROM", "import of " + item.source + " as " +
                       item.destRel + " refused: " + item.error);
        } else if (item.alreadyPresent) {
            ++r.alreadyPresent;
        } else {
            ++r.installed;
            log().info("ROM", "imported " + item.source + " as " + item.installedAt +
                       (item.backup.empty() ? std::string()
                                            : " (previous file kept as " + item.backup + ")"));
        }
        r.items.push_back(std::move(item));
    }

    if (r.items.empty()) {
        r.summary = "No known ROM dump in " +
                    (inputs.size() == 1 ? pom2::utf8(inputs.front().filename())
                                        : std::to_string(inputs.size()) + " files") +
                    " — POM2 only installs dumps it can identify.";
        // Why, when it could not be read at all.
        if (inputs.size() == 1 && !r.unrecognised.empty() &&
            r.unrecognised.front().find(" (") != std::string::npos)
            r.summary = "Not imported: " + r.unrecognised.front() + ".";
    } else {
        r.summary = "ROM import: " + std::to_string(r.installed) + " installed";
        if (r.alreadyPresent) r.summary += ", " + std::to_string(r.alreadyPresent) + " already present";
        if (r.failed)         r.summary += ", " + std::to_string(r.failed) + " refused";
        if (!r.unrecognised.empty())
            r.summary += ", " + std::to_string(r.unrecognised.size()) + " unrecognised";
        r.summary += r.installed ? " — a running machine takes it at the next profile switch or restart."
                                 : ".";
        const auto kept = std::count_if(r.items.begin(), r.items.end(),
                                        [](const RomImportItem& i) { return !i.backup.empty(); });
        if (kept) r.summary += " " + std::to_string(kept) + " replaced a different file, kept in " +
                               displayPath(replacedRomsDir()) + ".";
    }
    return r;
}

}  // namespace pom2
