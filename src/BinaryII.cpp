// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Binary II reading. The sources are in BinaryII.h.

#include "BinaryII.h"
#include "Squeeze.h"

#include <algorithm>

namespace pom2::binary2 {
namespace {

bool idBytes(const uint8_t* h)
{
    return h[0] == 0x0A && h[1] == 0x47 && h[2] == 0x4C && h[18] == 0x02;
}

bool endsWith(const std::string& name, const char* tail)
{
    const std::size_t n = std::char_traits<char>::length(tail);
    if (name.size() < n) return false;
    return std::equal(name.end() - std::ptrdiff_t(n), name.end(), tail, [](char a, char b) {
        return (a >= 'a' && a <= 'z' ? a - 32 : a) == b;
    });
}

} // namespace

bool looksLikeBinaryII(const uint8_t* bytes, std::size_t size)
{
    return size >= kBlock && idBytes(bytes);
}

bool readArchive(const std::vector<uint8_t>& bytes, std::vector<Entry>& out, std::string& error,
                 std::size_t maxBytes)
{
    if (!looksLikeBinaryII(bytes.data(), bytes.size())) { error = "not a Binary II file"; return false; }
    std::vector<Entry> entries;
    std::size_t at = 0, total = 0;
    unsigned index = 0, remaining = 0;
    for (;;) {
        ++index;
        const std::string where = "Binary II entry " + std::to_string(index);
        if (bytes.size() - at < kBlock || !idBytes(bytes.data() + at)) {
            error = where + ": header missing or damaged";
            return false;
        }
        const uint8_t* h = bytes.data() + at;
        at += kBlock;
        Entry e;
        e.access = h[3];
        e.fileType = h[4];
        e.storageType = h[7];
        e.auxType = uint32_t(h[5]) | uint32_t(h[6]) << 8 | uint32_t(h[109]) << 16 | uint32_t(h[110]) << 24;
        e.osType = h[121];
        const uint64_t eof = uint64_t(h[20]) | uint64_t(h[21]) << 8 | uint64_t(h[22]) << 16 | uint64_t(h[116]) << 24;
        const unsigned nameLength = h[23];
        if (nameLength == 0 || nameLength > 64) { error = where + ": name length " + std::to_string(nameLength); return false; }
        for (unsigned i = 0; i < nameLength; ++i) {
            const char c = static_cast<char>(h[24 + i] & 0x7F);
            if (c < ' ' || c == 0x7F) { error = where + ": the name holds a control character"; return false; }
            e.path.push_back(c);
        }
        const bool phantom = h[124] != 0;
        const uint8_t flags = h[125];
        const unsigned following = h[127];
        // Some large archives saturate the one-byte count. Once it is
        // exact, every header (including a phantom) consumes one entry.
        if (index > 1 && remaining < 255 && following + 1 != remaining) {
            error = where + ": inconsistent files-to-follow count";
            return false;
        }
        remaining = following;
        e.isDirectory = e.fileType == 0x0F || e.storageType == 0x0D;
        const uint64_t stored = e.isDirectory ? 0 : eof;
        const uint64_t padded = (stored + kBlock - 1) / kBlock * kBlock;
        if (padded > bytes.size() - at) {
            // The last block of the last file may lack its padding.
            if (following != 0 || stored > bytes.size() - at) { error = where + " (" + e.path + "): data truncated"; return false; }
        }
        const uint8_t* data = bytes.data() + at;
        at += std::min<uint64_t>(padded, bytes.size() - at);
        if (!phantom) {
            e.encrypted = (flags & 0x40) != 0;
            e.sparse = (flags & 0x01) != 0;
            const bool compressed = (flags & 0x80) != 0 || endsWith(e.path, ".QQ");
            if (compressed && !e.encrypted && !e.sparse && squeeze::hasHeader(data, stored)) {
                squeeze::Result expanded;
                std::string why;
                if (!squeeze::expandFile(data, stored, expanded, why, maxBytes - total)) {
                    error = where + " (" + e.path + "): " + why;
                    return false;
                }
                e.squeezed = true;
                e.storedName = std::move(expanded.storedName);
                e.data = std::move(expanded.data);
                if (!expanded.checksumMatches) e.checksumDiffers = true;
            } else {
                if (stored > maxBytes - total) { error = "the archive expands past the size limit"; return false; }
                e.data.assign(data, data + stored);
                e.compressedUnknown = !e.encrypted && !e.sparse && (flags & 0x80);
            }
            total += e.data.size();
            entries.push_back(std::move(e));
        }
        if (following == 0) {
            if (looksLikeBinaryII(bytes.data() + at, bytes.size() - at)) {
                error = where + ": another header follows the last entry";
                return false;
            }
            break;
        }
        if (index >= 4096) { error = "Binary II archive lists too many files"; return false; }
    }
    out = std::move(entries);
    error.clear();
    return true;
}

} // namespace pom2::binary2
