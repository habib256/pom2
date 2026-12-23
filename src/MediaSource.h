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

// MediaSource — a disk given as an http(s) URL, a .gz, a .zip, a .7z or an exchange
// file (a ShrinkIt archive, a DiskCopy 4.2 image, an A2R flux capture:
// ExchangeMedia.h), turned
// into a plain local image the rest of POM2 mounts as it mounts any file.
//
// The TNFS shape (TnfsMedia.h), for the same reasons: no second mount path,
// and writes go somewhere honest. A URL is downloaded with the host's curl
// (as RomFetch does); a .gz is inflated, a .zip gives up its disk images
// (the first, or its playlist's first, is mounted; the others land beside
// it up to the set's caps — stb's inflater, ZipMember.h), and so does a .7z (the LZMA SDK,
// SevenZipArchive.h). The result lands in the media cache
// under a name keyed on its source, and a second mount of the same source
// reuses it — so what the guest writes stays in the cache copy across
// sessions, and the archive or the server is never written to (izapple2's
// "overlay" idea, without a second file format). Everything here is file
// and network I/O: callers run it before taking stateMutex.

#ifndef POM2_MEDIA_SOURCE_H
#define POM2_MEDIA_SOURCE_H

#include "Utf8Path.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <filesystem>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace pom2 {

/// http:// or https:// (case-insensitive).
bool isHttpUrl(const std::string& source);
/// Ends in .gz, .zip or .7z (case-insensitive).
bool isCompressedImage(const std::string& source);
/// A local exchange file a drive cannot take as it is (ExchangeMedia.h):
/// ShrinkIt .shk/.sdk/.bxy/.sea, DiskCopy .dc/.dc42, Applesauce .a2r, Trackstar .app, and a
/// .image whose header is DiskCopy 4.2's (read from the file).
bool isExchangeMedia(const std::string& source);
/// Any of them: a source resolveMediaSource has work to do on.
inline bool needsMediaResolve(const std::string& source)
{
    return isHttpUrl(source) || isCompressedImage(source) || isExchangeMedia(source);
}

/// `<user data>/media_cache`.
std::filesystem::path mediaCacheDir();

/// The disks unpacked from the same source as `image`, itself included, in
/// name order: what a drive holding `image` can change to. An image this
/// module did not put in `cacheDir` is a set of one; so is a copy an older
/// POM2 cached under the key of before 2026-11-07, unless a resolve of this
/// process served it where it stands (its set is then the archive's).
std::vector<std::string> mediaSetOf(const std::string& image, const std::filesystem::path& cacheDir);
/// The name to show for a disk: a cached image's file name without the key
/// MediaSource put in front of it.
inline std::string mediaDisplayName(const std::string& image)
{
    const std::string name = utf8(fsPath(image).filename());
    const bool keyed = name.size() > 33 && name[32] == '-'
        && std::all_of(name.begin(), name.begin() + 32, [](char c) {
            return std::isxdigit(static_cast<unsigned char>(c)) != 0;
        });
    return keyed ? name.substr(33) : name;
}

/// Where a URL's download is cached (before any archive extension the
/// download adds: a zip or gzip served under a name without one). A long
/// last segment is cut so the name fits every host, unless a copy is
/// already cached under the whole one: looks at the cache, no lock held.
std::filesystem::path mediaUrlCachePath(const std::string& url,
                                        const std::filesystem::path& cacheDir);
