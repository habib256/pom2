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

// media_source — a .gz, a .zip, a .7z or a URL turned into a mountable local
// image (MediaSource.h). The archives are built here (stored deflate blocks, a
// stored zip member) or embedded (SevenZipFixtures.h), so the test needs no
// tool and no network:
//
//  1. a .dsk.gz inflates into the cache, byte for byte; the second resolve
//     reuses the cached copy (the guest's writes live there)
//  2. a .zip with a text file and a disk picks the disk
//  3. a .zip with no disk, a damaged .gz: refused with a reason
//  4. an unreachable URL fails cleanly (curl's exit, no partial file)
//  5. the predicates
//  6. a .7z: its first disk mounted, the other beside it; a .7z packed with
//     a method POM2 lacks refused as such
//  7. an archive's own .m3u: its first disk mounted, its disks and its
//     order for the drive's change menu
//  8. what one archive may write: entries sharing their data refused; a set
//     past 100 images or 128 MiB mounts its first disk and stops there,
//     nothing over the cap in the cache
//  9. two members with one leaf (two folders, or two cases): both reachable,
//     an older POM2's shared copy moved once to the member it holds
// 10. names the cache must make: two ShrinkIt disks with one stem, a zip
//     name that is not UTF-8, a member name too long for a host; two names
//     a host stores as one file (another case, another normal form); a
//     gzip's, a ShrinkIt disk's or a URL's name too long for a host
// 11. an older POM2's shared copy in a drive: nothing moves and no layout
//     marker is written while a medium holds it — the open is served the
//     older names, saves and all — and the move is made once it is ejected;
//     the same for a copy under the key of before 2026-11-07, and for a
//     resolve told to leave older copies (the command line's); a ShrinkIt
//     copy waits while its converted disk is in a drive and takes that disk
//     along when it moves; the copies of the 2026-12-01/02 builds (names
//     told apart by ASCII case, a long name uncut) move to the names folded
//     as hosts fold them, once; a copy under the old key served in place
//     still offers the archive's other disks
// 12. a .7z's solid blocks: the set stops at 256 MiB of them; a playlist
//     going back and forth between two blocks still lands every disk (each
//     block decoded once); the playlist's own block counts too
// 13. a .7z's blocks and the cache: a disk already cached decodes nothing,
//     so a set cached whole keeps every disk; with older cache names kept,
//     a shared name is filled with the disk an older POM2 put there, never
//     with another read before it

#include "TestTempPath.h"
#include "Disk35Image.h"
#include "DiskImage.h"
#include "MediaAutosave.h"
#include "MediaSource.h"
#include "MediaRequest.h"
#include "ThreadGuard.h"
#include "HttpStub.h"
#include "ChildProcess.h"
#include "SocketUtil.h"
#include <atomic>
#include <chrono>
#include <functional>
#include <thread>
#include "NuFxArchive.h"
#include "SevenZipFixtures.h"
#include "Utf8Path.h"
#include "ZipMember.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <vector>

#ifndef _WIN32
#include <csignal>
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
#if POM2_HAS_SOCKETS
using namespace pom2test;
#endif

namespace {

int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    ++g_fail; } } while (0)

uint32_t crc32(const std::vector<uint8_t>& d)
{
    uint32_t c = 0xFFFFFFFFu;
    for (uint8_t b : d) {
        c ^= b;
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

void p16(std::vector<uint8_t>& o, uint32_t v) { o.push_back(uint8_t(v)); o.push_back(uint8_t(v >> 8)); }
void p32(std::vector<uint8_t>& o, uint32_t v) { p16(o, v & 0xFFFF); p16(o, v >> 16); }

// gzip of `data` in stored deflate blocks (BTYPE 00), with FNAME — or
// without one when `name` is null (`gzip -n`, or gzip reading stdin).
std::vector<uint8_t> gzipStored(const std::vector<uint8_t>& data, const char* name)
{
    std::vector<uint8_t> o = { 0x1F, 0x8B, 8, uint8_t(name ? 0x08 : 0), 0, 0, 0, 0, 0, 3 };
    if (name) {
        for (const char* p = name; *p; ++p) o.push_back(uint8_t(*p));
        o.push_back(0);
    }
    std::size_t at = 0;
    do {
        const std::size_t n = std::min<std::size_t>(65535, data.size() - at);
        o.push_back(at + n == data.size() ? 1 : 0);          // BFINAL, BTYPE 00
        p16(o, uint32_t(n)); p16(o, uint32_t(~n & 0xFFFF));
        o.insert(o.end(), data.begin() + std::ptrdiff_t(at), data.begin() + std::ptrdiff_t(at + n));
        at += n;
    } while (at < data.size());
    p32(o, crc32(data));
    p32(o, uint32_t(data.size()));
    return o;
}

// A zip of stored members.
std::vector<uint8_t> zipStored(const std::vector<std::pair<std::string, std::vector<uint8_t>>>& files)
{
    std::vector<uint8_t> o, cd;
    for (const auto& [name, data] : files) {
        const uint32_t off = uint32_t(o.size()), c = crc32(data), n = uint32_t(data.size());
        p32(o, 0x04034B50); p16(o, 20); p16(o, 0); p16(o, 0); p16(o, 0); p16(o, 0);
        p32(o, c); p32(o, n); p32(o, n); p16(o, uint32_t(name.size())); p16(o, 0);
        o.insert(o.end(), name.begin(), name.end());
        o.insert(o.end(), data.begin(), data.end());
        p32(cd, 0x02014B50); p16(cd, 20); p16(cd, 20); p16(cd, 0); p16(cd, 0); p16(cd, 0); p16(cd, 0);
        p32(cd, c); p32(cd, n); p32(cd, n); p16(cd, uint32_t(name.size())); p16(cd, 0); p16(cd, 0);
        p16(cd, 0); p16(cd, 0); p32(cd, 0); p32(cd, off);
        cd.insert(cd.end(), name.begin(), name.end());
    }
    const uint32_t cdOff = uint32_t(o.size());
    o.insert(o.end(), cd.begin(), cd.end());
    p32(o, 0x06054B50); p16(o, 0); p16(o, 0); p16(o, uint32_t(files.size())); p16(o, uint32_t(files.size()));
    p32(o, uint32_t(cd.size())); p32(o, cdOff); p16(o, 0);
    return o;
}

// A ShrinkIt archive of stored disk records, laid out from [B] File Type
// Note $E0/$8002 (exchange_media_test's builder, with a disk-image thread):
// version 0, the block size as the storage type, the block count as aux.
std::vector<uint8_t> nufxDisks(const std::vector<std::pair<std::string, std::vector<uint8_t>>>& disks)
{
    std::vector<uint8_t> a = { 0x4E, 0xF5, 0x46, 0xE9, 0x6C, 0xE5, 0, 0 };   // "NuFile"
    p32(a, uint32_t(disks.size()));
    a.resize(48, 0);
    const uint16_t masterCrc = pom2::nufx::crc16(0, a.data() + 8, 40);
    a[6] = uint8_t(masterCrc);
    a[7] = uint8_t(masterCrc >> 8);
    for (const auto& [name, data] : disks) {
        std::vector<uint8_t> h = { 0x4E, 0xF5, 0x46, 0xD8, 0, 0 };            // "NuFX", CRC below
        p16(h, 58); p16(h, 0); p32(h, 1);                 // attribCount, version 0, one thread
        p16(h, 1); p16(h, '/');                           // ProDOS, separator
        p32(h, 0xE3); p32(h, 0); p32(h, uint32_t(data.size() / 512));
        p16(h, 512);                                      // block size
        h.resize(h.size() + 24, 0);                       // three dates
        p16(h, uint32_t(name.size()));
        h.insert(h.end(), name.begin(), name.end());
        p16(h, 2); p16(h, 0); p16(h, 1); p16(h, 0);       // data class, stored, disk image, no CRC
        p32(h, uint32_t(data.size())); p32(h, uint32_t(data.size()));
        const uint16_t crc = pom2::nufx::crc16(0, h.data() + 6, h.size() - 6);
        h[4] = uint8_t(crc);
        h[5] = uint8_t(crc >> 8);
        a.insert(a.end(), h.begin(), h.end());
        a.insert(a.end(), data.begin(), data.end());
    }
    return a;
}

void put(const fs::path& p, const std::vector<uint8_t>& d)
{
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(d.data()), std::streamsize(d.size()));
}

std::vector<uint8_t> get(const std::string& p)
{
    std::ifstream f(p, std::ios::binary);
    return { std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>() };
}


} // namespace


