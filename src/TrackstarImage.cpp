// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "TrackstarImage.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <utility>

namespace pom2::trackstar {

bool toWoz(const std::vector<uint8_t>& image, std::vector<uint8_t>& woz,
           std::string& note, std::string& error, bool recoverUnanalysed)
{
    // Layout: [D] CiderPress II DiskArc/Disk/Trackstar-notes.md @ 8f0bfad. The Trackstar E
    // manual describes the 40 whole-track and 80 whole/half-track modes.
    constexpr std::size_t recordSize = 0x1a00;
    constexpr std::size_t dataOffset = 0x81;
    constexpr std::size_t lengthOffset = recordSize - 2;
    constexpr std::size_t blockSize = 512;
    const auto tracks = image.size() / recordSize;
    woz.clear();
    note.clear();
    if ((tracks != 40 && tracks != 80) || image.size() % recordSize != 0) {
        error = "Trackstar image must contain 40 or 80 complete track records";
        return false;
    }

    std::vector<uint8_t> result(3 * blockSize);
    const auto put = [&](std::size_t offset, std::uint32_t value, unsigned width) {
        for (unsigned i = 0; i < width; ++i)
            result[offset + i] = static_cast<uint8_t>(value >> (8 * i));
    };
    std::memcpy(result.data(), "WOZ2\xff\x0a\x0d\x0a", 8);
    std::memcpy(result.data() + 12, "INFO", 4);
    put(16, 60, 4);
    result[20] = 2;
    result[21] = 1;
    result[22] = 1;  // A capture is mounted write-protected.
    std::fill_n(result.begin() + 25, 32, ' ');
    std::memcpy(result.data() + 25, "POM2 Trackstar import", 21);
    result[57] = 1;
    result[59] = 32;
    std::memcpy(result.data() + 80, "TMAP", 4);
    put(84, 160, 4);
    std::fill_n(result.begin() + 88, 160, 0xff);
    std::memcpy(result.data() + 248, "TRKS", 4);

    const unsigned stride = tracks == 80 ? 2 : 4;
    unsigned stored = 0;
    unsigned absent = 0;
    unsigned recovered = 0;
    std::size_t largest = 0;
    for (std::size_t i = 0; i < tracks; ++i) {
        const auto* record = image.data() + i * recordSize;
        std::size_t length = record[lengthOffset] | (std::size_t(record[lengthOffset + 1]) << 8);
        if (record[dataOffset - 1] != (tracks == 80 ? 1 : 0) || length > lengthOffset - dataOffset) {
            error = "Invalid Trackstar track record " + std::to_string(i);
            return false;
        }
        if (length == 0) {
            // TrackStore records a zero length when analysis fails. Try the
            // full buffer in recovery mode, leaving empty buffers unmapped.
            if (!recoverUnanalysed ||
                std::all_of(record + dataOffset, record + lengthOffset, [](uint8_t b) { return b == 0; })) {
                ++absent;
                continue;
            }
            length = lengthOffset - dataOffset;
            ++recovered;
        }
        const auto blocks = (length + blockSize - 1) / blockSize;
        const auto start = result.size();
        const auto entry = 256 + 8 * stored;
        put(entry, static_cast<uint32_t>(start / blockSize), 2);
        put(entry + 2, static_cast<uint32_t>(blocks), 2);
        put(entry + 4, static_cast<uint32_t>(length * 8), 4);
        result.resize(start + blocks * blockSize);
        std::reverse_copy(record + dataOffset, record + dataOffset + length, result.begin() + start);
        std::fill_n(result.begin() + 88 + i * stride, stride, static_cast<uint8_t>(stored++));
        largest = std::max(largest, blocks);
    }
    if (stored == 0) { error = "Trackstar image has no readable track records"; return false; }
    put(64, static_cast<uint32_t>(largest), 2);
    put(252, static_cast<uint32_t>(result.size() - 256), 4);
    uint32_t crc = 0xffffffffu;
    for (std::size_t i = 12; i < result.size(); ++i) {
        crc ^= result[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
    }
    put(8, ~crc, 4);
    woz = std::move(result);
    note = "Imported " + std::to_string(stored) + " Trackstar records as nominal WOZ bit cells";
    if (absent != 0) note += " (" + std::to_string(absent) + " unanalysed records left unmapped)";
    if (recovered != 0) note += "; retained " + std::to_string(recovered) +
                               " unanalysed track buffers (may contain residual data)";
    error.clear();
    return true;
}

}
