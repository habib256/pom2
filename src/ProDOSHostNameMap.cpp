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

#include "ProDOSHostNameMap.h"
#include "HostFileTag.h"
#include "Utf8Path.h"

#include <cctype>
#include <cstdio>
#include <mutex>

namespace fs = std::filesystem;

namespace pom2 {

namespace {
std::mutex registryMutex;
// Keyed by hostNameMapKey(folder), not the raw string: "/x/f" and "/x/f/"
// (or "/x/./f") are one folder, and a build recorded under one spelling and
// taken under another missed its entry and leaked it (MED-5, bug hunt
// 2026-11-01 round 2). All callers pass one string today; the key makes it
// not matter.
std::map<std::string, fs::file_time_type> scanStarts;                  // folder -> last build's start
std::map<std::string, std::shared_ptr<const HostNameMap>> nameMaps;   // folder -> last build's names
}  // namespace

// Neither a regular file, a directory nor a symlink: a FIFO, a device, a
// socket. Opening one to read can block for ever.
bool hostSpecialFile(const fs::path& p)
{
    std::error_code ec;
    const auto st = fs::symlink_status(p, ec);
    return !ec && fs::exists(st) && !fs::is_regular_file(st) && !fs::is_directory(st) &&
           !fs::is_symlink(st);
}

std::string hostNameMapKey(const fs::path& dir)
{
    // pom2::utf8, not generic_u8string(): on Windows that one THROWS on a
    // path holding a lone surrogate, with no catch on the mount path.
    std::string k = pom2::utf8(dir.lexically_normal());
    for (char& c : k) if (c == '\\') c = '/';
    while (k.size() > 1 && k.back() == '/') k.pop_back();
    return k;
}

std::uint64_t hostNameMapHash(const std::vector<std::uint8_t>& bytes)
{
    std::uint64_t h = 0xCBF29CE484222325ull;
    for (std::uint8_t c : bytes) { h ^= c; h *= 0x100000001B3ull; }
    return h;
}

SyncedState readSynced(const std::set<std::string>* sticky, const std::string& id)
{
    // NUL id NUL, 16 hex digits, L or U, 16 hex digits or dashes, the name.
    const std::string prefix = std::string(1, '\0') + id + '\0';
    if (!sticky) return {};
    const auto it = sticky->lower_bound(prefix);
    if (it == sticky->end() || it->compare(0, prefix.size(), prefix) != 0 ||
        it->size() < prefix.size() + 33) return {};
    const std::string s = it->substr(prefix.size());
    SyncedState out{true, std::stoull(s.substr(0, 16), nullptr, 16), s[16] == 'L',
                    s[17] != '-', 0, s.substr(33)};
    if (out.hasHostHash) out.hostHash = std::stoull(s.substr(17, 16), nullptr, 16);
    return out;
}

void writeSynced(std::set<std::string>* sticky, const std::string& id, const SyncedState& state)
{
    const std::string prefix = std::string(1, '\0') + id + '\0';
    if (!sticky) return;
    for (auto it = sticky->lower_bound(prefix);
         it != sticky->end() && it->compare(0, prefix.size(), prefix) == 0;)
        it = sticky->erase(it);
    char text[40];
    std::snprintf(text, sizeof text, "%016llx%c", static_cast<unsigned long long>(state.hash),
                  state.locked ? 'L' : 'U');
    std::string value = prefix + text;
    std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(state.hostHash));
    value += state.hasHostHash ? text : std::string(16, '-');
    sticky->insert(value + state.leaf);
}

// Reserve `name` as a host filename inside one decoded directory, returning
// the name actually to use.
//
// TWO ProDOS entries can want ONE host name: the decode strips trailing dots,
// so `README` and `README.` (which the build itself mints from `README` +
// `README!`, and the guest can create) both come out as `README`, and the
// second write silently replaced the first. Names are therefore unique per
// decoded directory and a clash gets a numeric suffix. `used` covers THIS
// pass only, never what is on disk, so re-decoding an unchanged volume lands
// on the same names instead of growing a new `.1` every time.
static std::string foldHostCase(std::string s)
{
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// `folded` (optional) also refuses a name that differs from one already
// reserved only in CASE. Two NEW guest files `HELLO` (TXT) and `HELLO.TXT`
// (TXT) compose `HELLO.txt` and `HELLO.TXT`: on macOS / Windows the second
// write landed on the first file — just stamped, so newer than the mount —
// and went to .pom2-conflicts/ for good; on Linux the next build swapped
// their contents (bug hunt 2026-10-23). A name going back to its OWN host
// file is `exactOnly` (still recorded in `folded`): a case-sensitive folder
// may hold `Foo.txt` and `FOO.TXT` as two files, each going back home.
std::string reserveHostName(std::unordered_set<std::string>& used,
                            const std::string& name,
                            std::unordered_set<std::string>* folded,
                            bool exactOnly)
{
    auto take = [&](const std::string& cand) {
        if (used.count(cand) ||
            (folded && !exactOnly && folded->count(foldHostCase(cand))))
            return false;
        used.insert(cand);
        if (folded) folded->insert(foldHostCase(cand));
        return true;
    };
    if (take(name)) return name;
    // Before the tag or the extension that carries the type: `NOTES.1.txt`,
    // `PIC.1#062000`. After it, the copy came back as a typeless BIN.
    std::string stem = name;
    std::uint8_t type = 0;
    std::uint16_t aux = 0;
    if (!stripHostFileTag(stem, type, aux))
        stem.resize(name.size() - strippedExtensionLength(name));
    const std::string tail = name.substr(stem.size());
    for (int i = 1; i < 10000; ++i) {
        std::string cand = stem + "." + std::to_string(i) + tail;
        if (take(cand)) return cand;
    }
    return name;                      // pathological — 10 000 clashing entries
}

void recordFolderScanStart(const std::string& hostFolder)
{
    std::lock_guard<std::mutex> lk(registryMutex);
    scanStarts[hostNameMapKey(pom2::fsPath(hostFolder))] = fs::file_time_type::clock::now();
}

void recordFolderNameMap(const std::string& hostFolder, std::shared_ptr<const HostNameMap> map)
{
    std::lock_guard<std::mutex> lk(registryMutex);
    nameMaps[hostNameMapKey(pom2::fsPath(hostFolder))] = std::move(map);
}

std::optional<fs::file_time_type> takeFolderScanStart(const std::string& hostFolder)
{
    std::lock_guard<std::mutex> lk(registryMutex);
    const auto it = scanStarts.find(hostNameMapKey(pom2::fsPath(hostFolder)));
    if (it == scanStarts.end()) return std::nullopt;
    const auto t = it->second;
    scanStarts.erase(it);
    return t;
}

std::shared_ptr<const HostNameMap> takeFolderNameMap(const std::string& hostFolder)
{
    std::lock_guard<std::mutex> lk(registryMutex);
    const auto it = nameMaps.find(hostNameMapKey(pom2::fsPath(hostFolder)));
    if (it == nameMaps.end()) return nullptr;
    auto m = std::move(it->second);
    nameMaps.erase(it);
    return m;
}

}  // namespace pom2
