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

// MediaSource — see MediaSource.h.

#include "MediaSource.h"

#include "ExchangeMedia.h"

#include "AtomicFileReplace.h"
#include "ChildProcess.h"
#include "Logger.h"
#include "MediaAutosave.h"
#include "ResourcePaths.h"
#include "SevenZipArchive.h"
#include "Sha256.h"
#include "ZipMember.h"
#include "Utf8Path.h"
#include "SocketUtil.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fs = std::filesystem;

namespace pom2 {

namespace {

// The largest image POM2 mounts: a 32 MB ProDOS volume, with room for a
// 2MG header and the cache's own name. Bigger is not a disk.
constexpr std::size_t kMaxImageBytes = 34u * 1024u * 1024u;
// The largest solid block a .7z may unpack (SevenZipArchive.h): a 7z decodes
// a block whole, and one block may hold every disk of a set.
constexpr std::size_t kMaxSolidBlockBytes = 256u * 1024u * 1024u;

std::string lower(std::string s)
{
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool endsWith(const std::string& s, const char* suffix)
{
    const std::string x(suffix);
    return s.size() >= x.size() && s.compare(s.size() - x.size(), x.size(), x) == 0;
}

// The cache key of a source: SHA-256 of its exact spelling, 128 bits of it
// in hex. It was a 32-bit FNV-1a, and a hit opens no socket: a URL padded
// until its hash matched a genuine one's, fetched first, was served in its
// place for good (bug hunt 2026-11-07). TnfsMedia.cpp keys on the SHA-256 of host,
// port and path.
std::string key(const std::string& s)
{
    return sha256Hex(reinterpret_cast<const std::uint8_t*>(s.data()), s.size()).substr(0, 32);
}

// The key before 2026-11-07. Read only to carry an existing cache copy — and
// the guest's writes in it — over to its new name; nothing is created under it.
std::string legacyKey(const std::string& s)
{
    uint32_t h = 2166136261u;
    for (unsigned char c : s) h = (h ^ c) * 16777619u;
    char b[9];
    std::snprintf(b, sizeof b, "%08x", h);
    return b;
}

std::string fileKey(const std::string& path);   // below

// The disks `resolveExchange` converted out of a ShrinkIt, DiskCopy or A2R
// file cached at `copy`, and the copies a commit set aside beside them. Their
// key is that file's PATH (`fileKey`), not its archive's: renamed, the file
// was converted afresh under a new key, and the guest's saves stayed in
// disks nothing opened again. False when the cache cannot be listed.
bool convertedCopies(const fs::path& copy, std::vector<fs::path>& out, std::error_code& ec)
{
    out.clear();
    if (!fs::is_regular_file(copy, ec) || ec || !isExchangeMedia(pom2::utf8(copy))) return !ec;
    const std::string prefix = key(fileKey(pom2::utf8(copy))) + "-";
    for (fs::directory_iterator it(copy.parent_path(), ec), end; !ec && it != end; it.increment(ec))
        if (pom2::utf8(it->path().filename()).rfind(prefix, 0) == 0) out.push_back(it->path());
    return !ec;
}

// Whether a drive holds the cache copy `copy`, or a disk converted out of it:
// a ShrinkIt archive is never in a drive itself, its disks are. In doubt, yes.
bool cacheCopyInUse(const fs::path& copy)
{
    if (pom2::mediaFileIsMounted(pom2::utf8(copy))) return true;
    std::vector<fs::path> converted;
    std::error_code ec;
    if (!convertedCopies(copy, converted, ec)) return true;
    for (const auto& disk : converted)
        if (pom2::mediaFileIsMounted(pom2::utf8(disk))) return true;
    return false;
}

// Renames the cache copy `from` to the free name `to`, and the disks
// converted out of it to the names a conversion of `to` takes, so they keep
// the guest's saves. All or nothing: a rename refused half-way puts back what
// had moved. A converted name already taken at `to`'s key is left alone.
bool moveCacheCopy(const fs::path& from, const fs::path& to, std::error_code& ec)
{
    std::vector<fs::path> converted;
    if (!convertedCopies(from, converted, ec)) return false;
    const std::size_t keyed = 33;   // a key's 32 hex digits and its '-'
    fs::rename(from, to, ec);
    if (ec || converted.empty()) return !ec;
    // The key read off the renamed file itself, as the next conversion reads
    // it (a host may store the name in another form than it was given).
    const std::string newPrefix = key(fileKey(pom2::utf8(to))) + "-";
    std::vector<std::pair<fs::path, fs::path>> moved;
    for (const auto& disk : converted) {
        const fs::path target = disk.parent_path() / pom2::fsPath(newPrefix + pom2::utf8(disk.filename()).substr(keyed));
        std::error_code tec;
        const bool taken = fs::exists(target, tec);
        if (!tec && taken) continue;
        if (!tec) fs::rename(disk, target, tec);
        if (tec) {
            ec = tec;
            std::error_code back;
            for (auto it = moved.rbegin(); it != moved.rend(); ++it) fs::rename(it->second, it->first, back);
            fs::rename(to, from, back);
            return false;
        }
        moved.push_back({disk, target});
    }
    return true;
}

// The copy to serve for `dest`. With `dest` absent, the copy an older POM2
// made under `legacy` moves there — but never under a drive: renamed while a
// live medium held it, the drive went on saving into a name nothing served
// any more (a sector image's save even failed, its source gone), and every
// later open served the copy without those saves. A copy a drive holds (or a
// disk converted out of it), one this resolve was told to leave, or one whose
// rename fails is served where it stands, and moves at a later open.
fs::path adoptLegacyCopy(const fs::path& legacy, const fs::path& dest, OlderCacheCopies older)
{
    std::error_code ec;
    if (fs::exists(dest, ec) || ec || !fs::is_regular_file(legacy, ec)) return dest;
    if (older == OlderCacheCopies::Leave || cacheCopyInUse(legacy)) return legacy;
    if (moveCacheCopy(legacy, dest, ec)) return dest;
    // Refused: served where it stands — wherever a half-done move left it.
    return fs::is_regular_file(legacy, ec) ? legacy : dest;
}

// The length of the well-formed UTF-8 sequence at `s[i]`, or 0 when the
// bytes there are not one (a stray continuation byte, a truncated or
// overlong sequence, a surrogate, a code point past U+10FFFF).
std::size_t utf8SequenceAt(const std::string& s, std::size_t i)
{
    const auto at = [&](std::size_t k) { return static_cast<unsigned char>(s[k]); };
    const unsigned char b = at(i);
    if (b < 0x80) return 1;
    std::size_t n = 0;
    unsigned char lo = 0x80, hi = 0xBF;   // the second byte's range
    if (b >= 0xC2 && b <= 0xDF) n = 2;
    else if (b >= 0xE0 && b <= 0xEF) { n = 3; if (b == 0xE0) lo = 0xA0; if (b == 0xED) hi = 0x9F; }
    else if (b >= 0xF0 && b <= 0xF4) { n = 4; if (b == 0xF0) lo = 0x90; if (b == 0xF4) hi = 0x8F; }
    else return 0;
    if (i + n > s.size() || at(i + 1) < lo || at(i + 1) > hi) return 0;
    for (std::size_t k = 2; k < n; ++k)
        if ((at(i + k) & 0xC0) != 0x80) return 0;
    return n;
}

// A file name safe on every host, from the last segment of a URL, a path or
// a member. Only a URL has a query or a fragment to drop: in a local path,
// a zip member or a gzip name, '#' and '?' are part of the name (cut there,
// "a#b.dsk.gz" became "a" and the ".gz" erase below ran off its end).
//
// The name goes to the OS as UTF-8 (Utf8Path.h), and a zip written without
// its UTF-8 flag spells "Énigme.dsk" in CP437, a gzip in ISO 8859-1: bytes
// that are not UTF-8. Windows' conversion throws on them, which ended the
// process from a drop, and APFS refuses them ("Illegal byte sequence"). Each
// such byte becomes '_'; a name that is already UTF-8 is unchanged.
std::string safeName(std::string s, bool url = false)
{
    if (url)
        if (const auto q = s.find_first_of("?#"); q != std::string::npos) s.erase(q);
    if (const auto slash = s.find_last_of("/\\"); slash != std::string::npos) s.erase(0, slash + 1);
    std::string out;
    for (std::size_t i = 0; i < s.size();) {
        const char c = s[i];
        const unsigned char u = static_cast<unsigned char>(c);
        if (u >= 0x80) {
            const std::size_t n = utf8SequenceAt(s, i);
            if (n == 0) { out.push_back('_'); ++i; }
            else { out.append(s, i, n); i += n; }
            continue;
        }
        if (u == '%' || u < 0x20 || std::string("<>:\"|?*").find(c) != std::string::npos) out.push_back('_');
        else out.push_back(c);
        ++i;
    }
    return out.empty() ? std::string("image") : out;
}

// The ASCII a code point comes down to in `nameFold`: an accented Latin
// letter its base, a ligature its letters, a sign NFD spells with an ASCII
// one (U+2260 is '=' + U+0338) that one. A run maps consecutive code points
// a letter each; any other entry maps one code point to its whole text.
// Generated with Python's unicodedata (Unicode 16.0): each code point's
// NFD, case-folded, NFD again, ASCII kept; plus U+0131, which NTFS
// uppercases to 'I'. Sorted.
struct AsciiFold { char32_t first; const char* text; bool run; };
constexpr AsciiFold kAsciiFold[] = {
    { 0x00C0, "aaaaaa", true }, { 0x00C7, "ceeeeiiii", true }, { 0x00D1, "nooooo", true },
    { 0x00D9, "uuuuy", true }, { 0x00DF, "ss", false }, { 0x00E0, "aaaaaa", true },
    { 0x00E7, "ceeeeiiii", true }, { 0x00F1, "nooooo", true }, { 0x00F9, "uuuuy", true },
    { 0x00FF, "yaaaaaaccccccccdd", true }, { 0x0112, "eeeeeeeeeegggggggghh", true },
    { 0x0128, "iiiiiiiiii", true }, { 0x0134, "jjkk", true }, { 0x0139, "llllll", true },
    { 0x0143, "nnnnnnn", true }, { 0x014C, "oooooo", true },
    { 0x0154, "rrrrrrsssssssstttt", true }, { 0x0168, "uuuuuuuuuuuuwwyyyzzzzzzs", true },
    { 0x01A0, "oo", true }, { 0x01AF, "uu", true }, { 0x01CD, "aaiioouuuuuuuuuu", true },
    { 0x01DE, "aaaa", true }, { 0x01E6, "ggkkoooo", true }, { 0x01F0, "j", true },
    { 0x01F4, "gg", true }, { 0x01F8, "nnaa", true },
    { 0x0200, "aaaaeeeeiiiioooorrrruuuusstt", true }, { 0x021E, "hh", true },
    { 0x0226, "aaeeooooooooyy", true }, { 0x037E, ";", true },
    { 0x1E00, "aabbbbbbccddddddddddeeeeeeeeeeffgghhhhhhhhhhiiii", true },
    { 0x1E30, "kkkkkkllllllllmmmmmmnnnnnnnnoooooooopppprrrrrrrr", true },
    { 0x1E60, "ssssssssssttttttttuuuuuuuuuuvvvvwwwwwwwwwwxxxxyy", true },
    { 0x1E90, "zzzzzzhtwyas", true }, { 0x1E9E, "ss", false },
    { 0x1EA0, "aaaaaaaaaaaaaaaaaaaaaaaaeeeeeeeeeeeeeeeeiiiioooo", true },
    { 0x1ED0, "oooooooooooooooooooouuuuuuuuuuuuuuyyyyyyyy", true }, { 0x1FEF, "`", true },
    { 0x212A, "ka", true }, { 0x2260, "=", true }, { 0x226E, "<>", true }, { 0xFB00, "ff", false },
    { 0xFB01, "fi", false }, { 0xFB02, "fl", false }, { 0xFB03, "ffi", false },
    { 0xFB04, "ffl", false }, { 0xFB05, "st", false }, { 0xFB06, "st", false },
};

// What two cache names are told apart by. APFS and HFS+ store a name in any
// case and in either Unicode normal form ("Été" composed, or "E" + U+0301)
// as ONE file, NTFS a name in any case, accents included: folding ASCII
// alone, two members spelt so shared one cache copy and the second disk was
// never written. Coarser than any of those hosts on purpose — only the
// ASCII a name comes down to counts, every other character is nothing — so
// two names one of them would store as one file always fold alike. Two
// that would not ("Été" and "Ète") cost a "~N" in a name, never a disk.
std::string nameFold(const std::string& name)
{
    std::string out;
    for (std::size_t i = 0; i < name.size();) {
        const unsigned char b = static_cast<unsigned char>(name[i]);
        if (b < 0x80) { out.push_back(char(std::tolower(b))); ++i; continue; }
        const std::size_t n = utf8SequenceAt(name, i);
        if (n == 0) { ++i; continue; }   // not UTF-8: safeName leaves none
        char32_t cp = b & (0xFFu >> (n + 1));
        for (std::size_t k = 1; k < n; ++k) cp = (cp << 6) | (static_cast<unsigned char>(name[i + k]) & 0x3Fu);
        i += n;
        const auto* row = std::upper_bound(std::begin(kAsciiFold), std::end(kAsciiFold), cp,
                                           [](char32_t c, const AsciiFold& f) { return c < f.first; });
        if (row == std::begin(kAsciiFold)) continue;
        --row;
        const std::size_t at = cp - row->first;
        if (!row->run) { if (at == 0) out += row->text; }
        else if (at < std::char_traits<char>::length(row->text)) out.push_back(row->text[at]);
    }
    return out;
}

bool readFile(const fs::path& p, std::vector<uint8_t>& out, std::string& err)
{
    std::error_code ec;
    const auto size = fs::file_size(p, ec);
    if (ec) { err = pom2::utf8(p) + ": " + ec.message(); return false; }
    if (size > 4 * kMaxImageBytes) { err = pom2::utf8(p) + ": too large to be a disk"; return false; }
    std::ifstream f(p, std::ios::binary);
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    // istreambuf_iterator never sets the stream's state: a read that failed
    // partway is seen by its length alone.
    if (out.size() != size) { err = pom2::utf8(p) + ": read failed"; return false; }
    return true;
}

bool writeFile(const fs::path& p, const std::vector<uint8_t>& data, std::string& err)
{
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    const fs::path tmp = tempSiblingPath(p);
    if (!prepareTempPath(tmp, ec)) { err = pom2::utf8(tmp) + ": " + ec.message(); return false; }
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
        // Small images can remain buffered until close: publishing before
        // checking it cached a truncated file after a quota/disk-full error.
        f.close();
        if (!f) { fs::remove(tmp, ec); err = pom2::utf8(tmp) + ": write failed"; return false; }
    }
    if (!replaceMediaFileAtomic(tmp, p, ec)) {
        err = pom2::utf8(p) + ": " + ec.message();
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

std::vector<uint8_t> head(const fs::path& p, std::size_t n = 512)
{
    std::vector<uint8_t> b(n);
    std::ifstream f(p, std::ios::binary);
    f.read(reinterpret_cast<char*>(b.data()), std::streamsize(n));
    b.resize(static_cast<std::size_t>(std::max<std::streamsize>(0, f.gcount())));
    return b;
}

// ── Redirects ─────────────────────────────────────────────────────────────
// curl's `-L --proto-redir =http,https` restricted a redirect's SCHEME, not
// its host: a server could send POM2's own curl to http://127.0.0.1:6503/…,
// which the AI control server reads as a native local client (CLAUDE.md, "The
// guest is inside the loopback perimeter"; bug hunt 2026-12-22). So POM2
// follows each hop itself: one curl per hop without -L, the status and
// Location read from `-D`, the next host checked and, for a name, pinned with
// `--resolve` to the addresses checked (no second lookup to rebind).
#if POM2_HAS_CHILD_PROCESS
constexpr int kMaxRedirects = 5;

struct UrlParts {
    std::string scheme, host, port;   // host lowercased, no brackets; port effective
    bool ok = false;
    std::string why = "not an http(s) address";   // when !ok
};

/// The checks read the host as written, but curl decodes `%31` (and, built
/// with libidn2, maps a full-width digit): `127.0.0.%31` passed as an unknown
/// name, then reached 127.0.0.1, directly or through a proxy on this computer
/// (2026-12-23). So a host holding `%`, a space, a control byte or a byte
/// that is not ASCII is refused, on every hop; IPv6 zones go with it.
UrlParts splitUrl(const std::string& url)
{
    UrlParts u;
    const auto colon = url.find("://");
    if (colon == std::string::npos) return u;
    u.scheme = lower(url.substr(0, colon));
    const auto start = colon + 3;
    std::string auth = url.substr(start, url.find_first_of("/?#", start) - start);
    if (const auto at = auth.rfind('@'); at != std::string::npos) auth.erase(0, at + 1);
    if (!auth.empty() && auth[0] == '[') {
        const auto close = auth.find(']');
        if (close == std::string::npos) return u;
        u.host = auth.substr(1, close - 1);
        if (close + 1 < auth.size() && auth[close + 1] == ':') u.port = auth.substr(close + 2);
    } else if (const auto c = auth.rfind(':'); c != std::string::npos) {
        u.host = auth.substr(0, c);
        u.port = auth.substr(c + 1);
    } else {
        u.host = auth;
    }
    if (std::any_of(u.host.begin(), u.host.end(),
                    [](unsigned char c) { return c <= 0x20 || c == '%' || c >= 0x7F; })) {
        u.why = !auth.empty() && auth[0] == '[' ? "an IPv6 address with a zone, or malformed"
              : "a host name takes no %, space or accented letter; write an accented one in its xn-- form";
        return u;
    }
    u.host = lower(u.host);
    if (u.port.empty()) u.port = u.scheme == "https" ? "443" : "80";
    u.ok = !u.host.empty() && (u.scheme == "http" || u.scheme == "https") &&
           std::all_of(u.port.begin(), u.port.end(), [](char ch) { return ch >= '0' && ch <= '9'; });
    return u;
}

/// The status and Location of the LAST response in a `-D` dump (a 1xx may
/// come first).
void readRedirect(const fs::path& headers, int& status, std::string& location)
{
    status = 0;
    location.clear();
    std::ifstream f(headers, std::ios::binary);
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (lower(line.substr(0, 5)) == "http/") {
            const auto sp = line.find(' ');
            status = sp == std::string::npos ? 0 : std::atoi(line.c_str() + sp + 1);
            location.clear();
        } else if (lower(line.substr(0, 9)) == "location:") {
            location = line.substr(9);
            const auto b = location.find_first_not_of(" \t");
            location = b == std::string::npos ? std::string() : location.substr(b);
            while (!location.empty() && (location.back() == ' ' || location.back() == '\t'))
                location.pop_back();
        }
    }
}

constexpr const char* kNoAddress = "its host does not resolve";

/// A host that is not named local (mediaHostIsLocal said so already): a
/// literal goes as it is; a name is looked up in BOTH families and must
/// resolve only to addresses that are not local (`pin` gets them for curl,
/// so it cannot look the name up again and get another answer).
bool remoteHostAllowed(const UrlParts& to, std::string& pin, std::string& why)
{
#if POM2_HAS_SOCKETS
    unsigned char probe[16];
    if (::inet_pton(AF_INET, to.host.c_str(), probe) == 1 ||
        ::inet_pton(AF_INET6, to.host.c_str(), probe) == 1)
        return true;                                   // a literal, checked by the caller
    ensureSocketStack();
    addrinfo* res = nullptr;
    // AF_UNSPEC: an IPv6-only host is a host. The IPv4-only lookup refused
    // every redirect to one (2026-12-22).
    if (!resolveBounded(to.host, to.port, 5000, &res, SOCK_STREAM, IPPROTO_TCP, AF_UNSPEC) || !res) {
        why = kNoAddress;
        return false;
    }
    std::vector<std::string> addresses;
    for (addrinfo* a = res; a; a = a->ai_next) {
        char text[INET6_ADDRSTRLEN] = {};
        const void* bytes = nullptr;
        if (a->ai_family == AF_INET)
            bytes = &reinterpret_cast<const sockaddr_in*>(a->ai_addr)->sin_addr;
        else if (a->ai_family == AF_INET6)
            bytes = &reinterpret_cast<const sockaddr_in6*>(a->ai_addr)->sin6_addr;
        if (bytes && ::inet_ntop(a->ai_family, bytes, text, sizeof text)) addresses.emplace_back(text);
    }
    ::freeaddrinfo(res);
    return mediaResolvedHostAllowed(to.host, to.port, addresses, pin, why);
#else
    (void)to; (void)pin;
    why = "no name resolver in this build";
    return false;
#endif
}

/// The proxy the environment names for `u` (mediaProxyFor), or "";
/// `heedExceptions` false: whatever no_proxy says.
std::string proxyOf(const UrlParts& u, bool heedExceptions = true)
{
    return mediaProxyFor(u.scheme, u.host, [heedExceptions](const char* name) {
        const char* v = heedExceptions || lower(name) != "no_proxy" ? std::getenv(name) : nullptr;
        return std::string(v ? v : "");
    });
}

/// How one hop is fetched. Owner's rule (2026-12-23): directly, held to the
/// pin; through the proxy only when that is the one way there.
struct Route {
    std::string pin;            // curl's --resolve entry, "" for a literal or no answer
    bool        direct = true;  // a direct attempt makes sense
    bool        proxy = false;  // the environment names a proxy to fall back on
};

/// A plain host name: letters, digits, '-', '_' and '.', the last label not a
/// number — "0x7f.1" is an IPv4 address to curl, and to a proxy.
bool plainHostName(std::string host)
{
    while (!host.empty() && host.back() == '.') host.pop_back();
    if (host.empty() || host.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_.") != std::string::npos)
        return false;
    const std::string last = host.substr(host.rfind('.') + 1);   // npos + 1 == 0
    const bool hex = last.rfind("0x", 0) == 0;
    return last.find_first_not_of(hex ? "0123456789abcdef" : "0123456789", hex ? 2 : 0) != std::string::npos;
}

/// remoteHostAllowed, and the one exception to it: a network behind a proxy
/// often resolves no outside name — the proxy does — so a name that does not
/// resolve HERE goes to the proxy, unpinned (a pin has no effect there: curl
/// sends the proxy the name). Only a plain name: an odd spelling of an
/// address resolves nowhere here either. A SOCKS4 (`socks://` is one to curl,
/// [B] its lib/url.c:2433 @ curl-7_81_0) or socks5:// proxy gets no such
/// pass: curl resolves the name itself for those. A name that resolves to a
/// local address stays refused.
bool remoteRoute(const UrlParts& u, Route& route, std::string& why)
{
    const std::string proxy = lower(proxyOf(u));
    route.proxy = !proxy.empty();
    if (remoteHostAllowed(u, route.pin, why)) return true;
    if (why != kNoAddress || proxy.empty() || !plainHostName(u.host) || proxy.rfind("socks://", 0) == 0 ||
        proxy.rfind("socks4://", 0) == 0 || proxy.rfind("socks5://", 0) == 0)
        return false;
    route.direct = false;
    why.clear();
    return true;
}

/// May the download start at `url`, the address the user gave? A host they
/// named local (localhost, 127.0.0.1: a test server of theirs) yes, and never
/// through a proxy, whose localhost may be another machine; any other name is
/// resolved and pinned like a redirect's, so a rebinding DNS answer cannot aim
/// even the first hop at this machine (2026-12-22).
bool firstHopAllowed(const std::string& url, Route& route, std::string& why)
{
    route = {};
    const UrlParts u = splitUrl(url);
    if (!u.ok) { why = u.why; return false; }
    return mediaHostIsLocal(u.host) || remoteRoute(u, route, why);
}

/// May the download go on to `next`? Back to a local origin the user named,
/// yes; otherwise as remoteRoute.
bool redirectAllowed(const std::string& first, const std::string& next,
                     Route& route, std::string& why)
{
    route = {};
    const UrlParts to = splitUrl(next), from = splitUrl(first);
    if (!to.ok) { why = to.why; return false; }
    if (from.ok && to.scheme == from.scheme && to.host == from.host && to.port == from.port &&
        mediaHostIsLocal(from.host))
        return true;
    if (mediaHostIsLocal(to.host)) { why = "a local address"; return false; }
    return remoteRoute(to, route, why);
}

/// curl exits that mean "no way to that server from here" ([B] curl's manual,
/// EXIT CODES: 6 resolve, 7 connect, 28 timeout, 35 TLS connect, 52 no reply,
/// 55 send failure, 56 receive failure). The caller also wants no header
/// received: a server that answered, a 404 included, was reached.
bool curlFoundNoWay(int exitCode)
{
    return exitCode == 6 || exitCode == 7 || exitCode == 28 || exitCode == 35 ||
           exitCode == 52 || exitCode == 55 || exitCode == 56;
}
#endif  // POM2_HAS_CHILD_PROCESS

// curl, as RomFetch runs it, but for disks: http allowed (Asimov mirrors,
// old pages), a disk-sized cap (an archive's, for a .zip/.7z/.gz URL), each
// redirect followed by hand within http(s) and away from local hosts.
bool download(const std::string& url, const fs::path& dest, std::string& err,
              const std::atomic<bool>* abort, fs::path& published)
{
#if !POM2_HAS_CHILD_PROCESS
    (void)url; (void)dest; (void)abort; (void)published;
    err = "downloads need a helper program, not available in this build";
    return false;
#else
    const std::string curl = ChildProcess::findOnPath("curl");
    if (curl.empty()) { err = "curl was not found on PATH — install it to open disks by URL"; return false; }
    std::error_code ec;
    fs::create_directories(dest.parent_path(), ec);
    const fs::path tmp = tempSiblingPath(dest);
    const fs::path hdr = tempSiblingPath(dest);
    // Two ceilings: curl gets the archive's, the larger; the poll below holds
    // a body to the disk's unless the URL or the body's first bytes say
    // archive — a `…/download?id=12` serving a zip (mediaDownloadCeiling).
    const std::uintmax_t archiveCap = 4u * std::uintmax_t{kMaxImageBytes};
    std::uintmax_t cap = mediaDownloadCeiling(url);
    const auto fail = [&](std::string why) {
        fs::remove(tmp, ec);
        fs::remove(hdr, ec);
        err = std::move(why);
        return false;
    };
    // Our own cap as well as curl's: before curl 8.4 `--max-filesize` does
    // nothing when the size is not announced (chunked, no Content-Length), and
    // Ubuntu 22.04 / Debian 12 ship 7.81 / 7.88 — two minutes of a full link
    // went to disk and was then cached as a disk (bug hunt 2026-11-07).
    auto oversized = [&] {
        std::error_code sec;
        const auto n = fs::file_size(tmp, sec);
        if (sec || n <= cap) return false;
        cap = mediaDownloadCeiling(url, head(tmp, 32));
        return n > cap;
    };
    // Our own deadline as well, over every hop: curl resets --max-time on each
    // retry, so a server that accepts and then sends nothing held the caller
    // ~6 minutes — the UI thread, for a --mount URL or a dropped link (bug
    // hunt 2026-12-09).
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(130);
    std::string at = url;
    Route route;
    if (std::string why; !firstHopAllowed(url, route, why))
        return fail("refused to download from " + url + " (" + why + ")");
    bool viaProxy = !route.direct;
    for (int hop = 0; ; ) {
        ChildProcess p;
        // The proxy's address may hold a password: it is not written.
        if (viaProxy)
            log().info("Media", splitUrl(at).host + " cannot be reached directly; asking the proxy of the environment");
        cap = mediaDownloadCeiling(url);               // each hop's body is judged afresh
        // -g: `[` `]` `{` `}` are URL characters here, not curl's glob — a
        // TOSEC-style `Game%20[cr].dsk` failed with "bad range" (exit 3), and
        // `{a,b}` fetched two URLs, the second onto POM2's stdout (2026-11-17).
        // --no-location: a `location` line in the user's .curlrc, read before
        // these, made curl follow the redirects itself, past every check here
        // ([B] curl's manual: a later option wins, and "no-" undoes one).
        std::vector<std::string> args{ "-fsg", "--no-location", "--proto", "=http,https",
                                       "--max-filesize", std::to_string(archiveCap),
                                       "--retry", "2", "--retry-max-time", "120", "--max-time", "120",
                                       "-D", pom2::utf8(hdr), "-o", pom2::utf8(tmp) };
        if (!route.pin.empty()) { args.push_back("--resolve"); args.push_back(route.pin); }
        // The way is decided here, not by curl's reading of no_proxy, which
        // varies: "*" sets the environment's proxy aside, "" sets no_proxy
        // aside ([B] curl's manual, --noproxy). Only when the environment names
        // a proxy, so one written in the user's .curlrc alone keeps working.
        if (!proxyOf(splitUrl(at), false).empty()) {
            args.push_back("--noproxy");
            args.push_back(viaProxy ? "" : "*");
        }
        // With a proxy to try next, a firewall that drops the connection (8 s)
        // or accepts it and says nothing (30 s) must not eat the deadline. A
        // quick failure, a 503, is still retried. [F] chosen, not measured.
        if (!viaProxy && route.proxy)
            for (const char* a : { "--connect-timeout", "8", "--retry-max-time", "7",
                                   "--speed-limit", "1", "--speed-time", "30" }) args.push_back(a);
        args.push_back(at);
        // The hop before this one may have left a body.
        if (std::string failed; !p.start(curl, args, "", failed)) return fail(failed);
        while (p.isRunning()) {
            if (abort && abort->load()) { p.stop(500); return fail("download cancelled"); }
            if (std::chrono::steady_clock::now() > deadline) {
                p.stop(500);
                return fail("the download timed out: " + url);
            }
            if (oversized()) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
        }
        if (oversized()) {
            if (p.isRunning()) p.stop(500);
            return fail("the download is larger than POM2 accepts from this address (" +
                        std::to_string(cap >> 20) + " MiB): " + url);
        }
        if (!viaProxy && route.proxy && curlFoundNoWay(p.lastExitCode()) && head(hdr, 1).empty()) {
            fs::remove(tmp, ec);
            fs::remove(hdr, ec);
            viaProxy = true;                           // the same hop, the other way
            continue;
        }
        if (p.lastExitCode() != 0)
            return fail("download failed (curl exit " + std::to_string(p.lastExitCode()) + "): " + url);
        int status = 0;
        std::string location;
        readRedirect(hdr, status, location);
        fs::remove(hdr, ec);
        const bool redirect = status == 301 || status == 302 || status == 303 ||
                              status == 307 || status == 308;
        if (!redirect || location.empty()) break;      // this body is the answer
        if (hop++ >= kMaxRedirects) return fail("too many redirects: " + url);
        const std::string next = mediaRedirectTarget(at, location);
        std::string why;
        if (!redirectAllowed(url, next, route, why))
            return fail("refused a redirect to " + next + " (" + why + "): " + url);
        at = next;
        viaProxy = !route.direct;
    }
    // A 200 is not a disk. A soft 404, a login wall or a "moved" page comes
    // back with curl's exit 0: cached under the disk's name it was mounted —
    // and refused — on every later try, with nothing in the UI to clear it.
    const auto h = head(tmp);
    if (mediaBodyIsWebPage(h, fs::file_size(tmp, ec))) {
        fs::remove(tmp, ec);
        err = "the server answered with a web page, not a disk image: " + url;
        return false;
    }
    // A link with no archive extension (".../download?id=12") serving a zip,
    // a 7z or a gzip: name the copy so step 2 unpacks it.
    fs::path to = dest;
    const std::string low = lower(pom2::utf8(dest.filename()));
    if (const char* ext = mediaArchiveExtension(h); ext && !endsWith(low, ext))
        to += ext;
    if (!replaceMediaFileAtomic(tmp, to, ec)) {
        err = pom2::utf8(to) + ": " + ec.message();
        fs::remove(tmp, ec);
        return false;
    }
    published = to;
    return true;
#endif
}

// A file name a drive takes, or an exchange file that becomes one. By name
// only: a zip member is not a file yet, and the size half of
// classifyDiskForSlot needs one. The drive classifies it once out.
bool mountableName(const std::string& base)
{
    std::string ext = lower(base);
    ext = ext.substr(std::min(ext.size(), ext.find_last_of('.')));
    for (const char* e : { ".dsk", ".do", ".po", ".nib", ".nb2", ".woz", ".moof", ".2mg", ".2img",
                           ".hdv", ".d13", ".image" })
        if (ext == e) return true;
    return exchange::hasExchangeExtension(base);
}

// A member name a drive takes: not a folder, not a macOS resource fork.
bool imageMember(const std::string& n)
{
    if (n.empty() || n.back() == '/') return false;
    const std::string base = safeName(n);
    if (base.rfind("._", 0) == 0) return false;            // macOS resource forks
    return mountableName(base);
}

// A member path with '/' separators, "." and ".." resolved, ASCII-lowercased
// when `fold`: what a playlist line is matched against (as the libretro
// core's archive_content.cpp matches it).
std::string memberKey(const std::string& path, bool fold)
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
    for (const auto& x : parts) key += (key.empty() ? "" : "/") + x;
    return fold ? lower(key) : key;
}

std::string trimmed(const std::string& text)
{
    const auto first = text.find_first_not_of(" \t\r");
    if (first == std::string::npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

// The cache file that keeps the order of an archive's playlist (one leaf a
// line): `<key>.m3u`, beside the `<key>-<leaf>` disks. No '-' after the key,
// so no member's copy can be named so.
fs::path playlistCachePath(const fs::path& cacheDir, const std::string& key)
{
    return cacheDir / pom2::fsPath(key + ".m3u");
}

// The marker `<key>.leaves` says how a key's cache files are named. Absent,
// as an older POM2 left them: each member under its bare name, two members
// of one name sharing a file (`sharedLeafMoves`). The builds of 2026-12-01
// and 12-02 gave each member its own file, two names told apart by their
// ASCII case alone, and wrote kAsciiCaseLayout (`asciiCaseLeafMoves`).
// kFoldedLayout is POM2's layout now (`nameFold`). A marker that cannot be
// read, or reads otherwise, is taken as the current layout: in doubt, nothing
// moves.
constexpr char kAsciiCaseLayout[] = "one cache file per disk of the archive\n";
constexpr char kFoldedLayout[] = "one cache file per disk of the archive, names folded as hosts fold them\n";
enum class LeafLayout { Bare, AsciiCase, Folded };

LeafLayout leafLayout(const fs::path& marker)
{
    std::error_code ec;
    const bool there = fs::exists(marker, ec);
    if (ec) return LeafLayout::Folded;
    if (!there) return LeafLayout::Bare;
    std::ifstream in(marker, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return !in.bad() && text == kAsciiCaseLayout ? LeafLayout::AsciiCase : LeafLayout::Folded;
}

// What one archive may put in the cache. Every disk of a set is unpacked at
// mount (mediaSetOf finds them there), so without a bound a few KB of zip
// wrote tens of MB and scaled to the whole disk (bug hunt 2026-12-01). A real
// set is a handful of floppies, a few dozen at most (a 5.25" side is 140 KB,
// a 3.5" 800 KB), or one hard-disk volume of up to 32 MB: 100 images and
// 128 MiB — four full volumes, or a hundred 800 KB disks — leave every set
// seen room and stop the bomb. The bound is on the disks written BESIDE the
// mounted one (`capSet`): a collection of 200 disks, or five 32 MB volumes,
// mounts its first disk as it always did — and its cached copy, with the
// guest's saves, stays reachable — and the set stops at the bound.
constexpr std::size_t kMaxSetImages = 100;
constexpr std::uint64_t kMaxSetBytes = 128ull * 1024u * 1024u;
// A playlist is a few lines naming the disks: more than this is not one.
constexpr std::size_t kMaxPlaylistBytes = 64u * 1024u;
constexpr std::size_t kMaxPlaylistLines = 1024;

// `name` with "~<tag>" before its extension, so the drive still takes it.
std::string withTag(const std::string& name, std::size_t tag)
{
    const auto dot = name.find_last_of('.');
    const std::string t = "~" + std::to_string(tag);
    return dot == std::string::npos || dot == 0 ? name + t : name.substr(0, dot) + t + name.substr(dot);
}

// The longest leaf a member's cache copy takes. A host's name limit is 255
// bytes, and the copy's name adds the key and '-' (33), a write's temporary
// ".<pid>-<n>.pom2tmp" and a diverted save's ".guest-<date>-<time>": a
// member named longer than about 200 bytes could not be unpacked at all.
constexpr std::size_t kMaxLeafBytes = 160;

// `name` cut to kMaxLeafBytes, its extension kept (it picks the drive) and
// the cut made on a UTF-8 character boundary.
std::string boundedLeaf(const std::string& name)
{
    if (name.size() <= kMaxLeafBytes) return name;
    const auto dot = name.find_last_of('.');
    const std::string ext = dot == std::string::npos || dot == 0 || name.size() - dot > 16
                                ? std::string() : name.substr(dot);
    std::size_t keep = kMaxLeafBytes - ext.size();
    while (keep > 0 && (static_cast<unsigned char>(name[keep]) & 0xC0) == 0x80) --keep;
    return name.substr(0, keep) + ext;
}

// The leaf `name` takes after `<k>-` in the cache: cut (`boundedLeaf`) —
// unless a copy is already cached under the whole name. A name up to about
// 200 bytes fitted before names were cut, and that copy holds the guest's
// writes: it keeps its name. Looks at the cache: no lock held.
std::string cacheLeaf(const fs::path& cacheDir, const std::string& k, const std::string& name)
{
    if (name.size() <= kMaxLeafBytes) return name;
    std::error_code ec;
    return fs::is_regular_file(cacheDir / pom2::fsPath(k + "-" + name), ec) ? name : boundedLeaf(name);
}

// The disks of a .zip or a .7z: their names, and how to read the i-th. In
// the archive's order — or in its playlist's, when it holds an .m3u that
// names disks it holds.
struct ArchiveImages {
    const char* kind = "zip";
    bool isSevenZipKind = false;
    std::vector<std::string> names;
    std::vector<std::size_t> indices;   // the entry per name, in the zip's or the 7z's list
    std::vector<std::uint64_t> sizes;   // what each name declares it unpacks to
    std::vector<std::string> leaves;    // its cache file name, after the key and '-'
    SevenZipArchive sevenZip;
    std::vector<ZipEntry> zipEntries;
    std::string playlist;               // the .m3u that ordered `names`, if one did

    bool open(const std::vector<uint8_t>& packed, bool isSevenZip, std::string& err)
    {
        // The first playlist in the archive's own order is the one (as in
        // the libretro core).
        std::string m3u;
        std::size_t m3uIndex = 0;
        auto isPlaylist = [](const std::string& n) {
            const std::string base = safeName(n);
            return !n.empty() && n.back() != '/' && base.rfind("._", 0) != 0 && endsWith(lower(base), ".m3u");
        };
        isSevenZipKind = isSevenZip;
        if (isSevenZip) {
            kind = "7z";
            if (!sevenZip.open(packed, err, kMaxSolidBlockBytes)) return false;
            const auto& entries = sevenZip.entries();
            for (std::size_t i = 0; i < entries.size(); ++i) {
                if (entries[i].directory) continue;
                if (imageMember(entries[i].name)) {
                    names.push_back(entries[i].name);
                    indices.push_back(i);
                    sizes.push_back(entries[i].size);
                } else if (m3u.empty() && isPlaylist(entries[i].name)) {
                    m3u = entries[i].name;
                    m3uIndex = i;
                }
            }
        } else {
            // One walk of the central directory, and every member read from
            // it: reading each by name walked it again per member, and an
            // archive of 8,000 entries held the UI 3.9 s (bug hunt 2026-12-01).
            if (!listZipEntries(packed, zipEntries, err)) return false;
            for (std::size_t i = 0; i < zipEntries.size(); ++i) {
                const std::string& n = zipEntries[i].name;
                if (imageMember(n)) {
                    names.push_back(n);
                    indices.push_back(i);
                    sizes.push_back(zipEntries[i].uncompressedSize);
                } else if (m3u.empty() && isPlaylist(n)) {
                    m3u = n;
                    m3uIndex = i;
                }
            }
        }
        if (names.empty()) {
            err = "the archive holds no disk image POM2 can mount";
            return false;
        }
        if (!m3u.empty()) orderBy(packed, m3u, m3uIndex);
        // Every member named, the capped-out ones too: a member's cache name
        // must not depend on where the set stops (`capSet`, after it).
        assignLeaves();
        return true;
    }

    /// The set as far as the caps go (see kMaxSetImages): the mounted disk
    /// always, then the others in order, stopping at the first that would
    /// pass either cap. The caps apply to what would land in the cache — the
    /// playlist's disks when it names some, else every disk of the archive —
    /// on the sizes the archive declares, before anything is unpacked (each
    /// reader holds a member to its declared size). Returns how many disks
    /// were left out; `limit` names the cap that stopped the set.
    ///
    /// A .7z has a third bound, on the work: reading a member decodes its
    /// whole solid block, so a hundred tiny disks each beside 256 MiB of
    /// zeros in its own block — a few MB of archive — wrote almost nothing
    /// and decoded 25 GiB on the UI thread. The reader counts every block it
    /// decodes against kMaxSolidBlockBytes, each time (SevenZipArchive.h), and
    /// the set stops where that count would: what the reader decoded already
    /// (the playlist's block), then the mounted disk's block unless the reader
    /// still holds it, then each other block the set reads, once — the order
    /// the caller reads them in (`resolveArchiveOrUrl`: the mounted disk's
    /// block first, then block by block). A disk whose copy `<k>-<leaf>` is in
    /// `cacheDir` already is not read (the caller serves that copy) and
    /// decodes nothing: a set an earlier open cached whole — one from before
    /// the bound, past it — keeps every disk instead of losing from its
    /// playlist the ones the guest may have saved to. A set the cap lets
    /// through is then never cut by the reader half-way, and one solid block
    /// holding a whole set, its playlist included, always fits.
    std::size_t capSet(std::string& limit, const fs::path& cacheDir, const std::string& k)
    {
        limit.clear();
        // Each term clamped: a .7z states 64-bit sizes, and a hundred of them
        // near 2^64 would wrap the sum back under the cap.
        auto clamp = [](std::uint64_t s) { return std::min<std::uint64_t>(s, kMaxSetBytes + 1); };
        std::uint64_t total = clamp(sizes.front());
        std::unordered_set<std::uint32_t> blocks;
        // Whether disk `i` will be read: the caller's own test. Counting one
        // it then does not read only stops the set sooner.
        auto isRead = [&](std::size_t i) {
            std::error_code ec;
            return !fs::is_regular_file(cacheDir / pom2::fsPath(k + "-" + leaves[i]), ec);
        };
        // The bytes reading disk `i` decodes that the set does not already.
        auto newBlockBytes = [&](std::size_t i) -> std::uint64_t {
            if (!isSevenZipKind || !isRead(i)) return 0;
            const auto& e = sevenZip.entries()[indices[i]];
            if (e.block == SevenZipArchive::kNoBlock || blocks.count(e.block) != 0) return 0;
            return std::min<std::uint64_t>(e.blockBytes, kMaxSolidBlockBytes + 1);
        };
        auto noteBlock = [&](std::size_t i) {
            if (isSevenZipKind && isRead(i)) blocks.insert(sevenZip.entries()[indices[i]].block);
        };
        std::uint64_t decoded = 0;
        if (isSevenZipKind) {
            decoded = sevenZip.decodedBytes();
            const std::uint32_t first = sevenZip.entries()[indices[0]].block;
            if (first != SevenZipArchive::kNoBlock && first == sevenZip.cachedBlock()) blocks.insert(first);
            else decoded += newBlockBytes(0);
        }
        noteBlock(0);
        std::size_t keep = 1;
        for (; keep < names.size() && keep < kMaxSetImages; ++keep) {
            if (total + clamp(sizes[keep]) > kMaxSetBytes) {
                limit = std::to_string(kMaxSetBytes / (1024u * 1024u)) + " MiB";
                break;
            }
            const std::uint64_t more = newBlockBytes(keep);
            if (decoded + more > kMaxSolidBlockBytes) {
                limit = std::to_string(kMaxSolidBlockBytes / (1024u * 1024u)) + " MiB of solid blocks";
                break;
            }
            total += clamp(sizes[keep]);
            decoded += more;
            noteBlock(keep);
        }
        if (limit.empty() && keep < names.size()) limit = std::to_string(kMaxSetImages) + " disks";
        const std::size_t left = names.size() - keep;
        names.resize(keep);
        indices.resize(keep);
        sizes.resize(keep);
        leaves.resize(keep);
        return left;
    }

    /// Whether some member's cache name is not its bare one: only then can a
    /// copy an older POM2 made sit under a name another member now has.
    bool renamesLeaves() const
    {
        for (std::size_t i = 0; i < names.size(); ++i)
            if (leaves[i] != safeName(names[i])) return true;
        return false;
    }

    /// The names an older POM2 gave: every member under its bare one, the
    /// first of a shared name owning the file. For a cache whose move to
    /// the new names has to wait (see the caller). A bare name too long for
    /// the cache is cut as the new layout cuts it, unless a copy is cached
    /// under it already: uncut, no copy of it could ever be written, and the
    /// archive could not open while the move waited.
    void keepBareLeaves(const fs::path& cacheDir, const std::string& k)
    {
        for (std::size_t i = 0; i < names.size(); ++i) leaves[i] = cacheLeaf(cacheDir, k, safeName(names[i]));
    }

    bool read(const std::vector<uint8_t>& packed, std::size_t i, std::vector<uint8_t>& out, std::string& err)
    {
        return isSevenZipKind ? sevenZip.extract(indices[i], out, err, kMaxImageBytes)
                              : readZipEntry(packed, zipEntries[indices[i]], out, err, kMaxImageBytes);
    }

    // Copies an older POM2 made under a member's bare name, before two
    // members could share it (`assignLeaves`). It wrote `<k>-<bare name>`
    // for each member in `names` order and skipped a name already there, so
    // that file holds the FIRST member with that bare name — on a
    // case-insensitive file system, with that name in any case — and the
    // guest's writes in it. It goes to THAT member's new name, even when
    // another member keeps the bare one now (side2/game.dsk listed before a
    // root game.dsk: the old file is side 2's, and the root disk is then
    // unpacked from the archive instead of being served side 2 for good).
    //
    // For a cache an older POM2 left: run once per key, before any file of
    // the new layout is written, and never again (the caller's marker) — a
    // bare-name file found later is the new layout's own, and moving it
    // would hand one member's saves to another. A target already there is
    // never replaced, and in doubt a file stays where it is.
    //
    // Planned first (`sharedLeafMoves`), on the files as found, so the caller
    // can see whether a drive holds one of them before anything moves.
    struct LeafMove {
        fs::path from, to;
        std::size_t member = 0;   // whose copy it is
        std::string fromLeaf;     // its leaf before the move
    };
    std::vector<LeafMove> sharedLeafMoves(const fs::path& cacheDir, const std::string& k) const
    {
        std::error_code ec;
        auto cached = [&](const std::string& leaf) { return cacheDir / pom2::fsPath(k + "-" + leaf); };
        std::vector<LeafMove> moves;
        std::unordered_set<std::string> seen;   // bare names whose first member was met
        std::vector<fs::path> found;            // the old files, as found before any move
        for (std::size_t i = 0; i < names.size(); ++i) {
            const std::string base = safeName(names[i]);
            if (!seen.insert(base).second) continue;    // not that name's first member
            const fs::path old = cached(base);
            if (!fs::is_regular_file(old, ec) || ec) continue;
            // One file under two spellings (a case-insensitive host): it
            // holds the earlier spelling's member, and was decided there.
            bool earlier = false;
            for (const auto& f : found) {
                const bool same = fs::equivalent(f, old, ec);
                if (same || ec) { earlier = true; break; }
            }
            found.push_back(old);
            if (!earlier && leaves[i] != base) moves.push_back({old, cached(leaves[i]), i, base});
        }
        return moves;
    }

    // Copies a build of 2026-12-01 or 12-02 made, the marker written in its
    // words (`kAsciiCaseLayout`). They are one file per member already, but
    // those builds told two names apart by their ASCII case alone: "Été.dsk"
    // and "Ete.dsk" — or "ア.dsk" and "イ.dsk" — kept a bare name each, where
    // POM2 now tags the second, and the first of them did not cut a long
    // name. With the marker present nothing moved, and the second disk was
    // unpacked afresh beside the file that held its saves. Each member's file
    // goes from that layout's leaf (the uncut one when a copy is there) to
    // its own new one; none whose new name is taken.
    //
    // A file that is, by its name, some member's copy in the new layout stays
    // where it is: the first build of this layout wrote the same marker, and
    // two leaves a host stores as one file (a composed and a decomposed
    // "Été.dsk", both bare there) held the first member's disk. One file
    // reached through two old leaves is the earlier member's.
    std::vector<LeafMove> asciiCaseLeafMoves(const fs::path& cacheDir, const std::string& k) const
    {
        std::error_code ec;
        auto cached = [&](const std::string& leaf) { return cacheDir / pom2::fsPath(k + "-" + leaf); };
        const auto whole = layoutOf(names, asciiCase, /*cut=*/false);
        const auto cut = layoutOf(names, asciiCase, /*cut=*/true);
        std::vector<fs::path> current;   // the new layout's copies already there
        for (const auto& leaf : leaves)
            if (fs::is_regular_file(cached(leaf), ec) && !ec) current.push_back(cached(leaf));
        auto isOneOf = [&](const fs::path& f, const std::vector<fs::path>& files) {
            for (const auto& other : files) {
                const bool same = fs::equivalent(f, other, ec);
                if (same || ec) return true;   // in doubt, the same file
            }
            return false;
        };
        std::vector<LeafMove> moves;
        std::vector<fs::path> found;
        for (std::size_t i = 0; i < names.size(); ++i) {
            const std::string& from = fs::is_regular_file(cached(whole[i]), ec) && !ec ? whole[i] : cut[i];
            const fs::path old = cached(from);
            if (!fs::is_regular_file(old, ec) || ec) continue;
            const bool earlier = isOneOf(old, found);
            found.push_back(old);
            if (from == leaves[i] || earlier || isOneOf(old, current)) continue;
            const bool taken = fs::exists(cached(leaves[i]), ec);
            if (taken || ec) continue;
            moves.push_back({old, cached(leaves[i]), i, from});
        }
        return moves;
    }

    /// While moves wait: each moving member keeps the leaf its file has.
    void keepLeavesOf(const std::vector<LeafMove>& moves)
    {
        for (const auto& m : moves) leaves[m.member] = m.fromLeaf;
    }

    // The moves made. False, with `stuck` naming the file, when a move to a
    // free name failed (Windows refuses to rename a file another program
    // holds open: an antivirus, a backup tool). The caller then writes
    // neither the marker nor any file, so the next mount tries again: marked
    // as done, the move never happened and the member's saves stayed under
    // another's name.
    static bool adoptSharedLeafCopies(std::vector<LeafMove> moves, std::string& stuck)
    {
        std::error_code ec;
        // A target can be another old file still waiting to move (a member's
        // new name is another's old bare one): move what can, until nothing
        // more can. Each file moves at most once, and only into a free name.
        for (bool progress = true; progress;) {
            progress = false;
            for (auto& m : moves) {
                if (m.from.empty()) continue;
                const bool taken = fs::exists(m.to, ec);
                if (ec || taken) continue;
                if (moveCacheCopy(m.from, m.to, ec)) { m.from.clear(); progress = true; }
            }
        }
        // A move left with its target taken waits on a file that stays where
        // it is (on purpose, or behind a move that failed: that one is met
        // here too). One left with its target free is a rename that failed.
        for (const auto& m : moves) {
            if (m.from.empty()) continue;
            const bool taken = fs::exists(m.to, ec);
            if (ec || !taken) { stuck = pom2::utf8(m.from); return false; }
        }
        return true;
    }

private:
    // One cache file per member. The leaf was the member's last segment
    // alone, so "side1/game.dsk" and "side2/game.dsk" — or "GAME.DSK" and
    // "game.dsk" on a case-insensitive file system — shared one copy and the
    // second disk was never served (bug hunt 2026-12-01). A name no other
    // member of the set shares (whatever its case) keeps that leaf, so the
    // cache copies made before keep the guest's writes; the others take
    // their folder into the name ("side1_game.dsk"), and a name still taken
    // a "~N" before its extension. Settled by the archive alone, so the next
    // mount finds the same names. A name too long for the cache is cut
    // (`boundedLeaf`) before it is compared, so two cut to one leaf are told
    // apart like any other pair; and names are compared as the hosts that
    // fold them compare them (`nameFold`: any case, either normal form).
    void assignLeaves() { leaves = layoutOf(names, nameFold, /*cut=*/true); }

    // The leaves of `names` with two names counted as one when `fold` makes
    // them alike, and a name too long for the cache cut first when `cut`.
    // POM2's layout is (nameFold, cut); the builds of 2026-12-01 and 12-02
    // before it folded ASCII case alone (`asciiCase`), the first of them
    // without the cut (`asciiCaseLeafMoves`).
    static std::vector<std::string> layoutOf(const std::vector<std::string>& names,
                                             std::string (*fold)(const std::string&), bool cut)
    {
        const std::size_t n = names.size();
        std::vector<std::string> base(n), out(n);
        std::unordered_map<std::string, std::size_t> count;
        for (std::size_t i = 0; i < n; ++i) {
            base[i] = cut ? boundedLeaf(safeName(names[i])) : safeName(names[i]);
            ++count[fold(base[i])];
        }
        std::unordered_set<std::string> used;
        for (std::size_t i = 0; i < n; ++i)
            if (count[fold(base[i])] == 1) {
                out[i] = base[i];
                used.insert(fold(base[i]));
            }
        for (std::size_t i = 0; i < n; ++i) {
            if (!out[i].empty()) continue;
            std::string flat = memberKey(names[i], false);
            std::replace(flat.begin(), flat.end(), '/', '_');
            flat = safeName(flat);
            if (flat.size() > kMaxLeafBytes) flat = base[i];
            std::string leaf = flat;
            for (std::size_t tag = i + 1; used.count(fold(leaf)) != 0; tag += n) leaf = withTag(flat, tag);
            used.insert(fold(leaf));
            out[i] = leaf;
        }
        return out;
    }
    static std::string asciiCase(const std::string& name) { return lower(name); }

    // `names` (and `indices`) put in the order the playlist gives, keeping
    // only the disks it names. Its lines are relative to its own folder; '#'
    // starts a comment (#EXTM3U, #EXTINF), "|label" is dropped; a line is
    // found as spelt first ("A.DSK" and "a.dsk" are two members), then
    // whatever its case. A playlist that names no disk of the archive, or
    // that cannot be read, leaves the archive's order.
    void orderBy(const std::vector<uint8_t>& packed, const std::string& m3u, std::size_t m3uIndex)
    {
        std::vector<uint8_t> bytes;
        std::string ignored;
        const bool ok = isSevenZipKind ? sevenZip.extract(m3uIndex, bytes, ignored, kMaxPlaylistBytes)
                                       : readZipEntry(packed, zipEntries[m3uIndex], bytes, ignored,
                                                      kMaxPlaylistBytes);
        if (!ok) return;
        std::string text(bytes.begin(), bytes.end());
        if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);
        const auto slash = m3u.find_last_of("/\\");
        const std::string base = slash == std::string::npos ? std::string() : m3u.substr(0, slash + 1);
        // Each member's key computed once: the lookup compared every line
        // with every name, keys rebuilt each time (bug hunt 2026-12-01). The
        // first member of a key wins, as the scan in archive order found it.
        std::unordered_map<std::string, std::size_t> exact, folded;
        for (std::size_t i = 0; i < names.size(); ++i) {
            exact.emplace(memberKey(names[i], false), i);
            folded.emplace(memberKey(names[i], true), i);
        }
        std::vector<std::size_t> order;
        std::vector<bool> taken(names.size(), false);
        std::size_t start = 0, lines = 0;
        while (start <= text.size() && order.size() < names.size() && lines++ < kMaxPlaylistLines) {
            auto end = text.find('\n', start);
            if (end == std::string::npos) end = text.size();
            const std::string line = trimmed(text.substr(start, end - start));
            start = end + 1;
            const std::string entry = trimmed(line.substr(0, line.find('|')));
            if (entry.empty() || entry[0] == '#') continue;
            auto hit = exact.find(memberKey(base + entry, false));
            if (hit == exact.end()) {
                hit = folded.find(memberKey(base + entry, true));
                if (hit == folded.end()) continue;
            }
            if (!taken[hit->second]) {
                taken[hit->second] = true;
                order.push_back(hit->second);
            }
        }
        if (order.empty()) return;
        std::vector<std::string> orderedNames;
        std::vector<std::size_t> orderedIndices;
        std::vector<std::uint64_t> orderedSizes;
        for (const std::size_t i : order) {
            orderedNames.push_back(names[i]);
            orderedIndices.push_back(indices[i]);
            orderedSizes.push_back(sizes[i]);
        }
        names = std::move(orderedNames);
        indices = std::move(orderedIndices);
        sizes = std::move(orderedSizes);
        playlist = safeName(m3u);
    }
};

} // namespace

bool isHttpUrl(const std::string& source)
{
    const std::string l = lower(source);
    return l.rfind("http://", 0) == 0 || l.rfind("https://", 0) == 0;
}

bool isExchangeMedia(const std::string& source)
{
    if (isHttpUrl(source)) return false;   // a download is looked at once it is a file
    if (exchange::hasExchangeExtension(source)) return true;
    std::string l = lower(source);
    if (!endsWith(l, ".image")) return false;
    return exchange::isExchangeFile(source, head(pom2::fsPath(source)));
}

bool isCompressedImage(const std::string& source)
{
    std::string l = lower(source);
    if (const auto q = l.find_first_of("?#"); q != std::string::npos && isHttpUrl(source)) l.erase(q);
    return endsWith(l, ".gz") || endsWith(l, ".zip") || endsWith(l, ".7z");
}

std::uintmax_t mediaDownloadCeiling(const std::string& url)
{
    // An archive by URL gets what the same archive gets from a local file
    // (readFile): its disks are capped again as they are unpacked.
    return isCompressedImage(url) ? 4u * std::uintmax_t{kMaxImageBytes} : kMaxImageBytes;
}

std::uintmax_t mediaDownloadCeiling(const std::string& url, const std::vector<uint8_t>& head)
{
    // The body's own magic counts as much as the URL's extension: download()
    // names such a copy `.zip`/`.gz`/`.7z` and unpacks it as one.
    return mediaArchiveExtension(head) ? 4u * std::uintmax_t{kMaxImageBytes}
                                       : mediaDownloadCeiling(url);
}

namespace {
/// The 4 or 16 bytes of a literal address, or none.
std::vector<unsigned char> addressBytes(const std::string& text)
{
    std::vector<unsigned char> b;
#if POM2_HAS_SOCKETS
    b.resize(16);
    if (::inet_pton(AF_INET, text.c_str(), b.data()) == 1) b.resize(4);
    else if (::inet_pton(AF_INET6, text.c_str(), b.data()) != 1) b.clear();
#else
    (void)text;
#endif
    return b;
}

/// `host`, an address, is `entry`, or is in it: "10.0.0.0/8".
bool inAddressBlock(const std::vector<unsigned char>& host, const std::string& entry)
{
    const auto slash = entry.find('/');
    const auto net = addressBytes(entry.substr(0, slash));
    if (net.size() != host.size()) return false;
    std::size_t bits = 8 * net.size();
    if (slash != std::string::npos) {
        const std::string n = entry.substr(slash + 1);
        if (n.empty() || n.size() > 3 || n.find_first_not_of("0123456789") != std::string::npos ||
            std::size_t(std::stoi(n)) > bits) return false;
        bits = std::size_t(std::stoi(n));
    }
    for (std::size_t i = 0; i < bits; ++i)
        if ((net[i / 8] ^ host[i / 8]) & (0x80u >> (i % 8))) return false;
    return true;
}

/// fe80::/10 as inet_ntop writes it: no IPv4-mapped form starts so.
bool isLinkLocalIpv6(const std::string& a)
{
    return a.size() > 4 && a[4] == ':' && lower(a.substr(0, 2)) == "fe" &&
           std::string("89ab").find(lower(a)[2]) != std::string::npos;
}
} // namespace

std::string mediaProxyFor(const std::string& scheme, const std::string& hostIn,
                          const std::function<std::string(const char*)>& env)
{
    // [B] curl's manual, ENVIRONMENT: lower case first, then upper — except
    // http_proxy, lower case only — then all_proxy; no_proxy is "*",
    // alone, or a list of names, each matching itself and what is under it;
    // for a host given as an address, of addresses and, since curl 7.86, CIDR
    // blocks (here whatever the curl: download() tells it the way). An empty
    // variable counts as absent, as in curl.
    const auto first = [&](std::initializer_list<const char*> names) {
        for (const char* n : names)
            if (std::string v = env(n); !v.empty()) return v;
        return std::string();
    };
    const std::string proxy = scheme == "https" ? first({ "https_proxy", "HTTPS_PROXY", "all_proxy", "ALL_PROXY" })
                                                : first({ "http_proxy", "all_proxy", "ALL_PROXY" });
    if (proxy.empty()) return {};
    std::string host = lower(hostIn);
    while (!host.empty() && host.back() == '.') host.pop_back();
    const std::string none = lower(first({ "no_proxy", "NO_PROXY" }));
    if (none == "*") return {};
    const auto address = addressBytes(host);
    for (std::size_t at = 0; at < none.size();) {
        const std::size_t end = std::min(none.find_first_of(", \t", at), none.size());
        std::string name = none.substr(at, end - at);
        at = end + 1;
        if (!address.empty()) {
            if (inAddressBlock(address, name)) return {};
            continue;
        }
        while (!name.empty() && name.front() == '.') name.erase(0, 1);
        while (!name.empty() && name.back() == '.') name.pop_back();
        if (!name.empty() && (host == name || endsWith(host, ("." + name).c_str()))) return {};
    }
    return proxy;
}

bool mediaResolvedHostAllowed(const std::string& host, const std::string& port,
                              const std::vector<std::string>& addresses,
                              std::string& pin, std::string& why)
{
    pin.clear();
    std::string list;
    std::unordered_set<std::string> seen;
    bool linkLocal = false;
    for (const std::string& a : addresses) {
        // Never pinned, so curl cannot reach it: left out, not a refusal.
        if (isLinkLocalIpv6(a)) { linkLocal = true; continue; }
        if (mediaHostIsLocal(a)) { why = "its host resolves to a local address"; return false; }
        if (!seen.insert(a).second) continue;
        // curl's --resolve takes an IPv6 address in brackets (curl >= 7.57).
        list += (list.empty() ? "" : ",") + (a.find(':') != std::string::npos ? "[" + a + "]" : a);
    }
    if (list.empty()) {
        why = linkLocal ? "its host resolves to a local address" : "its host does not resolve";
        return false;
    }
    pin = host + ":" + port + ":" + list;
    return true;
}

bool mediaHostIsLocal(const std::string& hostIn)
{
    std::string host = lower(hostIn);
    while (!host.empty() && host.back() == '.') host.pop_back();
    if (host == "localhost" || endsWith(host, ".localhost")) return true;
#if POM2_HAS_SOCKETS
    unsigned char a[16];
    if (::inet_pton(AF_INET, host.c_str(), a) == 1)
        return a[0] == 127 || a[0] == 0 || (a[0] == 169 && a[1] == 254);
    if (::inet_pton(AF_INET6, host.c_str(), a) == 1) {
        static const unsigned char kMapped[12] = { 0,0,0,0, 0,0,0,0, 0,0,0xFF,0xFF };
        if (std::equal(a, a + 12, kMapped))            // ::ffff:a.b.c.d
            return a[12] == 127 || a[12] == 0 || (a[12] == 169 && a[13] == 254);
        const bool zeroHead = std::all_of(a, a + 15, [](unsigned char b) { return b == 0; });
        return (zeroHead && a[15] <= 1)                // :: and ::1
            || (a[0] == 0xFE && (a[1] & 0xC0) == 0x80); // fe80::/10
    }
#endif
    return false;
}

std::string mediaRedirectTarget(const std::string& base, const std::string& location)
{
    if (location.find("://") != std::string::npos &&
        location.find("://") < location.find_first_of("/?#"))
        return location;                               // absolute
    const auto schemeEnd = base.find("://");
    if (schemeEnd == std::string::npos) return location;
    if (location.rfind("//", 0) == 0) return base.substr(0, schemeEnd + 1) + location;
    const auto pathStart = base.find_first_of("/?#", schemeEnd + 3);
    const std::string origin = base.substr(0, pathStart);
    if (!location.empty() && location[0] == '/') return origin + location;
    std::string dir = pathStart == std::string::npos ? "/" : base.substr(pathStart);
    dir.erase(std::min(dir.size(), dir.find_first_of("?#")));
    if (dir.empty() || dir[0] != '/') dir = "/" + dir;
    dir.erase(dir.find_last_of('/') + 1);
    if (!location.empty() && (location[0] == '?' || location[0] == '#')) {
        std::string path = pathStart == std::string::npos ? "/" : base.substr(pathStart);
        path.erase(std::min(path.size(), path.find_first_of(location[0] == '?' ? "?#" : "#")));
        return origin + path + location;
    }
    return origin + dir + location;
}

fs::path mediaUrlCachePath(const std::string& url, const fs::path& cacheDir)
{
    // A last segment of more than about 200 bytes could not be cached, and
    // the download was refused: it is cut (`boundedLeaf`). A shorter one
    // that fitted keeps its whole name when a copy is cached under it —
    // with the archive extension a download may have added — as the guest's
    // writes are in that copy.
    const std::string k = key(url);
    const std::string name = safeName(url, /*url=*/true);
    if (name.size() > kMaxLeafBytes)
        for (const char* ext : { "", ".zip", ".gz", ".7z" }) {
            std::error_code ec;
            if (fs::is_regular_file(cacheDir / pom2::fsPath(k + "-" + name + ext), ec))
                return cacheDir / pom2::fsPath(k + "-" + name);
        }
    return cacheDir / pom2::fsPath(k + "-" + boundedLeaf(name));
}

bool mediaBodyIsWebPage(const std::vector<uint8_t>& h, std::uintmax_t size)
{
    std::size_t i = 0;
    if (h.size() >= 3 && h[0] == 0xEF && h[1] == 0xBB && h[2] == 0xBF) i = 3;   // UTF-8 BOM
    while (i < h.size() && (h[i] == ' ' || h[i] == '\t' || h[i] == '\r' || h[i] == '\n')) ++i;
    // No Apple II image starts with '<': DOS / ProDOS boot code is $01, a
    // NIB is $FF sync, WOZ / MOOF / 2IMG are their magic.
    // Nor is any all printable text (a JSON error, "Not found"); a bare magic
    // is too short to judge.
    // A body the size of a disk (the smallest, 35 tracks of 13 sectors) must
    // say it is a page: a disk may hold text from its first sector on, and the
    // copy thrown away here is where the guest's writes are.
    if (size >= 35u * 13u * 256u) {
        std::string s;
        for (std::size_t k = i; k < h.size() && s.size() < 9; ++k) s.push_back(char(std::tolower(h[k])));
        return s.rfind("<!doctype", 0) == 0 || s.rfind("<html", 0) == 0 || s.rfind("<?xml", 0) == 0;
    }
    if (i < h.size() && h[i] == '<') return true;
    if (h.size() < 8) return false;
    return i < h.size() && std::all_of(h.begin() + static_cast<std::ptrdiff_t>(i), h.end(), [](uint8_t c) {
        return (c >= 0x20 && c < 0x7F) || c == '\r' || c == '\n' || c == '\t';
    });
}

const char* mediaArchiveExtension(const std::vector<uint8_t>& h)
{
    if (h.size() >= 4 && h[0] == 'P' && h[1] == 'K' && h[2] == 3 && h[3] == 4) return ".zip";
    if (h.size() >= 3 && h[0] == 0x1F && h[1] == 0x8B && h[2] == 8) return ".gz";
    if (isSevenZip(h)) return ".7z";
    return nullptr;
}

std::string explainMediaSourceRefusal(const std::string& archive, const std::string& error)
{
    const std::string name = isHttpUrl(archive) ? archive
                                                : pom2::utf8(pom2::fsPath(archive).filename());
    return "\"" + name + "\" could not be opened as a disk: " + error + ".\n\n"
           "POM2 opens a .zip (stored or deflated members), a .7z (LZMA, LZMA2 or PPMd) "
           "and a .gz itself, and takes "
           "the first .dsk, .do, .po, .nib, .nb2, .woz, .moof, .2mg, .2img, .hdv, .d13 or .image "
           "inside; it also opens ShrinkIt archives (.shk, .sdk, .bxy), DiskCopy 4.2 "
           "images (.dc, .dc42), Applesauce flux captures (.a2r), and Trackstar images (.app). A damaged archive has to be "
           "downloaded again; an encrypted archive, or a .7z packed with Deflate or BZip2, "
           "has to be unpacked first.";
}

namespace {
// A copy cached under the 32-bit key of before 2026-11-07 that a resolve
// served where it stands (`adoptLegacyCopy`), and the key its archive has
// now: the other disks of the set are written under that key, and nothing in
// the old copy's name leads to them. Of this process: the copy moves to the
// new key at the first open made while no drive holds it.
std::mutex g_legacyMutex;
std::map<std::string, std::string> g_legacySetKeys;   // mediaPathKey of the copy -> key

std::string legacySetKey(const std::string& image)
{
    {
        std::lock_guard<std::mutex> lock(g_legacyMutex);
        if (g_legacySetKeys.empty()) return {};   // the common case: no stat
    }
    const std::string at = pom2::mediaPathKey(image);
    std::lock_guard<std::mutex> lock(g_legacyMutex);
    const auto it = g_legacySetKeys.find(at);
    return it == g_legacySetKeys.end() ? std::string() : it->second;
}
} // namespace

std::vector<std::string> mediaSetOf(const std::string& image, const fs::path& cacheDir)
{
    std::vector<std::string> set;
    std::error_code ec;
    const fs::path p = pom2::fsPath(image);
    const std::string name = pom2::utf8(p.filename());
    // A name this file gave a cached image: 32 hex digits of key, then '-'.
    const bool keyed = name.size() > 33 && name[32] == '-'
        && std::all_of(name.begin(), name.begin() + 32, [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; });
    const std::string k = keyed ? name.substr(0, 32) : legacySetKey(image);
    if (k.empty() || !fs::equivalent(p.parent_path(), cacheDir, ec)) return {image};
    const std::string prefix = k + "-";
    const auto mountedKey = mediaPathKey(image);
    std::unordered_set<std::string> seen;
    const auto add = [&](const fs::path& disk) {
        const auto path = pom2::utf8(disk);
        const auto key = mediaPathKey(path);
        std::error_code identityError;
        const bool current = key == mountedKey || fs::equivalent(disk, p, identityError);
        if (seen.insert(current ? mountedKey : key).second) set.push_back(current ? image : path);
    };
    // The archive's own playlist, kept by the resolve: its disks, its order.
    {
        std::ifstream in(playlistCachePath(cacheDir, k), std::ios::binary);
        std::string leaf;
        while (in && std::getline(in, leaf)) {
            if (!leaf.empty() && leaf.back() == '\r') leaf.pop_back();
            if (leaf.find_first_of("/\\") != std::string::npos || !mountableName(leaf)) continue;
            const fs::path disk = cacheDir / pom2::fsPath(prefix + leaf);
            if (fs::is_regular_file(disk, ec)) add(disk);
        }
        if (!set.empty()) {
            if (!seen.count(mountedKey)) set.insert(set.begin(), image);
            return set;
        }
    }
    std::vector<std::string> candidates;
    for (fs::directory_iterator it(cacheDir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string other = pom2::utf8(it->path().filename());
        std::error_code entryError;
        if (other.rfind(prefix, 0) != 0 || !it->is_regular_file(entryError)) continue;
        // A converted archive's own copy, and the copies a commit set aside
        // (MediaFileStamp: `.guest-`, `.recovered.woz`), are not disks of the set.
        if (other.find(".guest-") != std::string::npos || other.find(".recovered.") != std::string::npos)
            continue;
        if (!mountableName(other) || isCompressedImage(other) || exchange::hasExchangeExtension(other)) continue;
        candidates.push_back(other);
    }
    std::sort(candidates.begin(), candidates.end());
    for (const auto& candidate : candidates) add(cacheDir / fsPath(candidate));
    if (!seen.count(mountedKey)) set.insert(set.begin(), image);
    return set;
}

fs::path mediaCacheDir()
{
    return userDataDir() / "media_cache";
}

namespace {

// The cache key of a local file: its canonical path, size and date, so a
// newer file is converted afresh and an unchanged one keeps the guest's writes.
std::string fileKey(const std::string& path)
{
    std::error_code ec;
    const auto size = fs::file_size(pom2::fsPath(path), ec);
    const long long when = static_cast<long long>(fs::last_write_time(pom2::fsPath(path), ec).time_since_epoch().count());
    // The FILE, not the spelling: through a symlinked folder (macOS's
    // /tmp is /private/tmp) or another case, `absolute` named a second
    // cache copy and the guest's writes seemed gone.
    fs::path canon = fs::weakly_canonical(pom2::fsPath(path), ec);
    if (ec || canon.empty()) { ec.clear(); canon = fs::absolute(pom2::fsPath(path), ec).lexically_normal(); }
    return pom2::utf8(canon) + "|" + std::to_string(size) + "|" + std::to_string(when);
}

// A ShrinkIt archive or a DiskCopy image: its disks into the cache, once per
// file version; the first is the one mounted.
void resolveExchange(MediaSourceResult& r, const fs::path& cacheDir)
{
    const std::string path = r.localPath;
    const std::string k = key(fileKey(path));
    std::vector<uint8_t> bytes;
    if (!readFile(pom2::fsPath(path), bytes, r.error)) { r.ok = false; return; }
    std::vector<exchange::Image> images;
    std::string note;
    if (!exchange::convert(pom2::utf8(pom2::fsPath(path).filename()), bytes, images, note, r.error)) {
        r.ok = false;
        return;
    }
    // One cache file per disk. Two disk records "ULTIMA.V.1" and "ULTIMA.V.2"
    // both name "ULTIMA.V.po" (the stem stops at the last period), and so do
    // a GAME.shk's disk "GAME" and its files' volume: the second landed on
    // the first's file and could never be mounted. The FIRST image of a name
    // keeps it — the one a cache made before holds — and a later one takes a
    // "~N" no other image has, whatever its case or normal form (`nameFold`).
    // A name too long for a host is cut (`cacheLeaf`; a ShrinkIt record's
    // path runs to 1024 bytes): uncut, the copy could not be written and the
    // archive was refused.
    std::vector<std::string> leaves(images.size());
    {
        std::unordered_set<std::string> used;
        for (std::size_t i = 0; i < images.size(); ++i) {
            leaves[i] = cacheLeaf(cacheDir, k, safeName(images[i].name));
            if (!used.insert(nameFold(leaves[i])).second) leaves[i].clear();
        }
        for (std::size_t i = 0; i < images.size(); ++i) {
            if (!leaves[i].empty()) continue;
            const std::string name = boundedLeaf(safeName(images[i].name));
            std::string leaf = name;   // taken: the first pass tags it
            for (std::size_t tag = i + 1; used.count(nameFold(leaf)) != 0; tag += images.size())
                leaf = withTag(name, tag);
            // The builds of 2026-12-01 and 12-02 tagged the whole name: a
            // copy cached under it holds the guest's writes, and keeps it.
            if (const std::string whole = safeName(images[i].name); whole != name) {
                std::string wholeLeaf = withTag(whole, i + 1);
                for (std::size_t tag = i + 1 + images.size(); used.count(nameFold(wholeLeaf)) != 0; tag += images.size())
                    wholeLeaf = withTag(whole, tag);
                std::error_code wec;
                if (fs::is_regular_file(cacheDir / pom2::fsPath(k + "-" + wholeLeaf), wec)) leaf = wholeLeaf;
            }
            used.insert(nameFold(leaf));
            leaves[i] = leaf;
        }
    }
    // The zip and 7z paths' caps (kMaxSetImages, kMaxSetBytes) hold here too:
    // an archive of thousands of empty disk records (75 bytes each) used to
    // become as many cache files, each with its own fsync, on the thread
    // that took the drop (bug hunt 2026-12-08, reproduced with 3000). The
    // names above are computed over ALL the images, so a name never depends
    // on where the set stops.
    std::size_t keep = 1;
    {
        std::uint64_t total = images.front().bytes.size();
        for (; keep < images.size() && keep < kMaxSetImages; ++keep) {
            if (total + images[keep].bytes.size() > kMaxSetBytes) break;
            total += images[keep].bytes.size();
        }
    }
    std::error_code ec;
    for (std::size_t i = 0; i < keep; ++i) {
        fs::path dest = cacheDir / pom2::fsPath(k + "-" + leaves[i]);
        // A DiskCopy image an older POM2 converted to a .po, now converted to
        // a .2mg (ExchangeMedia.cpp, its $24 format byte): the .po copy holds
        // the guest's writes, and keeps serving them.
        // The old leaf is the old NAME's (`Name.po`), cut the way it was cut
        // then (cacheLeaf): a name past kMaxLeafBytes cut "Name.2mg" and
        // "Name.po" at the same length, and swapping the extension of the
        // cut leaf named a file that was never written.
        const std::string& name = images[i].name;
        if (name.size() > 4 && name.compare(name.size() - 4, 4, ".2mg") == 0 && !fs::is_regular_file(dest, ec)) {
            const fs::path legacy =
                cacheDir / pom2::fsPath(k + "-" + cacheLeaf(cacheDir, k, safeName(name.substr(0, name.size() - 4) + ".po")));
            if (fs::is_regular_file(legacy, ec)) dest = legacy;
        }
        // An image already unpacked holds the guest's writes: keep it.
        if (!fs::is_regular_file(dest, ec) && !writeFile(dest, images[i].bytes, r.error)) {
            r.ok = false;
            return;
        }
        if (i == 0) r.localPath = pom2::utf8(dest);
    }
    if (keep > 1)
        note += "; the first of " + std::to_string(keep)
              + " disks is mounted: change disk from the drive's menu";
    if (keep < images.size())
        note += ", " + std::to_string(images.size() - keep)
              + (images.size() - keep == 1 ? " more disk" : " more disks")
              + " left in the archive: POM2 unpacks at most "
              + std::to_string(kMaxSetImages) + " disks or "
              + std::to_string(kMaxSetBytes / (1024u * 1024u))
              + " MiB from one archive (unpack it to reach the others)";
    r.note += std::string(r.note.empty() ? "" : ", ") + note;
}

MediaSourceResult resolveArchiveOrUrl(const std::string& source, const fs::path& cacheDir,
                                      const std::atomic<bool>* abort, OlderCacheCopies older);

} // namespace

namespace {
// mediaSourceOf's record. Resolves run on the UI thread and on the Open URL
// thread alike.
std::mutex g_sourcesMutex;
std::map<std::string, std::string> g_sources;   // local image -> its source
} // namespace

MediaSourceResult resolveMediaSource(const std::string& source, const fs::path& cacheDir,
                                     const std::atomic<bool>* abort, OlderCacheCopies older)
{
    MediaSourceResult r = resolveArchiveOrUrl(source, cacheDir, abort, older);
    // What a URL or an archive gave, or the file itself, may still be an
    // exchange file: converted last.
    if (r.ok && isExchangeMedia(r.localPath)) {
        const std::string exchangeFile = r.localPath;
        resolveExchange(r, cacheDir);
        // A URL's download that does not convert is dropped, as an archive
        // that does not open is (resolveArchiveOrUrl): cached, it refused
        // the URL for good. Never a file the user gave (`source` itself).
        if (!r.ok && isHttpUrl(source) && exchangeFile != source) {
            std::error_code rmEc;
            fs::remove(pom2::fsPath(exchangeFile), rmEc);
        }
    }
    if (r.ok && r.localPath != source) {
        std::lock_guard<std::mutex> lock(g_sourcesMutex);
        g_sources[r.localPath] = source;
    }
    return r;
}

std::string mediaSourceOf(const std::string& localPath)
{
    std::lock_guard<std::mutex> lock(g_sourcesMutex);
    const auto it = g_sources.find(localPath);
    return it == g_sources.end() ? std::string() : it->second;
}

namespace {

MediaSourceResult resolveArchiveOrUrl(const std::string& source, const fs::path& cacheDir,
                                      const std::atomic<bool>* abort, OlderCacheCopies older)
{
    MediaSourceResult r;
    std::string path = source;
    // The download step 1 cached, if any. An archive in it that cannot be
    // opened is dropped (`dropBadDownload`): a cache hit opens no socket, so
    // a truncated zip or a server's error text that was not HTML, cached
    // once, refused that URL for good — even after the server was fixed —
    // and nothing in the UI empties the cache (bug hunt 2026-12-03). Only
    // the downloaded archive goes: the guest writes into the disks unpacked
    // out of it, never into it, and one that never opened has none.
    fs::path downloaded;
    const auto dropBadDownload = [&] {
        if (downloaded.empty()) return;
        std::error_code rmEc;
        fs::remove(downloaded, rmEc);
    };

    // 1. A URL: into the cache, once.
    if (isHttpUrl(source)) {
        const fs::path dest = mediaUrlCachePath(source, cacheDir);
        fs::path got;
        std::error_code ec;
        // The copy keeps the archive extension the download sniffed. A copy
        // an older POM2 cached under the 32-bit FNV key is NOT adopted: that
        // key is the collision the SHA-256 name closed (2026-11-07), and the
        // query string it ignores is free padding — a crafted URL fetched
        // once would have been served as the genuine one for good (bug hunt
        // 2026-11-17). It costs one download again.
        for (const char* ext : { "", ".zip", ".gz", ".7z" }) {
            fs::path c = dest;
            c += ext;
            if (!fs::is_regular_file(c, ec) || fs::file_size(c, ec) == 0) continue;
            // A page an older POM2 cached as a disk: drop it, fetch afresh.
            if (mediaBodyIsWebPage(head(c), fs::file_size(c, ec))) { fs::remove(c, ec); continue; }
            got = c;
            break;
        }
        if (!got.empty()) {
            r.fromCache = true;
        } else if (!download(source, dest, r.error, abort, got)) {
            return r;
        }
        path = pom2::utf8(got);
        r.note = r.fromCache ? "from the download cache" : "downloaded";
        downloaded = got;
    }

    // 2. An archive: its image into the cache, once per archive version (the
    //    key takes the archive's size and date, so a newer archive is
    //    unpacked afresh and an unchanged one keeps the guest's writes).
    if (isCompressedImage(path)) {
        std::error_code ec;
        const std::string id = fileKey(path);
        const std::string k = key(id);
        std::vector<uint8_t> packed, image;
        if (!readFile(pom2::fsPath(path), packed, r.error)) return r;
        std::string member;
        if (const bool sevenZip = endsWith(lower(path), ".7z"); sevenZip || endsWith(lower(path), ".zip")) {
            ArchiveImages members;
            if (!members.open(packed, sevenZip, r.error)) { dropBadDownload(); return r; }
            const std::string from = std::string(" from the ") + members.kind;
            member = members.names.front();
            // Each disk has its own leaf (`assignLeaves`); the copies an older
            // POM2 made under a shared one move first — once per key. The
            // marker `<k>.leaves` (no '-' after the key: no member's copy, and
            // not a disk of the set) says this key's files are the new
            // layout's: written before any of them, so a bare-name file met
            // with the marker absent can only be an older POM2's. Without it
            // a later mount, finding a member's copy missing (the set cap, a
            // failed write, a file removed), moved another member's saves
            // into it.
            //
            // A file the move would rename may be in a drive: restored at
            // launch from its cache path, or mounted by an older POM2's run of
            // this archive. Renamed under it, the mount saved into a name the
            // new layout no longer uses (or that another disk now owns), and
            // every later open of the archive served the copy without those
            // saves. So while a live medium holds one of them, nothing moves
            // and no marker is written: this open is served the older layout
            // as it stands — the guest's saves are in it — and the move is
            // made at an open after that disk has left the drive. A resolve
            // told to leave older copies (`OlderCacheCopies::Leave`: the
            // command line's, made before the remembered drives are mounted,
            // and pom2_headless's) waits in the same way.
            //
            // The drives of ANOTHER POM2 process count too (2026-12-02):
            // `cacheCopyInUse` asks `mediaFileIsMounted`, which, when this
            // process's registry says no, tests the operating-system lock
            // every claim holds (MediaFileLock.h — a lock file per mounted
            // path in the user's temporary folder, taken off `stateMutex`).
            // So a second window on the same user data folder no longer
            // moves a file under the first one's mount. Best effort, as that
            // header says: an older POM2, which takes no lock, is not seen,
            // and neither is a window whose lock could not be taken.
            //
            // A ShrinkIt, DiskCopy or A2R member's copy takes along the disks
            // converted out of it (`moveCacheCopy`), and waits while a drive
            // holds one of them (`cacheCopyInUse`).
            bool movesWait = false;
            if (members.renamesLeaves()) {
                const fs::path marker = cacheDir / pom2::fsPath(k + ".leaves");
                const LeafLayout layout = leafLayout(marker);
                const auto moves = layout == LeafLayout::Bare        ? members.sharedLeafMoves(cacheDir, k)
                                 : layout == LeafLayout::AsciiCase   ? members.asciiCaseLeafMoves(cacheDir, k)
                                                                     : std::vector<ArchiveImages::LeafMove>();
                for (const auto& m : moves)
                    if (older == OlderCacheCopies::Leave || cacheCopyInUse(m.from)) {
                        movesWait = true;
                        break;
                    }
                if (movesWait) {
                    if (layout == LeafLayout::Bare) members.keepBareLeaves(cacheDir, k);
                    else members.keepLeavesOf(moves);
                } else if (layout != LeafLayout::Folded) {
                    std::string stuck;
                    if (!ArchiveImages::adoptSharedLeafCopies(moves, stuck)) {
                        r.error = "the media cache could not move " + stuck
                                + " to its new name (another program may hold it open; try again)";
                        return r;
                    }
                    std::string why;
                    if (!writeFile(marker, std::vector<uint8_t>(std::begin(kFoldedLayout), std::end(kFoldedLayout) - 1),
                                   why)) {
                        r.error = "the media cache cannot record its layout: " + why;
                        return r;
                    }
                }
            }
            // The set stops at the caps; the mounted disk is always in it.
            std::string capLimit;
            const std::size_t leftOut = members.capSet(capLimit, cacheDir, k);
            // The first disk is read first: a .7z decodes its block once and
            // the others come out of that block's cache.
            // A copy an older POM2 made under the 32-bit key (`legacyKey`) is
            // served where it stands while it cannot move.
            const fs::path fresh = cacheDir / pom2::fsPath(k + "-" + members.leaves.front());
            const fs::path dest = adoptLegacyCopy(
                cacheDir / pom2::fsPath(legacyKey(id) + "-" + safeName(member)), fresh, older);
            movesWait = movesWait || dest != fresh;
            if (dest != fresh) {
                // Its name does not lead to the set's other disks: mediaSetOf
                // finds them through this.
                const std::string at = pom2::mediaPathKey(pom2::utf8(dest));
                std::lock_guard<std::mutex> lock(g_legacyMutex);
                g_legacySetKeys[at] = k;
            }
            const bool cached = fs::is_regular_file(dest, ec);
            if (!cached && !members.read(packed, 0, image, r.error)) { dropBadDownload(); return r; }
            if (!cached && !writeFile(dest, image, r.error)) return r;
            // The playlist's order, for mediaSetOf; none, and a stale one goes.
            // Written once the mounted disk is in place: a refused archive
            // leaves nothing in the cache.
            {
                const fs::path order = playlistCachePath(cacheDir, k);
                if (members.playlist.empty()) {
                    fs::remove(order, ec);
                } else {
                    std::string lines;
                    for (const auto& leaf : members.leaves) lines += leaf + "\n";
                    std::ifstream in(order, std::ios::binary);
                    const std::string kept((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                    std::string ignored;
                    if (kept != lines) writeFile(order, std::vector<uint8_t>(lines.begin(), lines.end()), ignored);
                }
            }
            // The other disks of the set land beside the first, under the same
            // key, so mediaSetOf() finds them and the drive can change to them.
            // A .7z's are read block by block, the mounted disk's block first:
            // the reader keeps one decoded block, and in the playlist's order a
            // set that went back and forth between two blocks decoded each of
            // them again for every disk. `capSet` counted the reads in this
            // order. The leaves are settled already: no name depends on it.
            //
            // Nor does which disk fills a file: while older cache names are
            // kept (`keepBareLeaves`), two disks can share one leaf, and the
            // older POM2 filled that file with the FIRST of them in `names`
            // order — the one `sharedLeafMoves` later moves it to. Block by
            // block, a later disk could fill a missing one first, and its
            // bytes then went under the other disk's name for good. So a disk
            // is written only once every earlier disk whose leaf folds like
            // its own (`nameFold`: a host may store the two as one file) has
            // its copy; otherwise it waits for an open that makes the move.
            // With every leaf its own (`assignLeaves`), this never holds one back.
            std::unordered_map<std::string, std::vector<std::size_t>> sameFold;
            for (std::size_t i = 0; i < members.names.size(); ++i)
                sameFold[nameFold(members.leaves[i])].push_back(i);
            const auto earlierLanded = [&](std::size_t i) {
                for (const std::size_t j : sameFold[nameFold(members.leaves[i])]) {
                    if (j >= i) break;
                    if (!fs::is_regular_file(cacheDir / pom2::fsPath(k + "-" + members.leaves[j]), ec)) return false;
                }
                return true;
            };
            std::vector<std::size_t> readOrder;
            for (std::size_t i = 1; i < members.names.size(); ++i) readOrder.push_back(i);
            if (members.isSevenZipKind) {
                const auto& entries = members.sevenZip.entries();
                const auto blockOf = [&](std::size_t i) { return entries[members.indices[i]].block; };
                const std::uint32_t first = blockOf(0);
                std::stable_sort(readOrder.begin(), readOrder.end(), [&](std::size_t a, std::size_t b) {
                    const bool laterA = blockOf(a) != first, laterB = blockOf(b) != first;
                    return laterA != laterB ? laterB : blockOf(a) < blockOf(b);
                });
            }
            for (const std::size_t i : readOrder) {
                const fs::path other = cacheDir / pom2::fsPath(k + "-" + members.leaves[i]);
                std::vector<uint8_t> bytes;
                std::string ignored;
                if (!fs::is_regular_file(other, ec) && earlierLanded(i) && members.read(packed, i, bytes, ignored))
                    writeFile(other, bytes, ignored);
            }
            if (members.names.size() > 1)
                r.note += std::string(r.note.empty() ? "" : ", ") + std::to_string(members.names.size())
                        + " disks in the " + members.kind
                        + (members.playlist.empty() ? std::string() : "'s playlist " + members.playlist)
                        + ": change disk from the drive's menu";
            if (movesWait)
                r.note += std::string(r.note.empty() ? "" : ", ") + "older cache names kept"
                        + (older == OlderCacheCopies::Leave ? "" : " while one of its disks is in a drive");
            if (leftOut > 0)
                r.note += std::string(r.note.empty() ? "" : ", ") + std::to_string(leftOut)
                        + (leftOut == 1 ? " more disk" : " more disks") + " left in the " + members.kind
                        + ": POM2 unpacks at most " + capLimit
                        + " from one archive (unpack it to reach the others)";
            r.localPath = pom2::utf8(dest);
            if (cached) {
                r.ok = true; r.fromCache = true;
                r.note += std::string(r.note.empty() ? "" : ", ") + safeName(member) + from + " (cached copy)";
                return r;
            }
            r.note += std::string(r.note.empty() ? "" : ", ") + safeName(member) + from;
        } else {
            std::string inner;
            if (!gunzip(packed, image, r.error, kMaxImageBytes, &inner)) { dropBadDownload(); return r; }
            std::string name = safeName(inner);
            if (inner.empty()) {
                name = safeName(pom2::utf8(pom2::fsPath(path).filename()));
                if (name.size() > 3 && endsWith(lower(name), ".gz"))
                    name.erase(name.size() - 3);              // drop ".gz"
            }
            // The name an older POM2 cached under the 32-bit key is the whole
            // one; a new copy's is cut to fit every host (`cacheLeaf`).
            const fs::path dest = adoptLegacyCopy(cacheDir / pom2::fsPath(legacyKey(id) + "-" + name),
                                                  cacheDir / pom2::fsPath(k + "-" + cacheLeaf(cacheDir, k, name)),
                                                  older);
            if (fs::is_regular_file(dest, ec)) {
                r.ok = true; r.fromCache = true; r.localPath = pom2::utf8(dest);
                r.note += std::string(r.note.empty() ? "" : ", ") + "ungzipped (cached copy)";
                return r;
            }
            if (!writeFile(dest, image, r.error)) return r;
            r.localPath = pom2::utf8(dest);
            r.note += std::string(r.note.empty() ? "" : ", ") + "ungzipped";
        }
        r.ok = true;
        return r;
    }

    r.ok = true;
    r.localPath = path;
    return r;
}

} // namespace

} // namespace pom2
