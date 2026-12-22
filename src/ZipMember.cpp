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

#include "ZipMember.h"

#include <algorithm>
#include <climits>

// Only the zlib half of stb_image is used (raw deflate). STB_IMAGE_STATIC
// keeps every entry point internal to this file — Pom2HgrPaintHost owns
// the shared image decoder — and the unused ones are silenced
// here rather than by editing the third-party header.
// UTF-8 file names on Windows too (Utf8Path.h): stb converts them to UTF-16.
#define STBI_WINDOWS_UTF8
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#if defined(__GNUC__) || defined(__clang__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "stb_image.h"
#if defined(__GNUC__) || defined(__clang__)
#  pragma GCC diagnostic pop
#endif

namespace pom2 {

namespace {

std::uint32_t zle16(const std::vector<std::uint8_t>& zip, std::size_t o)
{
    return static_cast<std::uint32_t>(zip[o]) |
           (static_cast<std::uint32_t>(zip[o + 1]) << 8);
}

std::uint32_t zle32(const std::vector<std::uint8_t>& zip, std::size_t o)
{
    return zle16(zip, o) | (zle16(zip, o + 2) << 16);
}

// [B] PKWARE APPNOTE §4.3.16: the 22-byte fixed EOCD ends with the
// two-byte comment length. Scan backwards from the tail, because the
// comment after it has a variable length. A signature inside that binary
// comment is not a record unless its declared length reaches EOF.
bool findEndOfCentralDir(const std::vector<std::uint8_t>& zip,
                         std::size_t& eocd, std::string& err)
{
    const std::size_t n = zip.size();
    if (n < 22) { err = "archive is too small to be a zip"; return false; }
    const std::size_t maxBack = std::min<std::size_t>(n, 22u + 65535u);
    for (std::size_t back = 22; back <= maxBack; ++back) {
        const std::size_t o = n - back;
        if (zle32(zip, o) == 0x06054B50u && zle16(zip, o + 20) == back - 22) {
            eocd = o;
            return true;
        }
    }
    err = "no zip central directory (not an archive?)";
    return false;
}

std::uint32_t crc32Of(const std::uint8_t* bytes, std::size_t length)
{
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < length; ++i) {
        crc ^= bytes[i];
        for (int k = 0; k < 8; ++k)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

}  // namespace

namespace {

// `len` bytes at `pos` lie inside a buffer of `n`. By subtraction: the
// offsets come from the file as uint32, and on wasm32 (a 32-bit size_t)
// `cd + 46 > n` wrapped for cd = 0xFFFFFFF0, passed, and the next read
// indexed before the buffer (bug hunt 2026-11-17, ASan in the browser).
bool fits(std::size_t pos, std::size_t len, std::size_t n)
{
    return pos <= n && n - pos >= len;
}

}  // namespace

bool listZipEntries(const std::vector<std::uint8_t>& zip,
                    std::vector<ZipEntry>& entries, std::string& err)
{
    entries.clear();
    std::size_t eocd = 0;
    if (!findEndOfCentralDir(zip, eocd, err)) return false;
    const std::size_t n = zip.size();
    const std::uint32_t count = zle16(zip, eocd + 10);
    // [B] PKWARE APPNOTE §§4.4.19–22. This reader has one disk, numbered zero.
    if (zle16(zip, eocd + 4) || zle16(zip, eocd + 6) || zle16(zip, eocd + 8) != count) {
        err = "multi-disk zip is not supported";
        return false;
    }
    std::size_t cd = zle32(zip, eocd + 16);
    entries.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        if (!fits(cd, 46, n) || zle32(zip, cd) != 0x02014B50u) {
            err = "malformed zip central directory";
            return false;
        }
        // [B] PKWARE APPNOTE 6.3.11 §4.4.13 (disk number start) and §4.4.16
        // (local offset, from the start of that disk).
        if (zle16(zip, cd + 34) != 0) {
            entries.clear();
            err = "zip member starts on another disk";
            return false;
        }
        const std::uint32_t nameLen = zle16(zip, cd + 28);
        if (!fits(cd + 46, nameLen, n)) { err = "malformed zip central directory"; return false; }
        ZipEntry e;
        e.name.assign(reinterpret_cast<const char*>(zip.data() + cd + 46), nameLen);
        e.centralOffset = cd;
        e.compressedSize = zle32(zip, cd + 20);
        e.uncompressedSize = zle32(zip, cd + 24);
        e.localOffset = zle32(zip, cd + 42);
        entries.push_back(std::move(e));
        cd += 46 + nameLen + zle16(zip, cd + 30) + zle16(zip, cd + 32);
    }
    // One entry, one stretch of the file. A zip writer lays its members out
    // one after the other; entries that share a local header (or start
    // inside another's data) let a few KB of archive declare the same
    // compressed block thousands of times over, and every reader that
    // unpacks "all the members" writes it thousands of times (bug hunt
    // 2026-12-01: 3,294 bytes wrote 40 MB into the media cache). Sorted by
    // offset, each must start at or past the end of the one before: its
    // 30-byte header, the name and extra its local header states when that
    // header is readable, and its compressed size (none counted for a zip64
    // marker, which this reader does not unpack anyway).
    std::vector<const ZipEntry*> byOffset;
    byOffset.reserve(entries.size());
    for (const auto& e : entries) byOffset.push_back(&e);
    std::sort(byOffset.begin(), byOffset.end(),
              [](const ZipEntry* a, const ZipEntry* b) { return a->localOffset < b->localOffset; });
    for (std::size_t i = 1; i < byOffset.size(); ++i) {
        const ZipEntry& prev = *byOffset[i - 1];
        std::uint64_t end = prev.localOffset + 30u;
        if (prev.compressedSize != 0xFFFFFFFFu) end += prev.compressedSize;
        const std::size_t local = static_cast<std::size_t>(prev.localOffset);
        if (prev.localOffset <= n && fits(local, 30, n) && zle32(zip, local) == 0x04034B50u)
            end += std::uint64_t(zle16(zip, local + 26)) + zle16(zip, local + 28);
        if (byOffset[i]->localOffset < end) {
            err = "malformed zip: two entries share the same data (" + prev.name + ", " +
                  byOffset[i]->name + ")";
            entries.clear();
            return false;
        }
    }
    return true;
}

bool readZipEntry(const std::vector<std::uint8_t>& zip, const ZipEntry& entry,
                  std::vector<std::uint8_t>& out, std::string& err,
                  std::size_t maxBytes, bool* unsupported)
{
    out.clear();
    if (unsupported) *unsupported = false;
    const std::size_t n = zip.size();
    const std::string& member = entry.name;
    const std::size_t cd = entry.centralOffset;
    if (!fits(cd, 46, n) || zle32(zip, cd) != 0x02014B50u) {
        err = "malformed zip central directory";
        return false;
    }
    const std::uint32_t flags  = zle16(zip, cd + 8);
    const std::uint32_t method = zle16(zip, cd + 10);
    const std::uint32_t crc    = zle32(zip, cd + 16);
    const std::uint32_t csize  = zle32(zip, cd + 20);
    const std::uint32_t usize  = zle32(zip, cd + 24);
    const std::size_t   local  = zle32(zip, cd + 42);
    if ((flags & 1u) || (method != 0 && method != 8)) {
        if (unsupported) *unsupported = true;
        err = member + ": encrypted or compressed with method " +
              std::to_string(method) + " — not readable in-process";
        return false;
    }
    if (usize > maxBytes || usize > static_cast<std::uint32_t>(INT_MAX) ||
        csize > static_cast<std::uint32_t>(INT_MAX)) {
        err = member + " expands to " + std::to_string(usize) +
              " bytes — refusing to unpack it";
        return false;
    }
    if (!fits(local, 30, n) || zle32(zip, local) != 0x04034B50u) {
        err = member + ": malformed local header";
        return false;
    }
    const std::size_t extra = std::size_t(zle16(zip, local + 26)) + zle16(zip, local + 28);
    if (!fits(local + 30, extra, n) || !fits(local + 30 + extra, csize, n)) {
        err = member + ": truncated archive";
        return false;
    }
    const std::uint8_t* src = zip.data() + local + 30 + extra;
    if (method == 0) {
        if (csize != usize) { err = member + ": stored sizes disagree"; return false; }
        out.assign(src, src + csize);
    } else {
        out.resize(usize);
        // One spare byte: a decoder that would overrun reports it as a
        // length mismatch instead of a short read that looks complete.
        out.push_back(0);
        const int got = stbi_zlib_decode_noheader_buffer(
            reinterpret_cast<char*>(out.data()), static_cast<int>(out.size()),
            reinterpret_cast<const char*>(src), static_cast<int>(csize));
        if (got != static_cast<int>(usize)) {
            out.clear();
            err = member + ": inflate failed";
            return false;
        }
        out.resize(usize);
    }
    if (crc32Of(out.data(), out.size()) != crc) {
        out.clear();
        err = member + ": CRC-32 mismatch — damaged archive";
        return false;
    }
    return true;
}

bool readZipMember(const std::vector<std::uint8_t>& zip,
                   const std::string& member,
                   std::vector<std::uint8_t>& out,
                   std::string& err,
                   std::size_t maxBytes,
                   bool* unsupported)
{
    out.clear();
    if (unsupported) *unsupported = false;
    std::vector<ZipEntry> entries;
    if (!listZipEntries(zip, entries, err)) return false;
    for (const auto& e : entries)
        if (e.name == member) return readZipEntry(zip, e, out, err, maxBytes, unsupported);
    err = member + " is not in the archive";
    return false;
}

bool listZipMembers(const std::vector<std::uint8_t>& zip,
                    std::vector<std::string>& names,
                    std::string& err)
{
    names.clear();
    std::vector<ZipEntry> entries;
    if (!listZipEntries(zip, entries, err)) return false;
    names.reserve(entries.size());
    for (auto& e : entries) names.push_back(std::move(e.name));
    return true;
}


bool gunzip(const std::vector<std::uint8_t>& gz, std::vector<std::uint8_t>& out,
            std::string& err, std::size_t maxBytes, std::string* name)
{
    out.clear();
    if (gz.size() < 18 || gz[0] != 0x1F || gz[1] != 0x8B || gz[2] != 8) {
        err = "not a gzip stream";
        return false;
    }
    const std::uint8_t flags = gz[3];
    // [B] RFC 1952 §§2.3.1–2.3.1.2: reserved flags must be zero,
    // FHCRC is the low half of CRC-32 over all preceding header bytes.
    if (flags & 0xE0) { err = "gzip: reserved header flags"; return false; }
    const std::size_t end = gz.size() - 8;
    std::size_t p = 10;
    if (flags & 0x04) {
        if (!fits(p, 2, end)) { err = "gzip: truncated extra length"; return false; }
        const auto length = zle16(gz, p);
        p += 2;
        if (!fits(p, length, end)) { err = "gzip: truncated extra field"; return false; }
        p += length;
    }
    for (const int flag : {0x08, 0x10}) {
        if (!(flags & flag)) continue;
        const auto first = gz.begin() + p;
        const auto nul = std::find(first, gz.begin() + end, 0);
        if (nul == gz.begin() + end) { err = "gzip: unterminated header string"; return false; }
        if (flag == 0x08 && name) name->assign(first, nul);
        p += static_cast<std::size_t>(nul - first) + 1;
    }
    if (flags & 0x02) {
        if (!fits(p, 2, end)) { err = "gzip: truncated header CRC"; return false; }
        if (zle16(gz, p) != (crc32Of(gz.data(), p) & 0xFFFFu)) {
            err = "gzip: header CRC mismatch";
            return false;
        }
        p += 2;
    }
    const std::uint8_t* t = gz.data() + gz.size() - 8;
    const std::uint32_t crc   = std::uint32_t(t[0] | t[1] << 8 | t[2] << 16) | std::uint32_t(t[3]) << 24;
    const std::uint32_t isize = std::uint32_t(t[4] | t[5] << 8 | t[6] << 16) | std::uint32_t(t[7]) << 24;
    if (isize > maxBytes || isize > std::uint32_t(INT_MAX - 1)) {
        err = "gzip: " + std::to_string(isize) + " bytes unpacked is more than allowed";
        return false;
    }
    out.resize(std::size_t(isize) + 1);     // one spare: an overrun shows as a length mismatch
    const int got = stbi_zlib_decode_noheader_buffer(
        reinterpret_cast<char*>(out.data()), static_cast<int>(out.size()),
        reinterpret_cast<const char*>(gz.data() + p), static_cast<int>(gz.size() - 8 - p));
    if (got != static_cast<int>(isize)) { out.clear(); err = "gzip: inflate failed"; return false; }
    out.resize(isize);
    if (crc32Of(out.data(), out.size()) != crc) { out.clear(); err = "gzip: CRC mismatch"; return false; }
    return true;
}

}  // namespace pom2
