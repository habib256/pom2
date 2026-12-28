// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
// An MFM encoder of its own for the 1.44 MB tests, independent of the reader
// it checks (Disk35Mfm.h), as Woz35Fixture.h is for GCR.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace pom2::test {

inline uint16_t crcMfm(uint16_t crc, uint8_t byte)
{
    crc ^= uint16_t(byte) << 8;
    for (int i = 0; i < 8; ++i)
        crc = uint16_t((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
    return crc;
}

inline void putMfmWord(std::vector<uint8_t>& cells, uint16_t word)
{
    for (int bit = 15; bit >= 0; --bit) cells.push_back(uint8_t((word >> bit) & 1));
}

inline void putMfmByte(std::vector<uint8_t>& cells, uint8_t byte, bool& previous)
{
    for (int bit = 7; bit >= 0; --bit) {
        const bool data = (byte >> bit) & 1;
        cells.push_back(uint8_t(!previous && !data));
        cells.push_back(uint8_t(data));
        previous = data;
    }
}

inline void putMfmField(std::vector<uint8_t>& cells, uint8_t mark,
                 const uint8_t* payload, size_t count)
{
    bool previous = false;
    for (int i = 0; i < 12; ++i) putMfmByte(cells, 0, previous);
    for (int i = 0; i < 3; ++i) putMfmWord(cells, 0x4489);
    previous = true;
    putMfmByte(cells, mark, previous);
    uint16_t crc = 0xFFFF;
    for (int i = 0; i < 3; ++i) crc = crcMfm(crc, 0xA1);
    crc = crcMfm(crc, mark);
    for (size_t i = 0; i < count; ++i) {
        putMfmByte(cells, payload[i], previous);
        crc = crcMfm(crc, payload[i]);
    }
    putMfmByte(cells, uint8_t(crc >> 8), previous);
    putMfmByte(cells, uint8_t(crc), previous);
}

/// One side of a 1.44 MB track: 18 sectors of 512 bytes, from `sectors`.
inline std::vector<uint8_t> encodeMfmTrack(int track, int head, const uint8_t* sectors)
{
    std::vector<uint8_t> cells(640, 0);
    for (int s = 1; s <= 18; ++s) {
        const uint8_t id[4] = {uint8_t(track), uint8_t(head), uint8_t(s), 2};
        putMfmField(cells, 0xFE, id, 4);
        putMfmField(cells, 0xFB, sectors + size_t(s - 1) * 512, 512);
        cells.insert(cells.end(), 256, 0);
    }
    return cells;
}

}