/// The first bytes of a download are an HTML / XML page (a soft 404, a
/// login wall) or, in a body smaller than any disk, plain text (a server's
/// error): not a disk, refused, never cached. `size`: the whole body's.
bool mediaBodyIsWebPage(const std::vector<uint8_t>& head, std::uintmax_t size = 0);
/// ".zip", ".gz" or ".7z" when the bytes start like one, else nullptr.
const char* mediaArchiveExtension(const std::vector<uint8_t>& head);
/// The most a URL's download may weigh: a disk's, or for a .zip/.7z/.gz
/// URL what the same archive may weigh as a local file.
std::uintmax_t mediaDownloadCeiling(const std::string& url);
/// The same, once the body's first bytes are known: a zip, gzip or 7z body
/// (mediaArchiveExtension) gets the archive's ceiling whatever the URL says.
std::uintmax_t mediaDownloadCeiling(const std::string& url, const std::vector<uint8_t>& head);
/// A redirect may not lead here: localhost and *.localhost, 127/8, 0/8,
/// 169.254/16, ::, ::1, fe80::/10 and their IPv4-mapped forms. Literal
/// addresses and those names only — a download resolves the rest itself.
bool mediaHostIsLocal(const std::string& host);
/// A host NAME about to be fetched (the first hop or a redirect's), given the
/// addresses it resolved to, IPv4 and IPv6: refused when any of them is local
/// or there is none — but an fe80::/10 one beside others is only left out: a
/// router's multicast DNS adds the machine's own link-local address to a
/// public name's, and curl could not use it without its scope; alone it is
/// refused. `pin` gets curl's `--resolve` entry for them
/// (`host:port:a,[b]`), so curl cannot look the name up again.
bool mediaResolvedHostAllowed(const std::string& host, const std::string& port,
                              const std::vector<std::string>& addresses,
                              std::string& pin, std::string& why);
/// The proxy curl would use for `scheme` ("http" / "https") and a host NAME,
/// from the environment as curl reads it, or "" (none, or no_proxy names the
/// host, or holds its address). `env(name)` returns a variable's value, "" when absent.
std::string mediaProxyFor(const std::string& scheme, const std::string& host,
                          const std::function<std::string(const char*)>& env);
/// A Location header read against the URL that answered it.
std::string mediaRedirectTarget(const std::string& base, const std::string& location);

/// The refusal shown when `archive` (a .zip, a .7z, a .gz or a URL) was given as a
/// disk and could not be opened: what failed, in the archive's own words —
/// not "this is no disk image", which a .gz that failed its CRC is not.
std::string explainMediaSourceRefusal(const std::string& archive,
                                      const std::string& error);

struct MediaSourceResult {
    bool        ok = false;
    std::string localPath;   ///< the image to mount (== source when nothing to do)
    bool        fromCache = false;
    std::string note;        ///< what was done, for the status line
    std::string error;
};

/// What a resolve does with the copies an older POM2 left in the cache under
/// names this one no longer gives (a disk under the 32-bit key of before
/// 2026-11-07, two members of an archive under one name). `Move` takes them
/// to their new names — once, and never under a disk in a drive of this
/// process or of another POM2 on this computer (`mediaFileIsMounted`,
/// MediaFileLock.h). `Leave` serves them where they stand and
/// moves nothing: for a resolve that cannot know which files a drive will
/// use — the command line's, made before the drives remembered from the
/// last session are mounted — or one whose drives are not the user's
/// (`pom2_headless`, beside a POM2 window on the same cache). The move then
/// waits for an open in the app.
enum class OlderCacheCopies { Move, Leave };

/// Resolve `source` into `cacheDir`. A source needing nothing comes back as
/// itself. `abort`, when given, is polled during a download.
MediaSourceResult resolveMediaSource(const std::string& source,
                                     const std::filesystem::path& cacheDir,
                                     const std::atomic<bool>* abort = nullptr,
                                     OlderCacheCopies older = OlderCacheCopies::Move);

/// The source this process last resolved into `localPath` (the archive or
/// the URL a disk came out of), or "" for a file no resolve produced. Only
/// the image a resolve RETURNED: the other disks of a set are not what
/// resolving the source again would mount. The browser's Copy link puts the
/// source in the link, which a cached copy's path cannot be.
std::string mediaSourceOf(const std::string& localPath);

} // namespace pom2

#endif // POM2_MEDIA_SOURCE_H
