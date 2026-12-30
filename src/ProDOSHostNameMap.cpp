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
#include "Logger.h"
#include "Utf8Path.h"

#include <cctype>
#include <cstdio>
#include <fstream>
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

// Neither a regular file nor a directory: a FIFO, a device, a socket — or a
// link to one. Opening one to read can block for ever. The link is FOLLOWED
// (fs::status): `symlink_status` saw a link to a FIFO as a link, and the
// write-back's text probe then opened the FIFO and waited for a writer inside
// the commit every block image waits behind (bug hunt 2026-12-22). A dangling
// link is no special file: nothing is there to open.
bool hostSpecialFile(const fs::path& p)
{
    std::error_code ec;
    const auto st = fs::status(p, ec);
    return !ec && fs::exists(st) && !fs::is_regular_file(st) && !fs::is_directory(st);
}

// The guest's ProDOS access byte, carried onto the host file as its
// read-only bit — the inverse of the build's `pf.access` (ProDOSVolume.cpp:
// $01 when the host file is read-only). Until 2026-11-01 the write-back dropped +$1E, so a
// guest LOCK never reached the host and an UNLOCK could not take effect
// (`writeFileAtomic` keeps the original's mode). Write-protection is the host
// read-only bit, the `MediaNotch.h` rule one level down: no `,attr` in the
// host name, the state lives where every other tool sees it.
//
// [B] ProDOS 8 Technical Reference Manual § B.4.2.3, Fig. B-14 (p. 172,
// page image of the typeset edition): the access byte, directory entry +$1E —
// bit 7 D(estroy), 6 R(e)N(ame), 5 B(ackup), 1 W(rite), 0 R(ead), bits 2-4
// reserved, 1 = enabled. [B] Same manual § 4.4.1 CREATE (text layer): "If
// the file is destroy, rename, and write enabled, it is unlocked. If all
// three are disabled, it is locked"; $E3 is "full access", $C3 the usual
// value. Only W is modelled: the host has no rename or destroy bit. Nothing
// changes when the bits already agree.
void applyAccessByteToHost(const fs::path& dest, std::uint8_t access)
{
    constexpr fs::perms kWriteBits = fs::perms::owner_write |
                                     fs::perms::group_write |
                                     fs::perms::others_write;
    const bool guestLocked = (access & 0x02) == 0;

    std::error_code pec;
    const auto perms = fs::status(dest, pec).permissions();
    if (pec) return;                       // gone or unreadable: not ours to fix
    const bool hostLocked = (perms & kWriteBits) == fs::perms::none;
    if (hostLocked == guestLocked) return;

    std::error_code sec;
    if (guestLocked) {
        fs::permissions(dest, kWriteBits, fs::perm_options::remove, sec);
    } else {
        // Give back only what the host's own read bits justify: a 0400 file
        // becomes 0600, not 0666. `owner_write` alone would strip a group's
        // write access on a shared folder, so each class gets its write bit
        // back iff it can read.
        fs::perms grant = fs::perms::none;
        if ((perms & fs::perms::owner_read)  != fs::perms::none) grant |= fs::perms::owner_write;
        if ((perms & fs::perms::group_read)  != fs::perms::none) grant |= fs::perms::group_write;
        if ((perms & fs::perms::others_read) != fs::perms::none) grant |= fs::perms::others_write;
        if (grant == fs::perms::none) grant = fs::perms::owner_write;
        fs::permissions(dest, grant, fs::perm_options::add, sec);
    }
    if (sec) {
        pom2::log().warn("ProDOSVol", "decode: cannot set the read-only bit on " +
                         pom2::utf8(dest) + " (" + sec.message() + ")");
    }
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
    const bool tagged = stripHostFileTag(stem, type, aux);
    if (!tagged) stem.resize(name.size() - strippedExtensionLength(name));
    // The tag alone, without the extension `nulib2 -ee` adds after it: one that
    // repeats the name's own would no longer match it behind `.1`.
    const std::string tail = name.substr(stem.size(), tagged ? 7 : std::string::npos);
    for (int i = 1; i < 10000; ++i) {
        std::string cand = stem + "." + std::to_string(i) + tail;
        if (take(cand)) return cand;
    }
    return name;                      // pathological — 10 000 clashing entries
}

std::string reserveHostDirName(std::unordered_set<std::string>& used, std::unordered_set<std::string>& folded,
                               const fs::path& parent, const std::string& name, bool exactOnly,
                               const std::function<bool(const std::string&)>& served)
{
    // Something that is no directory, a dangling link included; or, for a
    // suffixed name, the folder of another entry.
    const auto taken = [&](const std::string& leaf) {
        std::error_code ec;
        const fs::path p = parent / pom2::fsPath(leaf);
        if (!fs::exists(fs::symlink_status(p, ec))) return false;
        return !fs::is_directory(p, ec) || (leaf != name && served(leaf));
    };
    if (!taken(name) && used.count(name) == 0 && (exactOnly || folded.count(foldHostCase(name)) == 0))
        return reserveHostName(used, name, &folded, exactOnly);
    // On copies: a name passed over here is still free for the file that has it.
    auto triedUsed = used;
    auto triedFolded = folded;
    std::string leaf = reserveHostName(triedUsed, name, &triedFolded);
    for (int i = 0; i < 10000 && taken(leaf); ++i) leaf = reserveHostName(triedUsed, name, &triedFolded);
    used.insert(leaf);
    folded.insert(foldHostCase(leaf));
    return leaf;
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

bool hostFileHolds(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes)
{
    if (std::error_code ec; !std::filesystem::is_regular_file(path, ec)) return false;   // never open a FIFO
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    in.seekg(0, std::ios::end);
    const auto sz = static_cast<std::size_t>(in.tellg());
    if (sz != bytes.size()) return false;
    std::vector<std::uint8_t> have(sz);
    in.seekg(0, std::ios::beg);
    in.read(reinterpret_cast<char*>(have.data()), static_cast<std::streamsize>(sz));
    return in && have == bytes;
}

}  // namespace pom2
