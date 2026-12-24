// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// BinSCII decoding. The sources are in BinSCII.h.

#include "BinSCII.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <tuple>

namespace pom2::binscii {
namespace {

constexpr char kSignature[] = "FiLeStArTfIlEsTaRt";
constexpr std::size_t kSegmentBytes = 12288, kLineBytes = 48, kLineChars = 64;
constexpr std::size_t kAttributeChars = 1 + 15 + 36, kAttributeBytes = 27;
constexpr uint32_t kMaxFileBytes = 0xFFFFFF;      // a ProDOS EOF
constexpr std::size_t kMaxFiles = 65536;          // ArchiveCatalog's bound on a catalog

std::vector<std::string> splitLines(const std::vector<uint8_t>& text)
{
    std::vector<std::string> lines;
    std::string line;
    const auto flush = [&] {
        const auto first = line.find_first_not_of(" \t");
        const auto last = line.find_last_not_of(" \t");
        lines.push_back(first == std::string::npos ? std::string() : line.substr(first, last - first + 1));
        line.clear();
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = static_cast<char>(text[i] & 0x7F);
        if (c == '\r') {
            flush();
            if (i + 1 < text.size() && (text[i + 1] & 0x7F) == '\n') ++i;
        } else if (c == '\n') {
            flush();
        } else {
            line.push_back(c);
        }
    }
    if (!line.empty()) flush();
    return lines;
}

// Four symbols to three bytes, as BinSCII.cs DecodeString.
bool decodeSymbols(const std::string& s, const std::array<int, 128>& lookup, uint8_t* out)
{
    for (std::size_t i = 0; i + 4 <= s.size(); i += 4) {
        int v[4];
        for (int k = 0; k < 4; ++k) {
            const auto c = static_cast<unsigned char>(s[i + std::size_t(k)]);
            if (c >= 128 || lookup[c] < 0) return false;
            v[k] = lookup[c];
        }
        *out++ = static_cast<uint8_t>(v[3] << 2 | v[2] >> 4);
        *out++ = static_cast<uint8_t>(v[2] << 4 | v[1] >> 2);
        *out++ = static_cast<uint8_t>(v[1] << 6 | v[0]);
    }
    return true;
}

uint32_t u24(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16; }

// What makes two segments parts of one file.
using FileKey = std::tuple<std::string, uint32_t, uint8_t, uint16_t, uint8_t, uint8_t>;

struct Pending {
    File file;
    std::vector<uint8_t> buffer;
    std::vector<bool> seen;
    std::vector<bool> good;   // the copy kept of that segment passed its CRC
};

} // namespace

uint16_t crc16(uint16_t seed, const uint8_t* data, std::size_t size)
{
    uint16_t crc = seed;
    for (std::size_t i = 0; i < size; ++i) {
        crc ^= static_cast<uint16_t>(data[i] << 8);
        for (int b = 0; b < 8; ++b)
            crc = (crc & 0x8000) ? static_cast<uint16_t>((crc << 1) ^ 0x1021) : static_cast<uint16_t>(crc << 1);
    }
    return crc;
}

bool looksLikeBinSCII(const std::vector<uint8_t>& text)
{
    const std::size_t n = std::min<std::size_t>(text.size(), 65536);
    const std::size_t sig = sizeof kSignature - 1;
    for (std::size_t i = 0; i + sig <= n; ++i) {
        if (i > 0 && (text[i - 1] & 0x7F) != '\r' && (text[i - 1] & 0x7F) != '\n' &&
            (text[i - 1] & 0x7F) != ' ' && (text[i - 1] & 0x7F) != '\t')
            continue;
        bool match = true;
        for (std::size_t k = 0; k < sig && match; ++k) match = (text[i + k] & 0x7F) == uint8_t(kSignature[k]);
        if (match) return true;
    }
    return false;
}

bool decode(const std::vector<uint8_t>& text, std::vector<File>& out, std::string& error, std::size_t maxBytes)
{
    const auto lines = splitLines(text);
    std::vector<Pending> files;
    std::map<FileKey, std::size_t> byKey;
    std::size_t total = 0;
    unsigned segmentNumber = 0;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (lines[i] != kSignature) continue;
        const std::string where = "BinSCII segment " + std::to_string(++segmentNumber);
        if (i + 3 >= lines.size()) { error = where + ": cut short"; return false; }
        const std::string& dictionary = lines[i + 1];
        const std::string& attributes = lines[i + 2];
        std::array<int, 128> lookup;
        lookup.fill(-1);
        if (dictionary.size() != 64) { error = where + ": the dictionary is not 64 symbols"; return false; }
        for (std::size_t k = 0; k < 64; ++k) {
            const auto c = static_cast<unsigned char>(dictionary[k]);
            if (c >= 128 || lookup[c] >= 0) { error = where + ": a symbol appears twice in the dictionary"; return false; }
            lookup[c] = int(k);
        }
        if (attributes.size() != kAttributeChars) { error = where + ": the name line is not 52 characters"; return false; }
        const int nameLength = attributes[0] - 0x40;
        if (nameLength < 1 || nameLength > 15) { error = where + ": a name of " + std::to_string(nameLength) + " characters"; return false; }
        File info;
        info.name = attributes.substr(1, std::size_t(nameLength));
        if (!std::all_of(info.name.begin(), info.name.end(), [](char c) { return c > ' ' && c < 0x7F && c != '/'; })) {
            error = where + ": the name holds a blank or a control character";
            return false;
        }
        uint8_t a[kAttributeBytes];
        if (!decodeSymbols(attributes.substr(16), lookup, a)) { error = where + ": a symbol outside the dictionary"; return false; }
        if (crc16(0, a, 24) != uint16_t(a[24] | a[25] << 8)) { error = where + " (" + info.name + "): the header fails its CRC"; return false; }
        info.length = u24(a);
        const uint32_t offset = u24(a + 3);
        info.access = a[6];
        info.fileType = a[7];
        info.auxType = uint16_t(a[8] | a[9] << 8);
        info.storageType = a[10];
        const uint32_t segmentLength = u24(a + 21);
        if (info.length == 0 || info.length > kMaxFileBytes || offset % kSegmentBytes ||
            segmentLength == 0 || segmentLength > kSegmentBytes || segmentLength > info.length - std::min(offset, info.length) ||
            offset >= info.length) {
            error = where + " (" + info.name + "): its offset and lengths disagree";
            return false;
        }
        const std::size_t dataLines = (segmentLength + kLineBytes - 1) / kLineBytes;
        if (i + 3 + dataLines >= lines.size()) { error = where + " (" + info.name + "): cut short"; return false; }
        std::vector<uint8_t> data(dataLines * kLineBytes);
        uint16_t crc = 0;
        for (std::size_t k = 0; k < dataLines; ++k) {
            const std::string& line = lines[i + 3 + k];
            if (line.size() != kLineChars || !decodeSymbols(line, lookup, data.data() + k * kLineBytes)) {
                error = where + " (" + info.name + "): line " + std::to_string(k + 1) + " is damaged";
                return false;
            }
            crc = crc16(crc, data.data() + k * kLineBytes, kLineBytes);
        }
        const std::string& crcLine = lines[i + 3 + dataLines];
        uint8_t stored[3];
        if (crcLine.size() != 4 || !decodeSymbols(crcLine, lookup, stored)) {
            error = where + " (" + info.name + "): the CRC line is damaged";
            return false;
        }
        i += 3 + dataLines;

        // One file: the same name and the same attributes in every segment.
        // Found through an index: a linear search per segment made a text of
        // 32 000 one-segment files take 9 s (bug hunt 2026-12-22).
        const FileKey key{info.name, info.length, info.fileType, info.auxType, info.access, info.storageType};
        auto found = byKey.find(key);
        if (found == byKey.end()) {
            if (files.size() >= kMaxFiles) { error = "the text holds more than 65 536 files"; return false; }
            if (info.length > maxBytes - total) { error = "the files expand past the size limit"; return false; }
            total += info.length;
            Pending p;
            p.file = info;
            p.file.segments = unsigned((info.length + kSegmentBytes - 1) / kSegmentBytes);
            p.buffer.assign(info.length, 0);
            p.seen.assign(p.file.segments, false);
            p.good.assign(p.file.segments, false);
            files.push_back(std::move(p));
            found = byKey.emplace(key, files.size() - 1).first;
        }
        Pending* const it = &files[found->second];
        const std::size_t index = offset / kSegmentBytes;
        // [E] No document says which copy of a repeated segment counts. The
        // first one does, unless it failed its CRC and a later one passes: a
        // part posted again because the first was damaged.
        const bool good = crc == uint16_t(stored[0] | stored[1] << 8);
        if (!it->seen[index] || (good && !it->good[index])) {
            it->seen[index] = true;
            it->good[index] = good;
            std::memcpy(it->buffer.data() + offset, data.data(), segmentLength);
        }
    }
    if (segmentNumber == 0) { error = "no BinSCII segment"; return false; }
    std::vector<File> result;
    for (auto& p : files) {
        p.file.present = unsigned(std::count(p.seen.begin(), p.seen.end(), true));
        p.file.dataCrcMatches = p.seen == p.good;
        if (p.file.present == p.file.segments) p.file.data = std::move(p.buffer);
        result.push_back(std::move(p.file));
    }
    out = std::move(result);
    error.clear();
    return true;
}

} // namespace pom2::binscii