int main()
{
#if POM2_HAS_SOCKETS
    // The host's own proxy and curl settings are not this test's.
    for (const char* name : { "http_proxy", "HTTP_PROXY", "https_proxy", "HTTPS_PROXY", "all_proxy", "ALL_PROXY",
                              "no_proxy", "NO_PROXY", "CURL_HOME" })
        setVar(name, "");
#endif
    const fs::path dir = pom2test::tempDir() / "pom2_media_source_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path cache = dir / "cache";

    std::vector<uint8_t> disk(143360);
    for (std::size_t i = 0; i < disk.size(); ++i) disk[i] = uint8_t(i * 13 + (i >> 8));

    {
        const auto trackstar = dir / "capture.app";
        std::vector<uint8_t> bytes(40 * 6656);
        bytes[129] = 0xff;
        bytes[6656 - 2] = 1;
        put(trackstar, bytes);
        CHECK(pom2::needsMediaResolve(trackstar.string()));
        const auto got = pom2::resolveMediaSource(trackstar.string(), cache);
        CHECK(got.ok && fs::path(got.localPath).extension() == ".woz");
        const auto woz = get(got.localPath);
        CHECK(woz.size() == 2048 && woz[22] == 1);
        CHECK(get(trackstar.string()) == bytes);
    }

    // 0. Hostile zip offsets (bug hunt 2026-11-17). The bounds were `cd + 46
    //    > n`, which wraps on wasm32 for a uint32 offset near 4 GiB and read
    //    before the buffer (ASan, browser build). On 64-bit the old form held,
    //    so this pins that every walk REFUSES them cleanly; the subtraction
    //    form is what keeps a 32-bit size_t honest.
    {
        std::string err;
        std::vector<std::string> names;
        std::vector<uint8_t> out;
        std::vector<uint8_t> eocdOnly(178, 0);
        p32(eocdOnly, 0x06054B50); p16(eocdOnly, 0); p16(eocdOnly, 0);
        p16(eocdOnly, 1); p16(eocdOnly, 1); p32(eocdOnly, 46); p32(eocdOnly, 0xFFFFFFF0u); p16(eocdOnly, 0);
        CHECK(!pom2::listZipMembers(eocdOnly, names, err));
        CHECK(!pom2::readZipMember(eocdOnly, "a", out, err, 1 << 20));
        // [B] PKWARE APPNOTE §4.3.16 permits a full 65535-byte ZIP comment.
        auto commented = zipStored({ { "disk", { 42 } } });
        commented[commented.size() - 2] = 0xFF;
        commented.back() = 0xFF;
        commented.insert(commented.end(), 65535, 'x');
        CHECK(pom2::readZipMember(commented, "disk", out, err, 1 << 20) &&
              out == std::vector<uint8_t>{42});

        const auto single = zipStored({ { "disk", { 42 } } });
        const auto end = single.size() - 22;
        const auto central = end - 46 - 4;
        for (auto field : {end + 4, end + 6, end + 8, central + 34}) {
            auto split = single;
            ++split[field];
            CHECK(!pom2::readZipMember(split, "disk", out, err, 1 << 20));
            CHECK(out.empty() && err.find("disk") != std::string::npos);
        }

        // A good central entry whose local-header offset is near 4 GiB.
        std::vector<uint8_t> farLocal = zipStored({ { "a", { 1, 2, 3 } } });
        const std::size_t cdAt = farLocal.size() - 22 - (46 + 1);
        for (int k = 0; k < 4; ++k) farLocal[cdAt + 42 + k] = uint8_t(0xFFFFFFF0u >> (8 * k));
        CHECK(pom2::listZipMembers(farLocal, names, err) && names.size() == 1);
        CHECK(!pom2::readZipMember(farLocal, "a", out, err, 1 << 20));
        // listZipEntries + readZipEntry read what readZipMember reads.
        const std::vector<uint8_t> two = zipStored({ { "x", { 7 } }, { "y", { 8, 9 } } });
        std::vector<pom2::ZipEntry> entries;
        CHECK(pom2::listZipEntries(two, entries, err) && entries.size() == 2);
        std::vector<uint8_t> viaEntry, viaName;
        CHECK(entries.size() == 2 && pom2::readZipEntry(two, entries[1], viaEntry, err, 1 << 20) &&
              pom2::readZipMember(two, "y", viaName, err, 1 << 20) &&
              viaEntry == viaName && viaName == std::vector<uint8_t>({ 8, 9 }));
    }

    // 0b. A copy an older POM2 cached under the 32-bit FNV key is not
    //     adopted (bug hunt 2026-11-17): that key collides, and the query it
    //     ignores is free padding. Seeded under this URL's own legacy name;
    //     the URL itself is unreachable (local port 9), so nothing leaves
    //     the machine and the only way to "succeed" is to serve the seed.
    {
        const std::string url = "http://127.0.0.1:9/legacy.dsk";
        uint32_t h = 2166136261u;
        for (unsigned char c : url) h = (h ^ c) * 16777619u;
        char key[9];
        std::snprintf(key, sizeof key, "%08x", h);
        fs::create_directories(cache);
        put(cache / (std::string(key) + "-legacy.dsk"), disk);
        const auto r = pom2::resolveMediaSource(url, cache);
        CHECK(!r.ok && "a legacy FNV-keyed copy was served for a URL");
        CHECK(!fs::exists(pom2::mediaUrlCachePath(url, cache)));
    }

    // 1. .gz
    put(dir / "game.dsk.gz", gzipStored(disk, "game.dsk"));
    auto r = pom2::resolveMediaSource((dir / "game.dsk.gz").string(), cache);
    CHECK(r.ok && !r.fromCache);
    CHECK(fs::path(r.localPath).filename().string().find("game.dsk") != std::string::npos);
    CHECK(get(r.localPath) == disk);
    // Exercise the UI's asynchronous path without relying on a network.
    {
        pom2::MediaRequest request;
        pom2::MediaSourceResult result;
        const auto input = (dir / "game.dsk.gz").string();
        std::string source;
        auto consume = [&] {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
            while (!request.take(source, result)) {
                if (std::chrono::steady_clock::now() >= deadline) return false;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            return true;
        };
        CHECK(!request.busy() && !request.take(source, result));
        CHECK(request.start(input, cache));
        CHECK(request.busy() && !request.start(input, cache));
        CHECK(consume());
        CHECK(source == input && result.ok && result.localPath == r.localPath);
        CHECK(!request.busy() && !request.take(source, result));
        CHECK(request.start(input, cache));
        request.cancel();
        CHECK(consume());
        CHECK(!result.ok && !result.error.empty());
        CHECK(request.start(input, cache)); // destructor joins a pending worker
    }
    { // the guest writes to the cached copy; the next resolve keeps them
        std::fstream f(r.localPath, std::ios::in | std::ios::out | std::ios::binary);
        f.seekp(5); f.put(char(0x5A));
    }
    auto again = pom2::resolveMediaSource((dir / "game.dsk.gz").string(), cache);
    CHECK(again.ok && again.fromCache && again.localPath == r.localPath);
    CHECK(get(again.localPath)[5] == 0x5A);

    {
        auto gz = gzipStored(disk, "game.dsk");
        gz[3] |= 0x02;
        const std::size_t crcAt = 10 + sizeof("game.dsk");
        const auto headerCrc = crc32({gz.begin(), gz.begin() + crcAt});
        gz.insert(gz.begin() + crcAt, {uint8_t(headerCrc), uint8_t(headerCrc >> 8)});
        std::vector<uint8_t> decoded;
        std::string error;
        CHECK(pom2::gunzip(gz, decoded, error, disk.size()) && decoded == disk);
        gz[4] ^= 1;    // timestamp, covered by FHCRC
        CHECK(!pom2::gunzip(gz, decoded, error, disk.size()) && error.find("header CRC") != std::string::npos);
        gz = gzipStored(disk, "game.dsk");
        gz[3] |= 0x20; // a reserved flag alone
        CHECK(!pom2::gunzip(gz, decoded, error, disk.size()) && error.find("reserved") != std::string::npos);
    }

    // 2. .zip: the disk, not the readme.
    put(dir / "pack.zip", zipStored({ { "README.TXT", { 'h', 'i' } },
                                      { "__MACOSX/._game.po", { 0 } },
                                      { "disks/game.po", disk } }));
    r = pom2::resolveMediaSource((dir / "pack.zip").string(), cache);
    CHECK(r.ok && get(r.localPath) == disk);
    CHECK(fs::path(r.localPath).filename().string().find("game.po") != std::string::npos);

    // 3. Refusals.
    put(dir / "notes.zip", zipStored({ { "a.txt", { 'x' } } }));
    r = pom2::resolveMediaSource((dir / "notes.zip").string(), cache);
    CHECK(!r.ok && r.error.find("no disk image") != std::string::npos);
    auto bad = gzipStored(disk, "x.dsk");
    bad[bad.size() - 9] ^= 0xFF;                        // the last data byte
    put(dir / "bad.dsk.gz", bad);
    r = pom2::resolveMediaSource((dir / "bad.dsk.gz").string(), cache);
    CHECK(!r.ok && r.error.find("CRC") != std::string::npos);
    { // the drop's refusal says what failed, not "no disk image format"
        const std::string why = pom2::explainMediaSourceRefusal((dir / "bad.dsk.gz").string(), r.error);
        CHECK(why.find("bad.dsk.gz") != std::string::npos && why.find("CRC") != std::string::npos);
        CHECK(why.find("match no Apple II disk format") == std::string::npos);
    }

    // 3b. '#' and '?' belong to a URL's query and fragment only. In a local
    //     path, a zip member or a gzip name they are part of the name: cut
    //     there, a FNAME-less "a#b.dsk.gz" threw std::out_of_range (the
    //     ".gz" erase ran past a one-letter name), a zip's "Disk #1.dsk" was
    //     "no disk image", and the cache copy lost its extension.
    {
        auto endsWith = [](const std::string& s, const std::string& x) {
            return s.size() >= x.size() && s.compare(s.size() - x.size(), x.size(), x) == 0;
        };
        put(dir / "a#b.dsk.gz", gzipStored(disk, nullptr));
        r = pom2::resolveMediaSource((dir / "a#b.dsk.gz").string(), cache);
        CHECK(r.ok && endsWith(fs::path(r.localPath).filename().string(), "a#b.dsk"));
        CHECK(r.ok && get(r.localPath) == disk);

        fs::create_directories(dir / "#games", ec);
        put(dir / "#games" / "x.dsk.gz", gzipStored(disk, nullptr));
        r = pom2::resolveMediaSource((dir / "#games" / "x.dsk.gz").string(), cache);
        CHECK(r.ok && endsWith(fs::path(r.localPath).filename().string(), "-x.dsk"));

        put(dir / "hash.zip", zipStored({ { "Side #2/Disk #1.dsk", disk } }));
        r = pom2::resolveMediaSource((dir / "hash.zip").string(), cache);
        CHECK(r.ok && endsWith(fs::path(r.localPath).filename().string(), "Disk #1.dsk"));

        put(dir / "named.gz", gzipStored(disk, "Disk #1.dsk"));
        r = pom2::resolveMediaSource((dir / "named.gz").string(), cache);
        CHECK(r.ok && endsWith(fs::path(r.localPath).filename().string(), "Disk #1.dsk"));
    }

    // 3c. One archive, two spellings (a symlinked folder; macOS's /tmp is
    //     /private/tmp): one cache copy, so the guest's writes are found
    //     again whichever path the next mount names.
    {
        fs::create_directories(dir / "real", ec);
        put(dir / "real" / "twice.dsk.gz", gzipStored(disk, "twice.dsk"));
        std::error_code lec;
        fs::create_directory_symlink(dir / "real", dir / "link", lec);
        if (!lec) {
            const auto a = pom2::resolveMediaSource((dir / "real" / "twice.dsk.gz").string(), cache);
            const auto b = pom2::resolveMediaSource((dir / "link" / "twice.dsk.gz").string(), cache);
            CHECK(a.ok && b.ok && b.fromCache && a.localPath == b.localPath);
        } else {
            std::printf("media_source: no symlink here (%s), spelling case skipped\n",
                        lec.message().c_str());
        }
    }

#ifndef _WIN32
    // A buffered write can succeed while close() fails (a full disk, quota,
    // or file-size limit). Never publish that truncated image into the cache.
    {
        const fs::path limitedCache = dir / "limited-cache";
        const fs::path source = dir / "limited.dsk.gz";
        const std::vector<uint8_t> small(512, 0x5A);
        put(source, gzipStored(small, "limited.dsk"));
        struct rlimit original{};
        CHECK(getrlimit(RLIMIT_FSIZE, &original) == 0);
        struct rlimit limited = original;
        limited.rlim_cur = 128;
        const auto handler = std::signal(SIGXFSZ, SIG_IGN);
        const int set = setrlimit(RLIMIT_FSIZE, &limited);
        CHECK(set == 0);
        if (set == 0) {
            const auto failed = pom2::resolveMediaSource(source.string(), limitedCache);
            CHECK(!failed.ok && failed.error.find("write failed") != std::string::npos);
            CHECK(setrlimit(RLIMIT_FSIZE, &original) == 0);
            CHECK(fs::is_empty(limitedCache));
            // A retry after the storage fault must extract the complete image,
            // not reuse a truncated cache entry left by the failed attempt.
            const auto retry = pom2::resolveMediaSource(source.string(), limitedCache);
            CHECK(retry.ok && !retry.fromCache && get(retry.localPath) == small);
        }
        std::signal(SIGXFSZ, handler);
    }
#endif

    // Failed publishing must report the rename error, not the "Success"
    // from cleaning up the temporary. A directory blocks it on all hosts.
    {
        const fs::path source = dir / "game.dsk.gz";
        const auto ready = pom2::resolveMediaSource(source.string(), cache);
        CHECK(ready.ok);
        if (ready.ok) {
            fs::remove(ready.localPath);
            fs::create_directory(ready.localPath);
            const auto blocked = pom2::resolveMediaSource(source.string(), cache);
            CHECK(!blocked.ok && !blocked.error.empty());
            CHECK(blocked.error.find(std::error_code{}.message()) == std::string::npos);
        }
    }

    // 4. An unreachable URL: a clean failure, nothing left in the cache.
    r = pom2::resolveMediaSource("http://127.0.0.1:9/nothing.dsk", cache);
    CHECK(!r.ok && !r.error.empty());
    bool partial = false;
    for (const auto& e : fs::directory_iterator(cache, ec))
        if (e.path().filename().string().find("nothing.dsk") != std::string::npos) partial = true;
    CHECK(!partial);

    // 4b. A body that is a web page is not a disk: never cached, and a copy
    //     an older build cached is dropped, so the next try downloads again
    //     instead of mounting the same HTML for good.
    {
        const std::string url = "http://127.0.0.1:9/soft404.dsk";
        const fs::path stale = pom2::mediaUrlCachePath(url, cache);
        CHECK(stale.filename().string().find("soft404.dsk") != std::string::npos);
        const std::string html = "\n  <!DOCTYPE html><html><body>Not found</body></html>";
        put(stale, std::vector<uint8_t>(html.begin(), html.end()));
        r = pom2::resolveMediaSource(url, cache);
        CHECK(!r.ok && !r.fromCache);
        CHECK(!fs::exists(stale));
        CHECK(pom2::mediaBodyIsWebPage(std::vector<uint8_t>(html.begin(), html.end())));
        const std::string xml = "<?xml version=\"1.0\"?><Error/>";
        CHECK(pom2::mediaBodyIsWebPage(std::vector<uint8_t>(xml.begin(), xml.end())));
        for (const std::string body : { "<head><title>Moved</title>", "<!-- moved -->", "{\"error\":\"no such file\"}",
                                        "Not found\r\n" })
            CHECK(pom2::mediaBodyIsWebPage(std::vector<uint8_t>(body.begin(), body.end())));
        CHECK(!pom2::mediaBodyIsWebPage(disk));
        {   // A disk whose first sector is text, cached and written to by the
            // guest: served again, and still there.
            const std::string forth = "http://127.0.0.1:9/forth-screens.dsk";
            const fs::path kept = pom2::mediaUrlCachePath(forth, cache);
            std::vector<uint8_t> screens(143360, ' ');
            screens[0] = '<'; screens[1] = '(';
            put(kept, screens);
            r = pom2::resolveMediaSource(forth, cache);
            CHECK(r.ok && r.fromCache && fs::file_size(kept) == 143360);
        }
        CHECK(!pom2::mediaBodyIsWebPage({ 'W', 'O', 'Z', '2' }));
        auto ext = [](const char* e) { return std::string(e ? e : ""); };
        CHECK(ext(pom2::mediaArchiveExtension(gzipStored(disk, "a.dsk"))) == ".gz");
        CHECK(ext(pom2::mediaArchiveExtension(zipStored({ { "a.dsk", disk } }))) == ".zip");
        CHECK(pom2::mediaArchiveExtension(disk) == nullptr);
    }

    // 4b'. A download that is an archive POM2 cannot open (a truncated zip, a
    //      server's error text that is not HTML) is dropped from the cache:
    //      a cache hit opens no socket, and it refused the URL for good
    //      (bug hunt 2026-12-03). A local archive the user gave stays.
    {
        const std::vector<uint8_t> zipped = zipStored({ { "a.dsk", disk } });
        const std::vector<uint8_t> cut(zipped.begin(), zipped.begin() + 40);   // a cut-off zip
        const std::string text = "{\"error\":\"quota exceeded\"}";
        struct Bad { const char* url; std::vector<uint8_t> body; const char* ext; };
        for (const Bad& broken : { Bad{ "http://127.0.0.1:9/cut.zip", cut, "" },
                                Bad{ "http://127.0.0.1:9/cut", cut, ".zip" },
                                Bad{ "http://127.0.0.1:9/junk.gz", std::vector<uint8_t>(text.begin(), text.end()), "" },
                                Bad{ "http://127.0.0.1:9/junk.shk", std::vector<uint8_t>(text.begin(), text.end()), "" } }) {
            fs::path stale = pom2::mediaUrlCachePath(broken.url, cache);
            stale += broken.ext;
            put(stale, broken.body);
            r = pom2::resolveMediaSource(broken.url, cache);
            CHECK(!r.ok && !r.error.empty());
            CHECK(!fs::exists(stale) && "an archive that cannot open is not kept as the URL's copy");
        }
        const fs::path local = dir / "own-broken.zip";
        put(local, cut);
        r = pom2::resolveMediaSource(local.string(), cache);
        CHECK(!r.ok && fs::exists(local) && "the user's own archive is never removed");
        fs::remove(local, ec);
    }

    // 4c. The cache key (bug hunt 2026-11-07). Two URLs with one last
    //     segment and one 32-bit FNV-1a: the old key gave them one cache
    //     copy, and a hit opens no socket, so whichever came first was
    //     served as the other for good.
    {
        auto fnv32 = [](const std::string& s) {
            uint32_t h = 2166136261u;
            for (unsigned char c : s) h = (h ^ c) * 16777619u;
            return h;
        };
        const std::string a = "http://example.test/disk.dsk?m4urx81r9b";
        const std::string b = "http://example.test/disk.dsk?lgll5sars5";
        CHECK(fnv32(a) == fnv32(b));                       // the pair does collide
        CHECK(pom2::mediaUrlCachePath(a, cache) != pom2::mediaUrlCachePath(b, cache));
        // A URL copy cached under the old key is no longer adopted — see 0b.
    }

    // 5. Predicates.
    CHECK(pom2::isHttpUrl("HTTPS://example.org/a.dsk") && !pom2::isHttpUrl("tnfs://h/a.po"));
    CHECK(pom2::isCompressedImage("a.ZIP") && pom2::isCompressedImage("b.dsk.gz"));
    CHECK(pom2::isCompressedImage("https://x/y.zip?dl=1") && !pom2::isCompressedImage("c.dsk"));
    CHECK(!pom2::needsMediaResolve("/disks/plain.woz"));

    // 6. Exchange files (ExchangeMedia.h), converted once into the cache.
    //    A DiskCopy 4.2 image built here, its blocks as a .po; the guest's
    //    writes to the converted copy survive the next resolve.
    {
        auto endsWith = [](const std::string& s, const std::string& x) {
            return s.size() >= x.size() && s.compare(s.size() - x.size(), x.size(), x) == 0;
        };
        std::vector<uint8_t> blocks(819200);
        for (std::size_t i = 0; i < blocks.size(); ++i) blocks[i] = uint8_t(i * 7 + (i >> 9));
        auto be32 = [](std::vector<uint8_t>& v, std::size_t at, uint32_t x) {
            for (int k = 0; k < 4; ++k) v[at + k] = uint8_t(x >> (24 - 8 * k));
        };
        std::vector<uint8_t> dc(84, 0);
        dc[0] = 4; dc[1] = 'T'; dc[2] = 'E'; dc[3] = 'S'; dc[4] = 'T';
        be32(dc, 64, 819200);
        uint32_t sum = 0;   // [B] File Type Note $E0/$0005: add each word, rotate right
        for (std::size_t i = 0; i < blocks.size(); i += 2) {
            sum += (uint32_t(blocks[i]) << 8) | blocks[i + 1];
            sum = (sum >> 1) | (sum << 31);
        }
        be32(dc, 72, sum);
        dc[80] = 1;   // Disk Copy format 1 denotes an 800 KiB GCR disk
        dc[82] = 0x01;
        dc.insert(dc.end(), blocks.begin(), blocks.end());
        put(dir / "Game.image", dc);
        CHECK(pom2::needsMediaResolve((dir / "Game.image").string()));
        auto got = pom2::resolveMediaSource((dir / "Game.image").string(), cache);
        CHECK(got.ok && endsWith(fs::path(got.localPath).filename().string(), "Game.po"));
        CHECK(got.ok && get(got.localPath) == blocks);
        CHECK(got.note.find("DiskCopy") != std::string::npos);
        if (got.ok) {
            auto written = get(got.localPath);
            written[1024] ^= 0xFF;
            put(got.localPath, written);
            auto reopened = pom2::resolveMediaSource((dir / "Game.image").string(), cache);
            CHECK(reopened.ok && reopened.localPath == got.localPath && get(reopened.localPath) == written);
        }
        // A DiskCopy image an Apple II formatted (format byte $24) holding an
        // HFS volume: its .2mg keeps the byte, and the 3.5" drive lays it out
        // 4:1 with $24 — the volume alone would say 2:1 (sony35::formatFor).
        {
            std::vector<uint8_t> hfsBlocks = blocks;
            hfsBlocks[1024] = 0x42; hfsBlocks[1025] = 0x44;          // "BD": an HFS MDB
            std::vector<uint8_t> hdc(84, 0);
            hdc[0] = 3; hdc[1] = 'H'; hdc[2] = 'F'; hdc[3] = 'S';
            be32(hdc, 64, 819200);
            uint32_t hsum = 0;
            for (std::size_t i = 0; i < hfsBlocks.size(); i += 2) {
                hsum += (uint32_t(hfsBlocks[i]) << 8) | hfsBlocks[i + 1];
                hsum = (hsum >> 1) | (hsum << 31);
            }
            be32(hdc, 72, hsum);
            hdc[80] = 1; hdc[81] = 0x24; hdc[82] = 0x01;
            hdc.insert(hdc.end(), hfsBlocks.begin(), hfsBlocks.end());
            put(dir / "IIgsHfs.image", hdc);
            auto conv = pom2::resolveMediaSource((dir / "IIgsHfs.image").string(), cache);
            CHECK(conv.ok && endsWith(fs::path(conv.localPath).filename().string(), "IIgsHfs.2mg"));
            pom2::Disk35Image hfsImg;
            CHECK(conv.ok && hfsImg.loadFile(conv.localPath) && hfsImg.blockCount() == 1600);
            CHECK(hfsImg.gcrFormat().interleave == 4 && hfsImg.gcrFormat().formatByte == 0x24);
            put(dir / "hfs.po", hfsBlocks);                           // the same volume, no byte
            pom2::Disk35Image bare;
            CHECK(bare.loadFile((dir / "hfs.po").string()));
            CHECK(bare.gcrFormat().interleave == 2 && bare.gcrFormat().formatByte == 0x22);
            // Converted by an older POM2 as a .po (byte $22 stands for it here,
            // the same file version): that copy holds the guest's writes and
            // keeps serving them once the conversion says .2mg.
            std::vector<uint8_t> old = hdc;
            old[81] = 0x22;
            put(dir / "Kept.image", old);
            auto first = pom2::resolveMediaSource((dir / "Kept.image").string(), cache);
            CHECK(first.ok && endsWith(first.localPath, "Kept.po"));
            const auto when = fs::last_write_time(dir / "Kept.image");
            put(dir / "Kept.image", hdc);                             // same size, same date: same key
            fs::last_write_time(dir / "Kept.image", when);
            auto kept = pom2::resolveMediaSource((dir / "Kept.image").string(), cache);
            CHECK(kept.ok && kept.localPath == first.localPath);
            // A name past the cache's leaf limit: the old leaf is the old
            // name ("<long>.po") cut as it was cut then, not the cut .2mg leaf
            // with its extension swapped.
            const std::string longStem(190, 'L');
            put(dir / (longStem + ".image"), old);
            auto longFirst = pom2::resolveMediaSource((dir / (longStem + ".image")).string(), cache);
            CHECK(longFirst.ok && endsWith(longFirst.localPath, ".po"));
            const auto longWhen = fs::last_write_time(dir / (longStem + ".image"));
            put(dir / (longStem + ".image"), hdc);
            fs::last_write_time(dir / (longStem + ".image"), longWhen);
            auto longKept = pom2::resolveMediaSource((dir / (longStem + ".image")).string(), cache);
            CHECK(longKept.ok && longKept.localPath == longFirst.localPath);
        }
        // A raw 800 KB .image is mounted as it is.
        put(dir / "raw.image", blocks);
        CHECK(!pom2::needsMediaResolve((dir / "raw.image").string()));
        // A ShrinkIt archive inside a zip: unzipped, then converted.
        std::ifstream shk("tests/fixtures/nufx/files.shk", std::ios::binary);
        std::vector<uint8_t> archive{std::istreambuf_iterator<char>(shk), {}};
        CHECK(!archive.empty());
        CHECK(pom2::isExchangeMedia("Files.SHK") && pom2::needsMediaResolve("x.sdk"));
        put(dir / "files.zip", zipStored({ { "Files.shk", archive } }));
        auto zipped = pom2::resolveMediaSource((dir / "files.zip").string(), cache);
        CHECK(zipped.ok && endsWith(fs::path(zipped.localPath).filename().string(), "Files.po"));
        CHECK(zipped.ok && get(zipped.localPath).size() == 143360);
        CHECK(zipped.note.find("ShrinkIt") != std::string::npos);

        // A zip of two sides: both land in the cache under one key, the
        // first is mounted, and the set names both, in name order.
        std::vector<uint8_t> sideB = disk;
        sideB[0] ^= 0xFF;
        put(dir / "game2.zip", zipStored({ { "Game Side B.dsk", sideB }, { "Game Side A.dsk", disk } }));
        auto two = pom2::resolveMediaSource((dir / "game2.zip").string(), cache);
        CHECK(two.ok && endsWith(fs::path(two.localPath).filename().string(), "Game Side B.dsk"));
        CHECK(two.note.find("2 disks") != std::string::npos);
        const auto set = pom2::mediaSetOf(two.localPath, cache);
        CHECK(set.size() == 2);
        if (set.size() == 2) {
            CHECK(pom2::mediaDisplayName(set[0]) == "Game Side A.dsk" && get(set[0]) == disk);
            CHECK(pom2::mediaDisplayName(set[1]) == "Game Side B.dsk" && get(set[1]) == sideB);
        }
        // A disk outside the cache is a set of one, and keeps its name.
        CHECK(pom2::mediaSetOf((dir / "raw.image").string(), cache).size() == 1);
        CHECK(pom2::mediaDisplayName((dir / "raw.image").string()) == "raw.image");
    }

    {
        const std::string key(32, 'f');
        const auto sideCache = dir / "adversarial-playlist-cache";
        fs::create_directory(sideCache);
        const auto a = sideCache / (key + "-A.dsk");
        const auto b = sideCache / (key + "-B.dsk");
        const auto list = sideCache / (key + ".m3u");
        put(a, disk);
        put(b, disk);
        put(sideCache / (key + "-notes.txt"), {'n'});
        const std::string playlist = "notes.txt\nA.dsk\nB.dsk\n";
        put(list, {playlist.begin(), playlist.end()});
        CHECK(pom2::mediaSetOf(a.string(), sideCache) == std::vector<std::string>({a.string(), b.string()}));

        const std::string onlyDisks = "A.dsk\nB.dsk\n";
        put(list, {onlyDisks.begin(), onlyDisks.end()});
        const auto aliased = (sideCache / "." / a.filename()).string();
        CHECK(pom2::mediaSetOf(aliased, sideCache) == std::vector<std::string>({aliased, b.string()}));
        const auto caseAlias = sideCache / (key + "-a.dsk");
        if (fs::exists(caseAlias))
            CHECK(pom2::mediaSetOf(caseAlias.string(), sideCache) ==
                  std::vector<std::string>({caseAlias.string(), b.string()}));

        fs::remove(list);
        std::error_code linkError;
        fs::create_symlink(sideCache / "absent.dsk", sideCache / (key + "-gone.dsk"), linkError);
        if (!linkError)
            CHECK(pom2::mediaSetOf(a.string(), sideCache) == std::vector<std::string>({a.string(), b.string()}));
    }

    // 6. A .7z (LZMA2, solid, written by bsdtar): the disks in the archive's
    //    order, the readme skipped, the second side in the set; again from
    //    the cache. A BZip2 one is refused for its method, in words.
    {
        auto endsWith = [](const std::string& s, const std::string& x) {
            return s.size() >= x.size() && s.compare(s.size() - x.size(), x.size(), x) == 0;
        };
        put(dir / "Game.7z", pom2test::kSevenZipLzma2);
        auto seven = pom2::resolveMediaSource((dir / "Game.7z").string(), cache);
        CHECK(seven.ok && !seven.fromCache);
        CHECK(seven.ok && endsWith(fs::path(seven.localPath).filename().string(), "Side A.dsk"));
        CHECK(seven.ok && get(seven.localPath) == pom2test::sevenZipFixtureDisk('A'));
        CHECK(seven.note.find("from the 7z") != std::string::npos);
        CHECK(seven.note.find("2 disks in the 7z") != std::string::npos);
        const auto sides = pom2::mediaSetOf(seven.localPath, cache);
        CHECK(sides.size() == 2);
        if (sides.size() == 2) CHECK(get(sides[1]) == pom2test::sevenZipFixtureDisk('B'));
        // The disk mounted names its archive; side B, which resolving the
        // archive again would not mount, names nothing; nor does a file.
        CHECK(pom2::mediaSourceOf(seven.localPath) == (dir / "Game.7z").string());
        if (sides.size() == 2) CHECK(pom2::mediaSourceOf(sides[1]).empty());
        CHECK(pom2::mediaSourceOf((dir / "Game.7z").string()).empty());
        auto cachedSeven = pom2::resolveMediaSource((dir / "Game.7z").string(), cache);
        CHECK(cachedSeven.ok && cachedSeven.fromCache && cachedSeven.localPath == seven.localPath);

        put(dir / "PPMd.7z", pom2test::kSevenZipPpmd);
        auto ppmd = pom2::resolveMediaSource((dir / "PPMd.7z").string(), cache);
        CHECK(ppmd.ok && get(ppmd.localPath) == pom2test::sevenZipFixtureDisk('A'));

        put(dir / "Old.7z", pom2test::kSevenZipBzip2);
        auto old = pom2::resolveMediaSource((dir / "Old.7z").string(), cache);
        CHECK(!old.ok && old.error.find("method") != std::string::npos);
        const std::string why = pom2::explainMediaSourceRefusal((dir / "Old.7z").string(), old.error);
        CHECK(why.find("Old.7z") != std::string::npos && why.find("BZip2") != std::string::npos);

        // A .7z cut after its signature.
        put(dir / "cut.7z", std::vector<uint8_t>(pom2test::kSevenZipLzma2.begin(),
                                                   pom2test::kSevenZipLzma2.begin() + 6));
        CHECK(!pom2::resolveMediaSource((dir / "cut.7z").string(), cache).ok);

        CHECK(pom2::isCompressedImage("GAME.7Z") && pom2::needsMediaResolve("x/y.7z"));
        CHECK(pom2::isCompressedImage("https://x/y.7z?dl=1"));
        const char* sniffed = pom2::mediaArchiveExtension(pom2test::kSevenZipLzma2);
        CHECK(sniffed && std::string(sniffed) == ".7z");
    }

    // 7. An .m3u inside the archive (zip and 7z), read as the libretro core
    //    reads one: relative to its folder, as spelt then whatever the case,
    //    '#' lines and "|label" dropped, a disk it does not hold skipped.
    {
        auto endsWith = [](const std::string& s, const std::string& x) {
            return s.size() >= x.size() && s.compare(s.size() - x.size(), x.size(), x) == 0;
        };
        std::vector<uint8_t> sideB = disk, sideC = disk;
        sideB[1] ^= 0xFF;
        sideC[2] ^= 0xFF;
        const std::string m3u = "\xEF\xBB\xBF#EXTM3U\r\n#EXTINF:0,Second\r\n  disks/Side B.dsk|B  \r\n\r\n"
                                "DISKS/side a.dsk\r\nmissing.dsk\r\n";
        put(dir / "listed.zip", zipStored({ { "disks/Side A.dsk", disk }, { "disks/Side B.dsk", sideB },
                                            { "disks/Side C.dsk", sideC },
                                            { "Game.m3u", std::vector<uint8_t>(m3u.begin(), m3u.end()) } }));
        for (int pass = 0; pass < 2; ++pass) {   // unpacked, then from the cache
            auto listed = pom2::resolveMediaSource((dir / "listed.zip").string(), cache);
            CHECK(listed.ok && endsWith(listed.localPath, "Side B.dsk") && get(listed.localPath) == sideB);
            CHECK(listed.fromCache == (pass == 1));
            CHECK(listed.note.find("2 disks in the zip's playlist Game.m3u") != std::string::npos);
            const auto set = pom2::mediaSetOf(listed.localPath, cache);
            CHECK(set.size() == 2);   // side C is not in the playlist
            if (set.size() == 2) {
                CHECK(pom2::mediaDisplayName(set[0]) == "Side B.dsk" && get(set[0]) == sideB);
                CHECK(pom2::mediaDisplayName(set[1]) == "Side A.dsk" && get(set[1]) == disk);
            }
        }

        // A playlist that names nothing the archive holds: the archive's
        // order, and the set in name order, as with no playlist at all.
        const std::string none = "nothing.dsk\n";
        put(dir / "unlisted.zip", zipStored({ { "b.dsk", sideB }, { "x.m3u", std::vector<uint8_t>(none.begin(), none.end()) },
                                              { "a.dsk", disk } }));
        auto unlisted = pom2::resolveMediaSource((dir / "unlisted.zip").string(), cache);
        CHECK(unlisted.ok && endsWith(unlisted.localPath, "b.dsk"));
        CHECK(unlisted.note.find("playlist") == std::string::npos);
        const auto plain = pom2::mediaSetOf(unlisted.localPath, cache);
        CHECK(plain.size() == 2 && pom2::mediaDisplayName(plain[0]) == "a.dsk");

        // The same through a .7z (bsdtar): side B first.
        put(dir / "listed.7z", pom2test::kSevenZipPlaylist);
        auto seven = pom2::resolveMediaSource((dir / "listed.7z").string(), cache);
        CHECK(seven.ok && endsWith(seven.localPath, "Side B.dsk"));
        CHECK(seven.ok && get(seven.localPath) == pom2test::sevenZipFixtureDisk('B'));
        CHECK(seven.note.find("7z's playlist Game.m3u") != std::string::npos);
        const auto sevenSet = pom2::mediaSetOf(seven.localPath, cache);
        CHECK(sevenSet.size() == 2 && pom2::mediaDisplayName(sevenSet.back()) == "Side A.dsk");
    }

    // 8. What one archive may write into the cache (bug hunt 2026-12-01).
    //    Every disk of a set is unpacked at mount, so a 3 KB zip whose
    //    thousands of entries all named one compressed block wrote 40 MB.
    //    Entries sharing their data are refused by the zip reader itself,
    //    and nothing lands in the cache. A set past 100 images or 128 MiB
    //    declared mounts its first disk, as it always did, and stops at the
    //    cap: nothing past it is written.
    {
        auto cdAt = [](const std::vector<uint8_t>& z) {
            const std::size_t e = z.size() - 22;
            return std::size_t(z[e + 16]) | std::size_t(z[e + 17]) << 8 |
                   std::size_t(z[e + 18]) << 16 | std::size_t(z[e + 19]) << 24;
        };
        // The central record of entry `index`, walked from the directory's start.
        auto record = [&](const std::vector<uint8_t>& z, int index) {
            std::size_t p = cdAt(z);
            for (int i = 0; i < index; ++i) p += 46 + (std::size_t(z[p + 28]) | std::size_t(z[p + 29]) << 8);
            return p;
        };
        auto poke32 = [](std::vector<uint8_t>& z, std::size_t at, uint32_t v) {
            for (int k = 0; k < 4; ++k) z[at + k] = uint8_t(v >> (8 * k));
        };
        auto emptyCache = [](const fs::path& c) {
            std::error_code e;
            return !fs::exists(c, e) || fs::is_empty(c, e);
        };
        const std::vector<uint8_t> small(4096, 0x11);
        // Second entry pointing at the first's local header, then into its data.
        for (const uint32_t at : { 0u, 10u }) {
            auto shared = zipStored({ { "d0.dsk", small }, { "d1.dsk", small } });
            poke32(shared, record(shared, 1) + 42, at);
            std::string err;
            std::vector<pom2::ZipEntry> entries;
            CHECK(!pom2::listZipEntries(shared, entries, err) && err.find("share") != std::string::npos);
            put(dir / "shared.zip", shared);
            const fs::path bombCache = dir / "bomb-cache";
            const auto refused = pom2::resolveMediaSource((dir / "shared.zip").string(), bombCache);
            CHECK(!refused.ok && refused.error.find("share") != std::string::npos);
            CHECK(emptyCache(bombCache));
        }
        // 100 disks are a set. 101: the first is mounted as before and the
        // set stops at 100 — the 101st is not written.
        {
            std::vector<std::pair<std::string, std::vector<uint8_t>>> many;
            for (int i = 0; i < 101; ++i) {
                char name[16];
                std::snprintf(name, sizeof name, "d%03d.dsk", i);
                many.push_back({ name, std::vector<uint8_t>(16, uint8_t(i)) });
            }
            put(dir / "many.zip", zipStored(many));
            const fs::path bombCache = dir / "many-cache";
            const auto capped = pom2::resolveMediaSource((dir / "many.zip").string(), bombCache);
            CHECK(capped.ok && get(capped.localPath) == many.front().second);
            CHECK(capped.ok && capped.note.find("1 more disk left") != std::string::npos);
            CHECK(capped.ok && pom2::mediaSetOf(capped.localPath, bombCache).size() == 100);
            if (capped.ok) {
                const std::string k = fs::path(capped.localPath).filename().string().substr(0, 32);
                CHECK(fs::exists(bombCache / (k + "-d099.dsk")));
                CHECK(!fs::exists(bombCache / (k + "-d100.dsk")));
                // Its cached copy, with the guest's saves, is what the next
                // mount serves: the cap never stands between the user and it.
                std::vector<uint8_t> saved = many.front().second;
                saved[0] ^= 0xFF;
                put(capped.localPath, saved);
                const auto reopened = pom2::resolveMediaSource((dir / "many.zip").string(), bombCache);
                CHECK(reopened.ok && reopened.fromCache && get(reopened.localPath) == saved);
            }
            many.pop_back();
            put(dir / "hundred.zip", zipStored(many));
            const auto hundred = pom2::resolveMediaSource((dir / "hundred.zip").string(), bombCache);
            CHECK(hundred.ok && pom2::mediaSetOf(hundred.localPath, bombCache).size() == 100);
            CHECK(hundred.ok && hundred.note.find("left in the") == std::string::npos);
        }
        // Disks declaring 33 MiB each after a small first one: the set stops
        // at the one that passes 128 MiB, so the readable disk after it is
        // not written either — decided on the declared sizes, before a byte
        // is unpacked.
        {
            auto big = zipStored({ { "a.po", small }, { "b.po", small }, { "c.po", small },
                                   { "d.po", small }, { "e.po", small }, { "f.po", small } });
            for (int i = 1; i < 5; ++i) poke32(big, record(big, i) + 24, 33u * 1024u * 1024u);
            put(dir / "big.zip", big);
            const fs::path bombCache = dir / "big-cache";
            const auto capped = pom2::resolveMediaSource((dir / "big.zip").string(), bombCache);
            CHECK(capped.ok && get(capped.localPath) == small);
            CHECK(capped.ok && capped.note.find("2 more disks left") != std::string::npos &&
                  capped.note.find("MiB") != std::string::npos);
            if (capped.ok) {
                const std::string k = fs::path(capped.localPath).filename().string().substr(0, 32);
                CHECK(!fs::exists(bombCache / (k + "-f.po")));
            }
        }
        // The mounted disk itself past the per-image limit: refused, and
        // nothing lands in the cache.
        {
            auto huge = zipStored({ { "a.po", small }, { "b.po", small } });
            poke32(huge, record(huge, 0) + 24, 40u * 1024u * 1024u);
            put(dir / "huge.zip", huge);
            const fs::path bombCache = dir / "huge-cache";
            const auto refused = pom2::resolveMediaSource((dir / "huge.zip").string(), bombCache);
            CHECK(!refused.ok && refused.error.find("expands to") != std::string::npos);
            CHECK(emptyCache(bombCache));
        }
    }

    // 9. Two members with one leaf (bug hunt 2026-12-01): the cache name was
    //    the member's last segment, so side2/game.dsk was served side 1, and
    //    "GAME.DSK" / "game.dsk" shared a file on a case-insensitive host.
    //    Each takes its folder into the name; a name still shared a "~N".
    {
        auto endsWith = [](const std::string& s, const std::string& x) {
            return s.size() >= x.size() && s.compare(s.size() - x.size(), x.size(), x) == 0;
        };
        std::vector<uint8_t> side2 = disk;
        side2[3] ^= 0xFF;
        put(dir / "sides.zip", zipStored({ { "side1/game.dsk", disk }, { "side2/game.dsk", side2 } }));
        auto sides = pom2::resolveMediaSource((dir / "sides.zip").string(), cache);
        CHECK(sides.ok && endsWith(sides.localPath, "side1_game.dsk") && get(sides.localPath) == disk);
        auto set = pom2::mediaSetOf(sides.localPath, cache);
        CHECK(set.size() == 2);
        if (set.size() == 2) {
            CHECK(pom2::mediaDisplayName(set[0]) == "side1_game.dsk" && get(set[0]) == disk);
            CHECK(pom2::mediaDisplayName(set[1]) == "side2_game.dsk" && get(set[1]) == side2);
        }
        // The copy an older POM2 shared between them held side 1, the disk
        // unpacked first: its guest writes follow side 1 to its own name.
        if (sides.ok) {
            const fs::path mine(sides.localPath);
            const std::string k = mine.filename().string().substr(0, 32);
            auto written = disk;
            written[7] ^= 0xFF;
            fs::remove(mine, ec);
            // An older POM2's cache: the shared file, and no layout marker.
            fs::remove(cache / (k + ".leaves"), ec);
            put(cache / (k + "-game.dsk"), written);
            auto resumed = pom2::resolveMediaSource((dir / "sides.zip").string(), cache);
            CHECK(resumed.ok && resumed.fromCache && resumed.localPath == sides.localPath);
            CHECK(resumed.ok && get(resumed.localPath) == written);
            CHECK(!fs::exists(cache / (k + "-game.dsk")));
        }

        put(dir / "cased.zip", zipStored({ { "GAME.DSK", disk }, { "game.dsk", side2 } }));
        auto cased = pom2::resolveMediaSource((dir / "cased.zip").string(), cache);
        CHECK(cased.ok && endsWith(cased.localPath, "-GAME.DSK") && get(cased.localPath) == disk);
        set = pom2::mediaSetOf(cased.localPath, cache);
        CHECK(set.size() == 2);
        if (set.size() == 2) {
            const bool firstIsSide1 = pom2::mediaDisplayName(set[0]) == "GAME.DSK";
            const std::string& other = firstIsSide1 ? set[1] : set[0];
            CHECK(pom2::mediaDisplayName(other) == "game~2.dsk" && get(other) == side2);
        }

        // A folder member listed BEFORE a root member of the same name: the
        // older POM2's shared file held the folder's disk (unpacked first),
        // while the root disk now keeps the bare name. The file goes to the
        // folder's new name and the root disk is unpacked from the archive —
        // it used to stay put and serve the root member side 2 for good.
        {
            put(dir / "rootlast.zip", zipStored({ { "side2/game.dsk", side2 }, { "game.dsk", disk } }));
            const fs::path oldCache = dir / "rootlast-cache";
            const auto probe = pom2::resolveMediaSource((dir / "rootlast.zip").string(), oldCache);
            CHECK(probe.ok && endsWith(probe.localPath, "side2_game.dsk"));
            if (probe.ok) {
                const std::string k = fs::path(probe.localPath).filename().string().substr(0, 32);
                fs::remove_all(oldCache, ec);
                fs::create_directories(oldCache, ec);
                auto saves = side2;
                saves[9] ^= 0xFF;
                put(oldCache / (k + "-game.dsk"), saves);    // what the older POM2 left
                const auto moved = pom2::resolveMediaSource((dir / "rootlast.zip").string(), oldCache);
                CHECK(moved.ok && moved.fromCache && endsWith(moved.localPath, "side2_game.dsk"));
                CHECK(moved.ok && get(moved.localPath) == saves);
                CHECK(get((oldCache / (k + "-game.dsk")).string()) == disk);
                // Once only: the root disk's own copy, saves and all, never
                // moves — not even when side 2's copy has gone missing.
                auto rootSaves = disk;
                rootSaves[11] ^= 0xFF;
                put(oldCache / (k + "-game.dsk"), rootSaves);
                fs::remove(oldCache / (k + "-side2_game.dsk"), ec);
                const auto later = pom2::resolveMediaSource((dir / "rootlast.zip").string(), oldCache);
                CHECK(later.ok && !later.fromCache && get(later.localPath) == side2);
                CHECK(get((oldCache / (k + "-game.dsk")).string()) == rootSaves);
            }
        }

        // Through a playlist, which keeps the new names and its own order.
        const std::string m3u = "side2/game.dsk\nside1/game.dsk\n";
        put(dir / "sides-listed.zip", zipStored({ { "side1/game.dsk", disk }, { "side2/game.dsk", side2 },
                                                  { "sides.m3u", std::vector<uint8_t>(m3u.begin(), m3u.end()) } }));
        auto listed = pom2::resolveMediaSource((dir / "sides-listed.zip").string(), cache);
        CHECK(listed.ok && endsWith(listed.localPath, "side2_game.dsk") && get(listed.localPath) == side2);
        set = pom2::mediaSetOf(listed.localPath, cache);
        CHECK(set.size() == 2 && get(set.back()) == disk);
    }

    // 10. Names the cache has to make itself.
    {
        auto endsWith = [](const std::string& s, const std::string& x) {
            return s.size() >= x.size() && s.compare(s.size() - x.size(), x.size(), x) == 0;
        };
        std::vector<uint8_t> other = disk;
        other[2] ^= 0xFF;
        // Two ShrinkIt disks "ULTIMA.V.1" and "ULTIMA.V.2": one stem,
        // "ULTIMA.V.po". The second shared the first's cache file and could
        // never be mounted; the first keeps the name, the second is tagged.
        put(dir / "ultima.shk", nufxDisks({ { "ULTIMA.V.1", disk }, { "ULTIMA.V.2", other } }));
        const auto shk = pom2::resolveMediaSource((dir / "ultima.shk").string(), cache);
        CHECK(shk.ok && endsWith(shk.localPath, "-ULTIMA.V.po") && get(shk.localPath) == disk);
        const auto shkSet = pom2::mediaSetOf(shk.localPath, cache);
        CHECK(shkSet.size() == 2);
        if (shkSet.size() == 2) {
            const std::string& second = shkSet[0] == shk.localPath ? shkSet[1] : shkSet[0];
            CHECK(pom2::mediaDisplayName(second) == "ULTIMA.V~2.po" && get(second) == other);
        }

        // A ShrinkIt archive of 150 disk records: the set stops at the cap
        // the zip and 7z paths have (100 disks), and the note says so. It
        // used to write every one (bug hunt 2026-12-08).
        {
            std::vector<std::pair<std::string, std::vector<uint8_t>>> many;
            const std::vector<uint8_t> tiny(512, 0x11);
            for (int i = 0; i < 150; ++i) many.push_back({ "D" + std::to_string(i), tiny });
            put(dir / "many.shk", nufxDisks(many));
            const auto res = pom2::resolveMediaSource((dir / "many.shk").string(), cache);
            CHECK(res.ok);
            CHECK(pom2::mediaSetOf(res.localPath, cache).size() == 100);
            CHECK(res.note.find("50 more disks left") != std::string::npos);
        }

        // A zip member named in CP437 (no UTF-8 flag): "\x90nigme.dsk" is
        // "Énigme.dsk" there and not UTF-8 here. Windows threw on it and
        // APFS refused it; the byte becomes '_'. A UTF-8 name is kept.
        put(dir / "cp437.zip", zipStored({ { "\x90nigme.dsk", disk }, { "\xC3\x89nigme 2.dsk", other } }));
        const auto cp437 = pom2::resolveMediaSource((dir / "cp437.zip").string(), cache);
        CHECK(cp437.ok && endsWith(cp437.localPath, "-_nigme.dsk") && get(cp437.localPath) == disk);
        const auto cpSet = pom2::mediaSetOf(cp437.localPath, cache);
        CHECK(cpSet.size() == 2 && pom2::mediaDisplayName(cpSet.back()) == "\xC3\x89nigme 2.dsk");

#ifndef _WIN32
        // A member name longer than a host takes once the key and a
        // temporary's suffix are added: cut, its extension kept. Two that
        // only differ past the cut stay two disks. (Not on Windows, where
        // the runner's deep temporary folder meets the 260-character limit
        // on the WHOLE path first.)
        const std::string stem(230, 'L');
        put(dir / "long.zip", zipStored({ { stem + "A.dsk", disk }, { stem + "B.dsk", other } }));
        const auto longName = pom2::resolveMediaSource((dir / "long.zip").string(), cache);
        CHECK(longName.ok && get(longName.localPath) == disk);
        CHECK(longName.ok && endsWith(longName.localPath, ".dsk") &&
              pom2::mediaDisplayName(longName.localPath).size() <= 160);
        const auto longSet = pom2::mediaSetOf(longName.localPath, cache);
        CHECK(longSet.size() == 2);
        if (longSet.size() == 2) {
            const std::string& second = longSet[0] == longName.localPath ? longSet[1] : longSet[0];
            CHECK(get(second) == other && pom2::mediaDisplayName(second).size() <= 170);
        }
#endif

        // Two names a host stores as one file: "Été.dsk" composed and
        // decomposed (APFS, HFS+), "été.dsk" and "ÉTÉ.DSK" (APFS, NTFS).
        // Folding ASCII alone, both kept their bare names, and there the
        // second disk was never written; the second is tagged on every host.
        {
            const std::string nfc = "\xC3\x89t\xC3\xA9.dsk", nfd = "E\xCC\x81te\xCC\x81.dsk";
            put(dir / "forms.zip", zipStored({ { nfc, disk }, { nfd, other } }));
            const auto forms = pom2::resolveMediaSource((dir / "forms.zip").string(), cache);
            CHECK(forms.ok && pom2::mediaDisplayName(forms.localPath) == nfc && get(forms.localPath) == disk);
            const auto formSet = pom2::mediaSetOf(forms.localPath, cache);
            CHECK(formSet.size() == 2);
            if (formSet.size() == 2) {
                const std::string& second = formSet[0] == forms.localPath ? formSet[1] : formSet[0];
                CHECK(pom2::mediaDisplayName(second) == "E\xCC\x81te\xCC\x81~2.dsk" && get(second) == other);
            }
            put(dir / "cases.zip", zipStored({ { "\xC3\xA9t\xC3\xA9.dsk", disk }, { "\xC3\x89T\xC3\x89.DSK", other } }));
            const auto cases = pom2::resolveMediaSource((dir / "cases.zip").string(), cache);
            CHECK(cases.ok && get(cases.localPath) == disk);
            const auto caseSet = pom2::mediaSetOf(cases.localPath, cache);
            CHECK(caseSet.size() == 2);
            if (caseSet.size() == 2) {
                const std::string& second = caseSet[0] == cases.localPath ? caseSet[1] : caseSet[0];
                CHECK(pom2::mediaDisplayName(second) == "\xC3\x89T\xC3\x89~2.DSK" && get(second) == other);
            }
        }

#ifndef _WIN32
        // The other names a cache copy takes from outside — a gzip's, a
        // ShrinkIt disk's, a URL's last segment — are cut like a member's:
        // uncut past about 200 bytes the copy could not be written and the
        // disk was refused. A copy already cached under a whole name that
        // fitted keeps it, with the guest's writes.
        {
            const std::string longGz(230, 'G');
            put(dir / "longname.gz", gzipStored(disk, (longGz + ".dsk").c_str()));
            const auto gz = pom2::resolveMediaSource((dir / "longname.gz").string(), cache);
            CHECK(gz.ok && get(gz.localPath) == disk && endsWith(gz.localPath, ".dsk") &&
                  pom2::mediaDisplayName(gz.localPath).size() <= 160);

            const std::string midGz(170, 'M');
            put(dir / "midname.gz", gzipStored(disk, (midGz + ".dsk").c_str()));
            const auto cut = pom2::resolveMediaSource((dir / "midname.gz").string(), cache);
            CHECK(cut.ok && pom2::mediaDisplayName(cut.localPath).size() <= 160);
            auto saves = disk;
            saves[5] ^= 0xFF;
            if (cut.ok) {
                const std::string k = fs::path(cut.localPath).filename().string().substr(0, 32);
                fs::remove(cut.localPath, ec);
                const fs::path whole = cache / (k + "-" + midGz + ".dsk");
                put(whole, saves);
                const auto kept = pom2::resolveMediaSource((dir / "midname.gz").string(), cache);
                CHECK(kept.ok && kept.fromCache && fs::equivalent(fs::path(kept.localPath), whole, ec) &&
                      get(kept.localPath) == saves);
            }

            put(dir / "longdisk.shk", nufxDisks({ { std::string(230, 'S'), disk } }));
            const auto shkLong = pom2::resolveMediaSource((dir / "longdisk.shk").string(), cache);
            CHECK(shkLong.ok && get(shkLong.localPath) == disk && endsWith(shkLong.localPath, ".po") &&
                  pom2::mediaDisplayName(shkLong.localPath).size() <= 160);

            const std::string longUrl = "http://127.0.0.1:9/" + std::string(230, 'U') + ".dsk";
            CHECK(pom2::mediaUrlCachePath(longUrl, cache).filename().string().size() <= 33 + 160);
            const std::string midUrl = "http://127.0.0.1:9/" + std::string(170, 'V') + ".dsk";
            const fs::path cutUrl = pom2::mediaUrlCachePath(midUrl, cache);
            CHECK(cutUrl.filename().string().size() <= 33 + 160);
            const fs::path wholeUrl = cache / (cutUrl.filename().string().substr(0, 33) + std::string(170, 'V') + ".dsk");
            fs::create_directories(cache, ec);
            put(wholeUrl, saves);
            CHECK(pom2::mediaUrlCachePath(midUrl, cache) == wholeUrl);
            const auto fromCache = pom2::resolveMediaSource(midUrl, cache);   // nothing fetched
            CHECK(fromCache.ok && fromCache.fromCache && get(fromCache.localPath) == saves);
        }
#endif
    }

    // 11. The one-time move of an older POM2's shared copy, while a drive
    //     holds that copy (restored at launch from its cache path). It was
    //     renamed under the mount: the drive went on saving into a name the
    //     cache no longer served, and every later open lost those saves.
    {
        auto endsWith = [](const std::string& s, const std::string& x) {
            return s.size() >= x.size() && s.compare(s.size() - x.size(), x.size(), x) == 0;
        };
        // Each medium claims the file it was read from, and lets go at eject
        // or when it dies; a move takes the claim along.
        {
            const fs::path p35 = dir / "claim.po";
            put(p35, std::vector<uint8_t>(819200, 0xE5));
            auto drive35 = std::make_unique<pom2::Disk35Image>();
            CHECK(drive35->loadFile(p35.string()));
            CHECK(pom2::mediaFileIsMounted(p35.string()));
            CHECK(pom2::mediaFileIsMounted((dir / ".." / dir.filename() / "claim.po").string()));
            auto moved35 = std::make_unique<pom2::Disk35Image>(std::move(*drive35));
            drive35.reset();
            CHECK(pom2::mediaFileIsMounted(p35.string()));
            moved35->eject();
            CHECK(!pom2::mediaFileIsMounted(p35.string()));
            CHECK(moved35->loadFile(p35.string()) && pom2::mediaFileIsMounted(p35.string()));
            moved35.reset();
            CHECK(!pom2::mediaFileIsMounted(p35.string()));
        }

        std::vector<uint8_t> side2 = disk;
        side2[3] ^= 0xFF;
        // The archive's first disk has a name of its own; the two sides share
        // one bare name, and the older POM2's file for it is in a drive.
        put(dir / "held.zip", zipStored({ { "intro.dsk", side2 }, { "side1/game.dsk", disk },
                                          { "side2/game.dsk", side2 } }));
        const fs::path heldCache = dir / "held-cache";
        const auto probe = pom2::resolveMediaSource((dir / "held.zip").string(), heldCache);
        CHECK(probe.ok && endsWith(probe.localPath, "-intro.dsk"));
        if (probe.ok) {
            const std::string k = fs::path(probe.localPath).filename().string().substr(0, 32);
            fs::remove_all(heldCache, ec);
            fs::create_directories(heldCache, ec);
            auto saves = disk;
            saves[7] ^= 0xFF;
            const fs::path shared = heldCache / (k + "-game.dsk");
            const fs::path marker = heldCache / (k + ".leaves");
            put(shared, saves);                                   // what the older POM2 left
            auto drive = std::make_unique<DiskImage>();          // ~242 KB: not on the stack
            CHECK(drive->loadFile(shared.string()));
            CHECK(pom2::mediaFileIsMounted(shared.string()));

            // Opened into another drive: its first disk, and nothing moved.
            const auto other = pom2::resolveMediaSource((dir / "held.zip").string(), heldCache);
            CHECK(other.ok && endsWith(other.localPath, "-intro.dsk") && get(other.localPath) == side2);
            CHECK(get(shared.string()) == saves);
            CHECK(!fs::exists(marker) && !fs::exists(heldCache / (k + "-side1_game.dsk")));
            CHECK(other.note.find("older cache names kept") != std::string::npos);

            // Opened from its side 1: the drive's file, saves and all.
            put(dir / "held-side1.zip", zipStored({ { "side1/game.dsk", disk }, { "side2/game.dsk", side2 } }));
            const auto side1 = pom2::resolveMediaSource((dir / "held-side1.zip").string(), heldCache);
            CHECK(side1.ok);
            if (side1.ok) {
                const std::string k1 = fs::path(side1.localPath).filename().string().substr(0, 32);
                fs::remove(side1.localPath, ec);
                fs::remove(heldCache / (k1 + ".leaves"), ec);
                const fs::path shared1 = heldCache / (k1 + "-game.dsk");
                put(shared1, saves);
                auto drive1 = std::make_unique<DiskImage>();
                CHECK(drive1->loadFile(shared1.string()));
                const auto kept = pom2::resolveMediaSource((dir / "held-side1.zip").string(), heldCache);
                CHECK(kept.ok && kept.fromCache && fs::equivalent(fs::path(kept.localPath), shared1, ec));
                CHECK(kept.ok && get(kept.localPath) == saves);
                CHECK(!fs::exists(heldCache / (k1 + ".leaves")));
                CHECK(!fs::exists(heldCache / (k1 + "-side1_game.dsk")));
                // Ejected: the next open makes the move, the saves go along.
                drive1->eject();
                CHECK(!pom2::mediaFileIsMounted(shared1.string()));
                const auto moved = pom2::resolveMediaSource((dir / "held-side1.zip").string(), heldCache);
                CHECK(moved.ok && endsWith(moved.localPath, "-side1_game.dsk") && get(moved.localPath) == saves);
                CHECK(!fs::exists(shared1) && fs::exists(heldCache / (k1 + ".leaves")));
            }

            // The first archive's file leaves the drive with the image.
            drive.reset();
            CHECK(!pom2::mediaFileIsMounted(shared.string()));
            const auto later = pom2::resolveMediaSource((dir / "held.zip").string(), heldCache);
            CHECK(later.ok && endsWith(later.localPath, "-intro.dsk"));
            CHECK(get((heldCache / (k + "-side1_game.dsk")).string()) == saves);
            CHECK(!fs::exists(shared) && fs::exists(marker));
        }

        // A copy an older POM2 made under the 32-bit key of before
        // 2026-11-07, in a drive: the move to the new key renamed it under
        // the mount, whose saves then failed (a sector image's source gone).
        // It is served where it stands, and moves once the drive lets go.
        {
            const fs::path legacyCache = dir / "legacy-cache";
            fs::create_directories(legacyCache, ec);
            const fs::path gz = dir / "legacy-held.dsk.gz";
            put(gz, gzipStored(disk, "legacy.dsk"));
            // The older POM2's key: FNV-1a over the archive's canonical
            // path, size and date.
            const std::string id = pom2::utf8(fs::weakly_canonical(gz)) + "|" + std::to_string(fs::file_size(gz))
                + "|" + std::to_string(static_cast<long long>(fs::last_write_time(gz).time_since_epoch().count()));
            uint32_t h = 2166136261u;
            for (unsigned char c : id) h = (h ^ c) * 16777619u;
            char hex[9];
            std::snprintf(hex, sizeof hex, "%08x", h);
            const fs::path legacy = legacyCache / (std::string(hex) + "-legacy.dsk");
            auto saves = disk;
            saves[13] ^= 0xFF;
            put(legacy, saves);
            auto held = std::make_unique<DiskImage>();
            CHECK(held->loadFile(legacy.string()));
            const auto served = pom2::resolveMediaSource(gz.string(), legacyCache);
            CHECK(served.ok && served.fromCache && fs::equivalent(fs::path(served.localPath), legacy, ec));
            CHECK(fs::exists(legacy) && get(legacy.string()) == saves);
            // A resolve told to leave older copies leaves it, drive or not.
            held.reset();
            const auto left = pom2::resolveMediaSource(gz.string(), legacyCache, nullptr,
                                                       pom2::OlderCacheCopies::Leave);
            CHECK(left.ok && fs::equivalent(fs::path(left.localPath), legacy, ec) && fs::exists(legacy));
            // Out of the drive, the next open moves it, saves and all.
            const auto moved = pom2::resolveMediaSource(gz.string(), legacyCache);
            CHECK(moved.ok && moved.fromCache && !fs::exists(legacy) && get(moved.localPath) == saves);
            CHECK(moved.ok && endsWith(moved.localPath, "-legacy.dsk") &&
                  fs::path(moved.localPath).filename().string().size() == 32 + 1 + 10);
        }

#ifndef _WIN32
        // The command line resolves before the drives remembered from the
        // last session are mounted, so it cannot see one of them holding an
        // older POM2's shared copy: told to leave older copies, it serves
        // the older names and moves nothing — and a member name too long for
        // the cache is cut meanwhile, or the archive could not open. The
        // next open in the app makes the move.
        {
            const std::string longStem(230, 'L');
            put(dir / "leave.zip", zipStored({ { longStem + ".dsk", disk }, { "a/game.dsk", disk },
                                               { "b/game.dsk", side2 } }));
            const fs::path leaveCache = dir / "leave-cache";
            const auto probeLeave = pom2::resolveMediaSource((dir / "leave.zip").string(), leaveCache);
            CHECK(probeLeave.ok);
            if (probeLeave.ok) {
                const std::string k = fs::path(probeLeave.localPath).filename().string().substr(0, 32);
                fs::remove_all(leaveCache, ec);
                fs::create_directories(leaveCache, ec);
                auto saves = disk;
                saves[17] ^= 0xFF;
                const fs::path sharedOld = leaveCache / (k + "-game.dsk");
                const fs::path marker = leaveCache / (k + ".leaves");
                put(sharedOld, saves);                            // what the older POM2 left
                const auto left = pom2::resolveMediaSource((dir / "leave.zip").string(), leaveCache, nullptr,
                                                           pom2::OlderCacheCopies::Leave);
                CHECK(left.ok && get(left.localPath) == disk && pom2::mediaDisplayName(left.localPath).size() <= 160);
                CHECK(left.ok && left.note.find("older cache names kept") != std::string::npos);
                CHECK(get(sharedOld.string()) == saves && !fs::exists(marker));
                const auto movedNow = pom2::resolveMediaSource((dir / "leave.zip").string(), leaveCache);
                CHECK(movedNow.ok && get((leaveCache / (k + "-a_game.dsk")).string()) == saves);
                CHECK(movedNow.ok && get((leaveCache / (k + "-b_game.dsk")).string()) == side2);
                CHECK(!fs::exists(sharedOld) && fs::exists(marker));
            }
        }
#endif

        // The older POM2's key of a file: FNV-1a over its canonical path,
        // size and date (before 2026-11-07).
        auto legacyHex = [](const fs::path& f) {
            const std::string id = pom2::utf8(fs::weakly_canonical(f)) + "|" + std::to_string(fs::file_size(f))
                + "|" + std::to_string(static_cast<long long>(fs::last_write_time(f).time_since_epoch().count()));
            uint32_t h = 2166136261u;
            for (unsigned char c : id) h = (h ^ c) * 16777619u;
            char hex[9];
            std::snprintf(hex, sizeof hex, "%08x", h);
            return std::string(hex);
        };

        // An older POM2's shared copy that is a ShrinkIt archive. Its disk is
        // converted under a key taken from the copy's PATH, and that disk is
        // what a drive holds: the move to the new name did not see the drive,
        // and converted the archive afresh under the new path's key — every
        // later open served the disk without the guest's saves.
        {
            std::vector<uint8_t> diskB = disk;
            diskB[21] ^= 0xFF;
            put(dir / "shk.zip", zipStored({ { "a/game.shk", nufxDisks({ { "GAME", disk } }) },
                                             { "b/game.shk", nufxDisks({ { "GAME", diskB } }) } }));
            const fs::path probeCache = dir / "shk-probe";
            const auto probeShk = pom2::resolveMediaSource((dir / "shk.zip").string(), probeCache);
            CHECK(probeShk.ok && get(probeShk.localPath) == disk);
            std::string k;
            for (const auto& f : fs::directory_iterator(probeCache, ec))
                if (endsWith(f.path().filename().string(), "-a_game.shk")) k = f.path().filename().string().substr(0, 32);
            CHECK(!k.empty());
            if (!k.empty()) {
                const fs::path shkCache = dir / "shk-cache";
                fs::create_directories(shkCache, ec);
                const fs::path sharedShk = shkCache / (k + "-game.shk");
                put(sharedShk, nufxDisks({ { "GAME", disk } }));        // what the older POM2 left
                const auto converted = pom2::resolveMediaSource(sharedShk.string(), shkCache);
                CHECK(converted.ok && get(converted.localPath) == disk);
                auto saves = disk;
                saves[23] ^= 0xFF;
                put(fs::path(converted.localPath), saves);
                auto drive = std::make_unique<DiskImage>();
                CHECK(drive->loadFile(converted.localPath));
                // In the drive: nothing moves, the open is served that disk.
                const auto heldShk = pom2::resolveMediaSource((dir / "shk.zip").string(), shkCache);
                CHECK(heldShk.ok && get(heldShk.localPath) == saves);
                CHECK(fs::exists(sharedShk) && !fs::exists(shkCache / (k + ".leaves")));
                // Out of it: the archive's copy moves, and its disk with it.
                drive.reset();
                const auto movedShk = pom2::resolveMediaSource((dir / "shk.zip").string(), shkCache);
                CHECK(movedShk.ok && get(movedShk.localPath) == saves);
                CHECK(!fs::exists(sharedShk) && fs::exists(shkCache / (k + "-a_game.shk")));
                CHECK(converted.ok && !fs::exists(converted.localPath));
                const auto reopened = pom2::resolveMediaSource((dir / "shk.zip").string(), shkCache);
                CHECK(reopened.ok && reopened.localPath == movedShk.localPath && get(reopened.localPath) == saves);
            }

            // The same under the key of before 2026-11-07: a .gz of a ShrinkIt
            // archive, its disk in a drive.
            const fs::path gzShk = dir / "legacy-game.shk.gz";
            put(gzShk, gzipStored(nufxDisks({ { "LEGACY", disk } }), "legacy.shk"));
            const fs::path legacyShkCache = dir / "legacy-shk-cache";
            fs::create_directories(legacyShkCache, ec);
            const fs::path legacyShk = legacyShkCache / (legacyHex(gzShk) + "-legacy.shk");
            put(legacyShk, nufxDisks({ { "LEGACY", disk } }));
            const auto legacyDisk = pom2::resolveMediaSource(legacyShk.string(), legacyShkCache);
            CHECK(legacyDisk.ok && get(legacyDisk.localPath) == disk);
            auto legacySaves = disk;
            legacySaves[29] ^= 0xFF;
            put(fs::path(legacyDisk.localPath), legacySaves);
            auto legacyDrive = std::make_unique<DiskImage>();
            CHECK(legacyDrive->loadFile(legacyDisk.localPath));
            const auto heldGz = pom2::resolveMediaSource(gzShk.string(), legacyShkCache);
            CHECK(heldGz.ok && get(heldGz.localPath) == legacySaves && fs::exists(legacyShk));
            legacyDrive.reset();
            const auto movedGz = pom2::resolveMediaSource(gzShk.string(), legacyShkCache);
            CHECK(movedGz.ok && get(movedGz.localPath) == legacySaves && !fs::exists(legacyShk));
        }

        // A cache written by the builds of 2026-12-01 and 12-02: one file per
        // member already, and the marker. They told names apart by ASCII case
        // alone, so "Été.dsk" and "Ete.dsk" each kept a bare name; POM2 tags
        // the second now ("Ete~4.dsk"), and with the marker present nothing
        // moved: that disk was unpacked afresh beside the file with its saves.
        {
            const std::string ete = "\xC3\x89t\xC3\xA9.dsk";
            std::vector<uint8_t> eDisk = disk, plainE = disk;
            eDisk[31] ^= 0xFF;
            plainE[37] ^= 0xFF;
            put(dir / "folded.zip", zipStored({ { "side1/game.dsk", disk }, { "side2/game.dsk", side2 },
                                                { ete, eDisk }, { "Ete.dsk", plainE } }));
            const fs::path probeCache = dir / "folded-probe";
            const auto probeFold = pom2::resolveMediaSource((dir / "folded.zip").string(), probeCache);
            CHECK(probeFold.ok && endsWith(probeFold.localPath, "-side1_game.dsk"));
            if (probeFold.ok) {
                const std::string k = fs::path(probeFold.localPath).filename().string().substr(0, 32);
                const fs::path foldCache = dir / "folded-cache";
                fs::create_directories(foldCache, ec);
                const std::string oldWords = "one cache file per disk of the archive\n";
                const fs::path marker = foldCache / (k + ".leaves");
                auto saves = plainE;
                saves[41] ^= 0xFF;
                put(foldCache / (k + "-side1_game.dsk"), disk);
                put(foldCache / (k + "-side2_game.dsk"), side2);
                put(foldCache / (k + "-" + ete), eDisk);
                put(foldCache / (k + "-Ete.dsk"), saves);
                put(marker, std::vector<uint8_t>(oldWords.begin(), oldWords.end()));
                const fs::path tagged = foldCache / (k + "-Ete~4.dsk");
                // Told to leave older copies: served as they stand.
                const auto left = pom2::resolveMediaSource((dir / "folded.zip").string(), foldCache, nullptr,
                                                           pom2::OlderCacheCopies::Leave);
                CHECK(left.ok && left.note.find("older cache names kept") != std::string::npos);
                CHECK(!fs::exists(tagged) && get((foldCache / (k + "-Ete.dsk")).string()) == saves);
                CHECK(get(marker.string()) == std::vector<uint8_t>(oldWords.begin(), oldWords.end()));
                // Then moved, once.
                const auto moved = pom2::resolveMediaSource((dir / "folded.zip").string(), foldCache);
                CHECK(moved.ok && get(tagged.string()) == saves && !fs::exists(foldCache / (k + "-Ete.dsk")));
                CHECK(get((foldCache / (k + "-" + ete)).string()) == eDisk);
                CHECK(get(marker.string()) != std::vector<uint8_t>(oldWords.begin(), oldWords.end()));
                auto stray = plainE;
                stray[43] ^= 0xFF;
                put(foldCache / (k + "-Ete.dsk"), stray);
                fs::remove(tagged, ec);
                const auto later = pom2::resolveMediaSource((dir / "folded.zip").string(), foldCache);
                CHECK(later.ok && get(tagged.string()) == plainE);
                CHECK(get((foldCache / (k + "-Ete.dsk")).string()) == stray);
                // A cache the first build of the new names wrote, with the
                // same marker words: its own copies never move, and nothing
                // waits on a file that stays.
                put(marker, std::vector<uint8_t>(oldWords.begin(), oldWords.end()));
                put(tagged, saves);
                const auto own = pom2::resolveMediaSource((dir / "folded.zip").string(), foldCache, nullptr,
                                                          pom2::OlderCacheCopies::Leave);
                CHECK(own.ok && own.note.find("older cache names kept") == std::string::npos);
                CHECK(get(tagged.string()) == saves && get((foldCache / (k + "-Ete.dsk")).string()) == stray);
            }
        }

#ifndef _WIN32
        // The first of those builds kept a member's whole name when it was
        // too long for some hosts; the next ones cut it. Its copy moves to the
        // cut name.
        {
            const std::string wide(170, 'W');
            put(dir / "wide.zip", zipStored({ { "a/game.dsk", disk }, { "b/game.dsk", side2 },
                                              { wide + ".dsk", disk } }));
            const fs::path probeCache = dir / "wide-probe";
            const auto probeWide = pom2::resolveMediaSource((dir / "wide.zip").string(), probeCache);
            CHECK(probeWide.ok && endsWith(probeWide.localPath, "-a_game.dsk"));
            if (probeWide.ok) {
                const std::string k = fs::path(probeWide.localPath).filename().string().substr(0, 32);
                const fs::path wideCache = dir / "wide-cache";
                fs::create_directories(wideCache, ec);
                const std::string oldWords = "one cache file per disk of the archive\n";
                auto saves = disk;
                saves[47] ^= 0xFF;
                put(wideCache / (k + "-a_game.dsk"), disk);
                put(wideCache / (k + "-b_game.dsk"), side2);
                put(wideCache / (k + "-" + wide + ".dsk"), saves);
                put(wideCache / (k + ".leaves"), std::vector<uint8_t>(oldWords.begin(), oldWords.end()));
                const auto moved = pom2::resolveMediaSource((dir / "wide.zip").string(), wideCache);
                CHECK(moved.ok && !fs::exists(wideCache / (k + "-" + wide + ".dsk")));
                CHECK(get((wideCache / (k + "-" + std::string(156, 'W') + ".dsk")).string()) == saves);
            }
        }
#endif

        // A copy under the key of before 2026-11-07 served where it stands:
        // the archive's other disks are written under the new key, and the
        // drive's menu offers them (the note says so).
        {
            std::vector<uint8_t> second = disk;
            second[53] ^= 0xFF;
            const fs::path pair = dir / "legacy-pair.zip";
            put(pair, zipStored({ { "disk1.dsk", disk }, { "disk2.dsk", second } }));
            const fs::path pairCache = dir / "legacy-pair-cache";
            fs::create_directories(pairCache, ec);
            const fs::path legacy = pairCache / (legacyHex(pair) + "-disk1.dsk");
            put(legacy, side2);
            const auto served = pom2::resolveMediaSource(pair.string(), pairCache, nullptr,
                                                         pom2::OlderCacheCopies::Leave);
            CHECK(served.ok && fs::equivalent(fs::path(served.localPath), legacy, ec));
            CHECK(served.ok && served.note.find("change disk from the drive's menu") != std::string::npos);
            const auto pairSet = served.ok ? pom2::mediaSetOf(served.localPath, pairCache) : std::vector<std::string>();
            CHECK(pairSet.size() == 2);
            if (pairSet.size() == 2) {
                CHECK(pairSet[0] == served.localPath);
                CHECK(get(pairSet[1]) == second && pom2::mediaDisplayName(pairSet[1]) == "disk2.dsk");
            }
        }
    }

    // 12. A .7z's solid blocks. Reading one member decodes its whole block,
    //     and the reader keeps one: a few KB of archive naming blocks of
    //     zeros (SevenZipFixtures.h's writer) made the UI thread decode
    //     gigabytes. Each block decoded counts against 256 MiB.
    {
        using pom2test::SevenZipFile;
        auto tiny = [](uint8_t tag) { return std::vector<uint8_t>(256, tag); };
        auto keyOf = [](const std::string& local) { return fs::path(local).filename().string().substr(0, 32); };
        // Two blocks of 130 MiB: the set stops after the first, and says why.
        {
            put(dir / "blocks.7z", pom2test::sevenZipBlocks({
                { "padA.txt", 0, 130, {} }, { "a.dsk", 0, 0, tiny(0xA0) },
                { "padB.txt", 1, 130, {} }, { "b.dsk", 1, 0, tiny(0xB0) } }));
            const fs::path blockCache = dir / "blocks-cache";
            const auto capped = pom2::resolveMediaSource((dir / "blocks.7z").string(), blockCache);
            CHECK(capped.ok && get(capped.localPath) == tiny(0xA0));
            CHECK(capped.ok && capped.note.find("1 more disk left") != std::string::npos
                  && capped.note.find("solid blocks") != std::string::npos);
            CHECK(capped.ok && pom2::mediaSetOf(capped.localPath, blockCache).size() == 1);
            if (capped.ok) CHECK(!fs::exists(blockCache / (keyOf(capped.localPath) + "-b.dsk")));
        }
        // A playlist alternating between two blocks of 50 MiB, six disks:
        // read in its order the blocks were decoded six times (300 MiB, past
        // the bound); read block by block, twice. Every disk lands, in the
        // playlist's order.
        {
            put(dir / "alternate.7z", pom2test::sevenZipBlocks({
                { "game.m3u", 0, 0, { 'a', '0', '.', 'd', 's', 'k', '\n', 'b', '0', '.', 'd', 's', 'k', '\n',
                                      'a', '1', '.', 'd', 's', 'k', '\n', 'b', '1', '.', 'd', 's', 'k', '\n',
                                      'a', '2', '.', 'd', 's', 'k', '\n', 'b', '2', '.', 'd', 's', 'k', '\n' } },
                { "padA.txt", 1, 50, {} }, { "a0.dsk", 1, 0, tiny(0xA0) }, { "a1.dsk", 1, 0, tiny(0xA1) },
                { "a2.dsk", 1, 0, tiny(0xA2) },
                { "padB.txt", 2, 50, {} }, { "b0.dsk", 2, 0, tiny(0xB0) }, { "b1.dsk", 2, 0, tiny(0xB1) },
                { "b2.dsk", 2, 0, tiny(0xB2) } }));
            const fs::path blockCache = dir / "alternate-cache";
            const auto all = pom2::resolveMediaSource((dir / "alternate.7z").string(), blockCache);
            CHECK(all.ok && get(all.localPath) == tiny(0xA0));
            CHECK(all.ok && all.note.find("6 disks in the 7z's playlist") != std::string::npos);
            CHECK(all.ok && all.note.find("left in the") == std::string::npos);
            const auto set = all.ok ? pom2::mediaSetOf(all.localPath, blockCache) : std::vector<std::string>();
            const char* order[] = { "a0.dsk", "b0.dsk", "a1.dsk", "b1.dsk", "a2.dsk", "b2.dsk" };
            const uint8_t tags[] = { 0xA0, 0xB0, 0xA1, 0xB1, 0xA2, 0xB2 };
            CHECK(set.size() == 6);
            for (std::size_t i = 0; i < 6 && i < set.size(); ++i) {
                CHECK(pom2::mediaDisplayName(set[i]) == order[i]);
                CHECK(get(set[i]) == tiny(tags[i]));
            }
        }
        // The playlist in a block of 130 MiB, the disks in another: reading
        // the playlist decoded its block, which the set did not count, so
        // the archive decoded 260 MiB. Now the mounted disk is refused, and
        // nothing of it lands in the cache.
        {
            put(dir / "listed-big.7z", pom2test::sevenZipBlocks({
                { "padM.txt", 0, 130, {} }, { "game.m3u", 0, 0, { 'd', '1', '.', 'd', 's', 'k', '\n' } },
                { "padD.txt", 1, 130, {} }, { "d0.dsk", 1, 0, tiny(0xD0) }, { "d1.dsk", 1, 0, tiny(0xD1) } }));
            const fs::path blockCache = dir / "listed-big-cache";
            const auto refused = pom2::resolveMediaSource((dir / "listed-big.7z").string(), blockCache);
            CHECK(!refused.ok && refused.error.find("more than") != std::string::npos);
            bool landed = false;
            for (const auto& f : fs::directory_iterator(blockCache, ec))
                landed = landed || f.path().extension() == ".dsk";
            CHECK(!landed);
        }
    }

    // 13. A .7z's blocks and the copies already in the cache.
    {
        using pom2test::SevenZipFile;
        auto tiny = [](uint8_t tag) { return std::vector<uint8_t>(256, tag); };
        auto keyOf = [](const std::string& local) { return fs::path(local).filename().string().substr(0, 32); };
        auto text = [](const std::string& s) { return std::vector<uint8_t>(s.begin(), s.end()); };
        // A disk whose copy is cached is not read, so it decodes nothing: a
        // set cached whole before the bound on solid blocks — two disks each
        // beside 130 MiB of zeros — kept both. Counted, the next open cut
        // its playlist to the first disk, and the second, saves and all,
        // left the drive's menu.
        {
            put(dir / "cached-set.7z", pom2test::sevenZipBlocks({
                { "game.m3u", 0, 0, text("d0.dsk\nd1.dsk\n") },
                { "padA.txt", 1, 130, {} }, { "d0.dsk", 1, 0, tiny(0xD0) },
                { "padB.txt", 2, 130, {} }, { "d1.dsk", 2, 0, tiny(0xD1) } }));
            const fs::path setCache = dir / "cached-set-cache";
            const auto capped = pom2::resolveMediaSource((dir / "cached-set.7z").string(), setCache);
            CHECK(capped.ok && get(capped.localPath) == tiny(0xD0));
            CHECK(capped.ok && capped.note.find("1 more disk left") != std::string::npos);
            if (capped.ok) {
                auto saves = tiny(0xD1);
                saves[5] ^= 0xFF;
                const fs::path second = setCache / (keyOf(capped.localPath) + "-d1.dsk");
                put(second, saves);                                // what an unbounded open left
                const auto reopened = pom2::resolveMediaSource((dir / "cached-set.7z").string(), setCache);
                CHECK(reopened.ok && reopened.fromCache && get(reopened.localPath) == tiny(0xD0));
                CHECK(reopened.ok && reopened.note.find("left in the") == std::string::npos);
                CHECK(reopened.ok && reopened.note.find("2 disks in the 7z's playlist") != std::string::npos);
                const auto set = reopened.ok ? pom2::mediaSetOf(reopened.localPath, setCache)
                                             : std::vector<std::string>();
                CHECK(set.size() == 2 && fs::equivalent(fs::path(set[1]), second, ec) && get(set[1]) == saves);
            }
        }
        // Older cache names kept (a resolve told to leave older copies, as
        // the command line's): s1/save.dsk and s2/save.dsk share the bare
        // name, whose copy is missing, and the older POM2 filled it with s1,
        // the first in the playlist. Read block by block, s2 (in an earlier
        // block) filled it, and the next open moved s2's disk to s1's name
        // for good. It is left for that open to unpack.
        {
            put(dir / "shared.7z", pom2test::sevenZipBlocks({
                { "game.m3u", 0, 0, text("boot.dsk\ns1/save.dsk\ns2/save.dsk\nx/game.dsk\ny/game.dsk\n") },
                { "boot.dsk", 0, 0, tiny(0xB0) }, { "x/game.dsk", 0, 0, tiny(0x60) },
                { "y/game.dsk", 0, 0, tiny(0x61) },
                { "s2/save.dsk", 1, 0, tiny(0x52) },
                { "s1/save.dsk", 2, 0, tiny(0x51) } }));
            const fs::path sharedCache = dir / "shared-cache";
            const auto probe = pom2::resolveMediaSource((dir / "shared.7z").string(), sharedCache);
            CHECK(probe.ok && get(probe.localPath) == tiny(0xB0));
            if (probe.ok) {
                const std::string k = keyOf(probe.localPath);
                fs::remove_all(sharedCache, ec);
                fs::create_directories(sharedCache, ec);
                auto saves = tiny(0x60);
                saves[9] ^= 0xFF;
                const fs::path game = sharedCache / (k + "-game.dsk");
                const fs::path save = sharedCache / (k + "-save.dsk");
                put(game, saves);                                  // x's, as the older POM2 left it
                const auto left = pom2::resolveMediaSource((dir / "shared.7z").string(), sharedCache, nullptr,
                                                           pom2::OlderCacheCopies::Leave);
                CHECK(left.ok && get(left.localPath) == tiny(0xB0));
                CHECK(left.ok && left.note.find("older cache names kept") != std::string::npos);
                CHECK(get(game.string()) == saves);
                CHECK(fs::exists(save) && get(save.string()) == tiny(0x51));
                // The next open in the app moves the older names: every disk
                // under its own, x's saves along.
                const auto moved = pom2::resolveMediaSource((dir / "shared.7z").string(), sharedCache);
                CHECK(moved.ok && moved.note.find("older cache names kept") == std::string::npos);
                CHECK(get((sharedCache / (k + "-s1_save.dsk")).string()) == tiny(0x51));
                CHECK(get((sharedCache / (k + "-s2_save.dsk")).string()) == tiny(0x52));
                CHECK(get((sharedCache / (k + "-x_game.dsk")).string()) == saves);
                CHECK(get((sharedCache / (k + "-y_game.dsk")).string()) == tiny(0x61));
                CHECK(!fs::exists(game) && !fs::exists(save));
            }
        }
    }

    // 14. Redirects (bug hunt 2026-12-22). curl's -L followed a redirect to any
    //     host: a server could send POM2 to its own AI control server on
    //     127.0.0.1. The hops are followed by hand now, never to a local host
    //     the user did not name; and an archive by URL weighs what it may weigh
    //     as a local file.
    {
        CHECK(pom2::mediaDownloadCeiling("http://x/a.dsk") == 34u * 1024u * 1024u);
        CHECK(pom2::mediaDownloadCeiling("http://x/a.zip?dl=1") == 4u * 34u * 1024u * 1024u);
        CHECK(pom2::mediaDownloadCeiling("https://x/a.7z") == pom2::mediaDownloadCeiling("http://x/b.gz"));
        for (const char* local : { "127.0.0.1", "127.8.9.10", "localhost", "Disk.LOCALHOST.", "0.0.0.0",
                                   "169.254.1.1", "::1", "::", "fe80::1", "FEBF::2", "::ffff:127.0.0.1" })
            CHECK(pom2::mediaHostIsLocal(local));
        for (const char* away : { "93.184.216.34", "example.com", "10.0.2.2", "2001:db8::1",
                                  "fec0::1", "::ffff:8.8.8.8", "localhost.example.com" })
            CHECK(!pom2::mediaHostIsLocal(away));
        const std::string base = "http://h.test:81/dir/a.dsk?x=1";
        CHECK(pom2::mediaRedirectTarget(base, "https://o.test/b.dsk") == "https://o.test/b.dsk");
        CHECK(pom2::mediaRedirectTarget(base, "//o.test/b.dsk") == "http://o.test/b.dsk");
        CHECK(pom2::mediaRedirectTarget(base, "/b.dsk") == "http://h.test:81/b.dsk");
        CHECK(pom2::mediaRedirectTarget(base, "b.dsk") == "http://h.test:81/dir/b.dsk");
        CHECK(pom2::mediaRedirectTarget(base, "?y=2") == "http://h.test:81/dir/a.dsk?y=2");
        CHECK(pom2::mediaRedirectTarget("http://h.test", "b.dsk") == "http://h.test/b.dsk");
        CHECK(pom2::mediaRedirectTarget(base, "/go?to=http://127.0.0.1/") == "http://h.test:81/go?to=http://127.0.0.1/");
#if POM2_HAS_SOCKETS && POM2_HAS_CHILD_PROCESS
        if (pom2::ChildProcess::findOnPath("curl").empty()) {
            std::printf("media_source: no curl, the redirect stub is skipped\n");
        } else {
            HttpStub inside;                                   // what must not be reached
            inside.answer = [&](const std::string&) { return std::string("HTTP/1.0 200 OK\r\n\r\nsecret"); };
            HttpStub server;
            // Hosts no check knew, that curl decodes to this computer's (2026-12-23).
            const std::vector<std::string> oddHosts = {
                "127.0.0.%31", "%6cocalhost", "[::1%25lo0]", "127.0.0.\xEF\xBC\x91", "a b.test" };
            const fs::path redirCache = dir / "redirect-cache";
            CHECK(inside.start());
            const std::string insideUrl = "http://127.0.0.1:" + std::to_string(inside.port) + "/slot-log";
            server.answer = [&](const std::string& path) -> std::string {
                if (path == "/to-loopback.dsk") return httpRedirect(insideUrl);
                if (path == "/to-localhost.dsk")
                    return httpRedirect("http://localhost:" + std::to_string(inside.port) + "/x.dsk");
                if (path == "/same.dsk") return httpRedirect("/disk.dsk");
                if (path == "/loop.dsk") return httpRedirect("/loop.dsk");
                if (path.rfind("/odd", 0) == 0)
                    return httpRedirect("http://" + oddHosts[std::size_t(path[4] - '0')] + ":" +
                                        std::to_string(inside.port) + "/x.dsk");
                if (path == "/disk.dsk")
                    return "HTTP/1.0 200 OK\r\nContent-Length: " + std::to_string(disk.size()) + "\r\n\r\n" +
                           std::string(disk.begin(), disk.end());
                return "HTTP/1.0 404 Not Found\r\n\r\n";
            };
            CHECK(server.start());
            const std::string at = "http://127.0.0.1:" + std::to_string(server.port);
            for (const char* evil : { "/to-loopback.dsk", "/to-localhost.dsk" }) {
                const auto refused = pom2::resolveMediaSource(at + evil, redirCache);
                CHECK(!refused.ok && refused.error.find("refused a redirect") != std::string::npos);
                if (refused.ok || refused.error.find("refused a redirect") == std::string::npos)
                    std::fprintf(stderr, "  %s: %s\n", evil, refused.error.c_str());
            }
            CHECK(inside.connections.load() == 0);
            // A redirect inside the origin the user named is followed.
            const auto same = pom2::resolveMediaSource(at + "/same.dsk", redirCache);
            CHECK(same.ok && get(same.localPath) == disk);
            if (!same.ok) std::fprintf(stderr, "  same origin: %s\n", same.error.c_str());
            const auto loop = pom2::resolveMediaSource(at + "/loop.dsk", redirCache);
            CHECK(!loop.ok && loop.error.find("too many redirects") != std::string::npos);
            bool leftover = false;
            for (const auto& e : fs::directory_iterator(redirCache, ec)) {
                const std::string n = e.path().filename().string();
                if (n.find("loopback") != std::string::npos || n.find("localhost") != std::string::npos ||
                    n.find("loop.dsk") != std::string::npos || n.find("pom2tmp") != std::string::npos)
                    leftover = true;
            }
            CHECK(!leftover);

            // The first hop too (2026-12-22): a NAME that resolves to this
            // machine — "127.1" is one to getaddrinfo, not to inet_pton — is
            // refused before curl runs; the old code let curl reach `inside`.
            const auto rebound = pom2::resolveMediaSource(
                "http://127.1:" + std::to_string(inside.port) + "/x.dsk", redirCache);
            CHECK(!rebound.ok && rebound.error.find("refused to download") != std::string::npos);
            if (rebound.ok || rebound.error.find("refused to download") == std::string::npos)
                std::fprintf(stderr, "  127.1: %s\n", rebound.error.c_str());
            CHECK(inside.connections.load() == 0);

            // An extensionless link serving a zip larger than a disk: the
            // body's magic gives it the archive's ceiling. It got the disk's
            // 34 MiB from the URL and was refused as too large.
            std::vector<uint8_t> pad(35u * 1024u * 1024u, 0);
            const std::vector<uint8_t> bigZip = zipStored({ { "game.dsk", disk }, { "pad.bin", pad } });
            pad.clear();
            pad.shrink_to_fit();
            HttpStub files;
            files.answer = [&](const std::string&) {
                return "HTTP/1.0 200 OK\r\nContent-Length: " + std::to_string(bigZip.size()) +
                       "\r\n\r\n" + std::string(bigZip.begin(), bigZip.end());
            };
            CHECK(files.start());
            const auto zipped = pom2::resolveMediaSource(
                "http://127.0.0.1:" + std::to_string(files.port) + "/download?id=12", redirCache);
            CHECK(zipped.ok && get(zipped.localPath) == disk);
            if (!zipped.ok) std::fprintf(stderr, "  extensionless zip: %s\n", zipped.error.c_str());

            // Behind a proxy (2026-12-23): it is asked only when it is the one
            // way there. A name that resolves on no server of this network
            // goes to it, first hop or redirect; a host that answers directly
            // never does (`own`, below); an address that cannot be reached falls back on it;
            // and what leads to this machine is still refused.
            HttpStub proxy;
            std::string asked;
            proxy.answer = [&](const std::string& target) {
                asked = target;
                if (target.find("/hop.dsk") != std::string::npos)
                    return httpRedirect("http://pom2-other.invalid/disk.dsk");
                if (target.find("/inward.dsk") != std::string::npos)
                    return httpRedirect("http://127.0.0.1:" + std::to_string(inside.port) + "/x.dsk");
                if (target.find("/inname.dsk") != std::string::npos)
                    return httpRedirect("http://127.1:" + std::to_string(inside.port) + "/x.dsk");
                return "HTTP/1.0 200 OK\r\nContent-Length: " + std::to_string(disk.size()) + "\r\n\r\n" +
                       std::string(disk.begin(), disk.end());
            };
            CHECK(proxy.start());
            const std::string proxyUrl = "http://127.0.0.1:" + std::to_string(proxy.port);
            setVar("NO_PROXY", "");
            // The odd spellings, first hop and redirect: with no proxy, with
            // one (it was asked for 127.0.0.1), and with a no_proxy that curl
            // matched against the host it had decoded, going there directly.
            for (const char* exceptions : { "none", "", "localhost,127.0.0.1,::1" }) {
                const bool named = std::string(exceptions) != "none";
                setVar("http_proxy", named ? proxyUrl : "");
                setVar("no_proxy", named ? exceptions : "");
                for (std::size_t i = 0; i < oddHosts.size(); ++i) {
                    const auto first = pom2::resolveMediaSource(
                        "http://" + oddHosts[i] + ":" + std::to_string(inside.port) + "/x.dsk", redirCache);
                    const auto hop = pom2::resolveMediaSource(at + "/odd" + std::to_string(i) + ".dsk", redirCache);
                    CHECK(!first.ok && first.error.find("refused to download") != std::string::npos);
                    CHECK(!hop.ok && hop.error.find("refused a redirect") != std::string::npos);
                    const char* say = oddHosts[i][0] == '[' ? "zone" : "xn--";
                    CHECK(first.error.find(say) != std::string::npos && hop.error.find(say) != std::string::npos);
                }
            }
            CHECK(inside.connections.load() == 0 && proxy.connections.load() == 0);
            setVar("no_proxy", "");
            setVar("http_proxy", proxyUrl);
            // A number no resolver here may know is not a name for the proxy.
            const auto number = pom2::resolveMediaSource("http://pom2.0x7f/x.dsk", redirCache);
            CHECK(!number.ok && proxy.connections.load() == 0);
            // The rule itself: a server that answers directly is not asked for
            // through the proxy, whatever no_proxy says; and its 503 is retried.
            {
                HttpStub own;
                int asks = 0;
                own.answer = [&](const std::string&) {
                    if (++asks == 1) return std::string("HTTP/1.0 503 Busy\r\nContent-Length: 0\r\n\r\n");
                    return "HTTP/1.0 200 OK\r\nContent-Length: " + std::to_string(disk.size()) + "\r\n\r\n" +
                           std::string(disk.begin(), disk.end());
                };
                CHECK(own.start());
                // The user's .curlrc leads 192.0.2.1 to `own`: a remote host
                // to the resolve, and nobody has to listen on the network.
                const fs::path home = dir / "curl-direct";
                fs::create_directories(home, ec);
                std::ofstream(home / ".curlrc")
                    << "connect-to = \"192.0.2.1::127.0.0.1:" << own.port << "\"\nnoproxy = \"none.test\"\n";
                setVar("CURL_HOME", pom2::utf8(home));
                const auto busy = pom2::resolveMediaSource("http://192.0.2.1/busy.dsk", redirCache);
                CHECK(busy.ok && get(busy.localPath) == disk && own.connections.load() == 2);
                if (!busy.ok) std::fprintf(stderr, "  direct first: %s\n", busy.error.c_str());
                setVar("no_proxy", "foo,*");               // to curl, "*" counts alone only
                CHECK(pom2::resolveMediaSource("http://192.0.2.1/star.dsk", redirCache).ok);
                // Excepted for POM2, not for this curl (as a CIDR block is
                // not before 7.86): POM2's reading decides.
                setVar("no_proxy", "192.0.2.0/24");
                CHECK(pom2::resolveMediaSource("http://192.0.2.1/block.dsk", redirCache).ok);
                setVar("no_proxy", "");
                setVar("CURL_HOME", "");
                CHECK(own.connections.load() == 4 && proxy.connections.load() == 0);
            }
            // The rest needs a network that lets `.invalid` fail and nobody
            // answer at 192.0.2.1. A resolver that invents addresses, or a
            // gateway that answers for everyone, breaks that: asked first, and
            // only what rests on it is left out.
            addrinfo* found = nullptr;
            const bool invalidFails = !pom2::resolveBounded("pom2-test.invalid", "80", 5000, &found, SOCK_STREAM,
                                                            IPPROTO_TCP, AF_UNSPEC);
            if (found) ::freeaddrinfo(found);
            found = nullptr;
            bool farAnswers = false;
            if (pom2::resolveBounded("192.0.2.1", "80", 5000, &found) && found) {
                pom2::socket_t s = pom2::kInvalidSocket;
                farAnswers = pom2::connectBounded(found, 3000, s);
                if (farAnswers) pom2::closeHostSocketValue(s);
                ::freeaddrinfo(found);
            }
            if (!invalidFails)
                std::printf("media_source: this network resolves .invalid, the proxied names are skipped\n");
            if (farAnswers)
                std::printf("media_source: this network answers for 192.0.2.1, the unreachable host is skipped\n");
            if (invalidFails) {
                const auto viaProxy = pom2::resolveMediaSource("http://pom2-test.invalid/disk.dsk", redirCache);
                CHECK(viaProxy.ok && get(viaProxy.localPath) == disk && asked == "http://pom2-test.invalid/disk.dsk");
                if (!viaProxy.ok) std::fprintf(stderr, "  proxy: %s\n", viaProxy.error.c_str());
                const auto hopProxy = pom2::resolveMediaSource("http://pom2-test.invalid/hop.dsk", redirCache);
                CHECK(hopProxy.ok && get(hopProxy.localPath) == disk && asked == "http://pom2-other.invalid/disk.dsk");
                if (!hopProxy.ok) std::fprintf(stderr, "  proxy hop: %s\n", hopProxy.error.c_str());
                for (const char* evil : { "inward.dsk", "inname.dsk" }) {
                    const auto in = pom2::resolveMediaSource(std::string("http://pom2-test.invalid/") + evil, redirCache);
                    CHECK(!in.ok && in.error.find("refused a redirect") != std::string::npos);
                }
            }
            if (!farAnswers) {
                // [B] RFC 5737: 192.0.2.0/24 is for documentation, nobody is there.
                const auto unreachable = pom2::resolveMediaSource("http://192.0.2.1/far.dsk", redirCache);
                CHECK(unreachable.ok && get(unreachable.localPath) == disk && asked == "http://192.0.2.1/far.dsk");
                if (!unreachable.ok) std::fprintf(stderr, "  unreachable: %s\n", unreachable.error.c_str());
            }
            const int before = proxy.connections.load();
            const auto localName = pom2::resolveMediaSource(
                "http://127.1:" + std::to_string(inside.port) + "/y.dsk", redirCache);
            CHECK(!localName.ok && localName.error.find("refused to download") != std::string::npos);
            const auto nearby = pom2::resolveMediaSource(
                "http://127.0.0.1:" + std::to_string(files.port) + "/near?id=1", redirCache);
            CHECK(nearby.ok && proxy.connections.load() == before);
            if (invalidFails) {
                setVar("no_proxy", "invalid");
                const auto direct = pom2::resolveMediaSource("http://pom2-test.invalid/direct.dsk", redirCache);
                CHECK(!direct.ok && direct.error.find("does not resolve") != std::string::npos);
            }
            CHECK(proxy.connections.load() == before && inside.connections.load() == 0);
            setVar("no_proxy", "");
            setVar("http_proxy", "");

            // A `location` line in the user's .curlrc made curl follow the
            // redirect itself, past the host check (2026-12-23).
            const fs::path curlHome = dir / "curlhome";
            fs::create_directories(curlHome, ec);
            { std::ofstream(curlHome / ".curlrc") << "location\n"; }
            setVar("CURL_HOME", pom2::utf8(curlHome));
            const auto rc = pom2::resolveMediaSource(at + "/to-loopback.dsk", redirCache);
            CHECK(!rc.ok && rc.error.find("refused a redirect") != std::string::npos);
            CHECK(inside.connections.load() == 0);
            setVar("CURL_HOME", "");

#ifndef _WIN32
            // The second hop's curl does not start (no process left to this
            // user; root has no such limit): the first hop's body goes too.
            rlimit processes{};
            if (::geteuid() != 0 && ::getrlimit(RLIMIT_NPROC, &processes) == 0) {
                HttpStub last;
                last.answer = [&](const std::string&) {
                    rlimit none = processes;
                    none.rlim_cur = 1;
                    ::setrlimit(RLIMIT_NPROC, &none);
                    return std::string("HTTP/1.0 302 Found\r\nLocation: /b.dsk\r\nContent-Length: 5\r\n\r\nmoved");
                };
                CHECK(last.start());
                const fs::path stopCache = dir / "stop-cache";
                const auto stopped = pom2::resolveMediaSource(
                    "http://127.0.0.1:" + std::to_string(last.port) + "/a.dsk", stopCache);
                ::setrlimit(RLIMIT_NPROC, &processes);
                CHECK(!stopped.ok && !stopped.error.empty() && last.connections.load() == 1);
                CHECK(fs::is_directory(stopCache, ec) && fs::is_empty(stopCache, ec));
            }
#endif
        }
#endif
        {
            std::map<std::string, std::string> vars;
            const auto env = [&](const char* n) { const auto it = vars.find(n); return it == vars.end() ? std::string() : it->second; };
            CHECK(pom2::mediaProxyFor("http", "a.test", env).empty());
            vars = { { "HTTP_PROXY", "p1" } };                      // curl ignores this one
            CHECK(pom2::mediaProxyFor("http", "a.test", env).empty());
            vars = { { "HTTPS_PROXY", "p2" }, { "ALL_PROXY", "p3" } };
            CHECK(pom2::mediaProxyFor("https", "a.test", env) == "p2");
            CHECK(pom2::mediaProxyFor("http", "a.test", env) == "p3");
            vars["no_proxy"] = "b.test, .a.test";
            CHECK(pom2::mediaProxyFor("http", "x.A.test.", env).empty());
            CHECK(pom2::mediaProxyFor("http", "a.test", env).empty());
            CHECK(pom2::mediaProxyFor("http", "aa.test", env) == "p3");
            vars["no_proxy"] = "*";
            CHECK(pom2::mediaProxyFor("https", "z.test", env).empty());
            // "*" counts alone; an address matches an address or a block.
            const auto asks = [&](const char* exceptions, const char* host) {
                vars["no_proxy"] = exceptions;
                return !pom2::mediaProxyFor("http", host, env).empty();
            };
            CHECK(asks("foo,*", "z.test"));
            CHECK(!asks("192.0.2.0/24", "192.0.2.1") && !asks("foo 192.0.2.1", "192.0.2.1"));
            CHECK(asks("198.51.100.0/24", "192.0.2.1") && asks("192.0.2.0/25", "192.0.2.200"));
            CHECK(asks("2.1", "192.0.2.1") && asks("192.0.2.0/33,192.0.2.0/,192.0.2.0/x", "192.0.2.1"));
            CHECK(!asks("2001:db8::/32", "2001:db8::1") && asks("2001:db8::/32", "2001:db9::1"));
            CHECK(asks("192.0.2.0/24", "192.0.2.1.test"));
        }
        // The host check, given what a name resolved to (both families).
        std::string pin, why;
        CHECK(pom2::mediaResolvedHostAllowed("h.test", "80", { "93.184.216.34", "2001:db8::1", "93.184.216.34" },
                                             pin, why) &&
              pin == "h.test:80:93.184.216.34,[2001:db8::1]");
        // An IPv6-only host: refused as "does not resolve (IPv4)" until 2026-12-22.
        CHECK(pom2::mediaResolvedHostAllowed("v6.test", "443", { "2001:db8::2" }, pin, why) &&
              pin == "v6.test:443:[2001:db8::2]");
        CHECK(!pom2::mediaResolvedHostAllowed("h.test", "80", { "93.184.216.34", "::1" }, pin, why) &&
              pin.empty() && why.find("local") != std::string::npos);
        CHECK(!pom2::mediaResolvedHostAllowed("h.test", "80", { "::ffff:127.0.0.1" }, pin, why));
        CHECK(!pom2::mediaResolvedHostAllowed("h.test", "80", {}, pin, why));
        // A router's multicast DNS adds this machine's fe80:: address to a
        // name's others: left out of the pin, not a refusal (2026-12-23). Any
        // other local range still refuses, and so does fe80:: alone.
        CHECK(pom2::mediaResolvedHostAllowed("h.test", "80", { "fe80::1", "93.184.216.34", "FEBF::2" }, pin, why) &&
              pin == "h.test:80:93.184.216.34");
        CHECK(!pom2::mediaResolvedHostAllowed("h.test", "80", { "fe80::1", "169.254.1.1", "93.184.216.34" }, pin, why) &&
              pin.empty());
        CHECK(!pom2::mediaResolvedHostAllowed("h.test", "80", { "fe80::1" }, pin, why) && pin.empty() &&
              why.find("local") != std::string::npos);
        const std::vector<uint8_t> zipHead = { 'P', 'K', 3, 4 }, diskHead = { 0, 1, 2, 3 };
        CHECK(pom2::mediaDownloadCeiling("http://x/download?id=12", zipHead) == 4u * 34u * 1024u * 1024u);
        CHECK(pom2::mediaDownloadCeiling("http://x/download?id=12", diskHead) == 34u * 1024u * 1024u);
        CHECK(pom2::mediaDownloadCeiling("http://x/a.zip", diskHead) == 4u * 34u * 1024u * 1024u);
    }

    {   // The system refuses the worker its thread: this request's error, not
        // an exception for the frame that called (2026-12-23).
        pom2::MediaRequest request;
        std::string source;
        pom2::MediaSourceResult result;
        pom2::refuseThreadsForTest() = true;
        CHECK(request.start("http://x/a.dsk", dir / "refused"));
        pom2::refuseThreadsForTest() = false;
        CHECK(request.take(source, result) && !result.ok && !result.error.empty());
        CHECK(!request.busy());
    }

    fs::remove_all(dir, ec);
    if (g_fail) {
        std::fprintf(stderr, "media_source: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("media_source: PASS\n");
    return 0;
}
