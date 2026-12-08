// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// AdtTestClient — the ADTPro client's side of the protocol for the transport
// tests (adt_udp, adt_audio, adt_cassette), written from the client's own
// source ([C] ADTPro 2.1.0 `src/client/prodos/ethernet/ethproto.asm` and
// `audio/audproto.asm` @ 3580637b: FNREQUEST, PUTACKBLK, PUTFINALACK,
// HOMEREQUEST, SENDWIDE, RECVWIDE — the same bytes on every transport).
// adt_engine_test.cpp has the same helpers for the serial stream.

#ifndef POM2_TESTS_ADT_TEST_CLIENT_H
#define POM2_TESTS_ADT_TEST_CLIENT_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace adttest {

using Bytes = std::vector<uint8_t>;

inline uint16_t crc16(const uint8_t* b, std::size_t n)
{
    uint16_t crc = 0;
    for (std::size_t i = 0; i < n; ++i) {
        crc ^= static_cast<uint16_t>(b[i] << 8);
        for (int k = 0; k < 8; ++k) crc = static_cast<uint16_t>((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
    }
    return crc;
}

/// FNREQUEST: 'A', length, 0, command, check, the name and its zero, the
/// extra bytes, the payload's check byte.
inline Bytes request(uint8_t cmd, const std::string& name, const Bytes& extra = {})
{
    Bytes payload;
    for (char c : name) payload.push_back(static_cast<uint8_t>(c) | 0x80);
    payload.push_back(0);
    payload.insert(payload.end(), extra.begin(), extra.end());
    const auto lo = static_cast<uint8_t>(payload.size());
    Bytes out{0xC1, lo, 0, cmd, static_cast<uint8_t>(0xC1 ^ lo ^ cmd)};
    uint8_t check = 0;
    for (uint8_t b : payload) { out.push_back(b); check ^= b; }
    out.push_back(check);
    return out;
}

/// PUTACKBLK (ethproto.asm:343-375): "A", 3, 0, "K", $09, type, block lo, hi, check.
inline Bytes ack(uint8_t type, uint32_t block)
{
    const auto lo = static_cast<uint8_t>(block), hi = static_cast<uint8_t>(block >> 8);
    return {0xC1, 3, 0, 0xCB, 0x09, type, lo, hi, static_cast<uint8_t>(type ^ lo ^ hi)};
}

/// PUTFINALACK (ethproto.asm:381-406).
inline Bytes summary(uint8_t errors) { return {0xC1, 1, 0, 0xD9, 0x19, errors, errors}; }
/// HOMEREQUEST (ethproto.asm:108-129): "A", 0, 0, "X", $19.
inline Bytes home() { return {0xC1, 0, 0, 0xD8, 0x19}; }

/// SENDWIDE: a data packet, RLE and CRC.
inline Bytes dataPacket(const uint8_t* bytes, std::size_t size, uint32_t block)
{
    const auto lo = static_cast<uint8_t>(size), hi = static_cast<uint8_t>(size >> 8);
    Bytes out{0xC1, lo, hi, 0xD3, static_cast<uint8_t>(0xC1 ^ lo ^ hi ^ 0xD3),
              static_cast<uint8_t>(block), static_cast<uint8_t>(block >> 8)};
    uint8_t prev = 0;
    for (std::size_t base = 0; base < size; base += 256)
        for (std::size_t pos = 0; pos < 256;) {
            const uint8_t v = bytes[base + pos];
            const auto d = static_cast<uint8_t>(v - prev);
            prev = v;
            out.push_back(d);
            ++pos;
            if (d == 0) {
                while (pos < 256 && bytes[base + pos] == v) ++pos;
                out.push_back(static_cast<uint8_t>(pos));
            }
        }
    const uint16_t crc = crc16(bytes, size);
    out.push_back(static_cast<uint8_t>(crc));
    out.push_back(static_cast<uint8_t>(crc >> 8));
    return out;
}

/// RECVWIDE: the server's data packet at in[at..], decoded; false when
/// malformed or its CRC is wrong. `at` moves past it.
inline bool decodePacket(const Bytes& in, std::size_t& at, uint32_t& block, Bytes& bytes)
{
    if (in.size() < at + 7 || in[at] != 0xC1 || in[at + 3] != 0xD3) return false;
    if ((in[at] ^ in[at + 1] ^ in[at + 2] ^ in[at + 3]) != in[at + 4]) return false;
    const std::size_t size = in[at + 1] | (in[at + 2] << 8);
    block = in[at + 5] | (in[at + 6] << 8);
    std::size_t p = at + 7;
    bytes.clear();
    uint8_t prev = 0;
    for (std::size_t page = 0; page < size; page += 256)
        for (std::size_t pos = 0; pos < 256;) {
            if (p >= in.size()) return false;
            const uint8_t d = in[p++];
            if (d) { prev = static_cast<uint8_t>(prev + d); bytes.push_back(prev); ++pos; continue; }
            if (p >= in.size()) return false;
            const std::size_t end = in[p++] ? in[p - 1] : 256;
            while (pos < end) { bytes.push_back(prev); ++pos; }
        }
    if (p + 2 > in.size()) return false;
    const uint16_t crc = static_cast<uint16_t>(in[p] | (in[p + 1] << 8));
    at = p + 2;
    return crc == crc16(bytes.data(), bytes.size());
}

inline Bytes slurp(const std::filesystem::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

inline void put(const std::filesystem::path& p, const Bytes& b)
{
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

/// Bytes with runs in them (for the RLE) and no period shorter than a block.
inline Bytes pattern(std::size_t n, uint32_t seed)
{
    Bytes b(n);
    for (std::size_t i = 0; i < n; ++i) b[i] = static_cast<uint8_t>((i * 7 + seed + (i >> 9)) & 0xFF);
    for (std::size_t i = 0; i < n; i += 1024)
        std::fill_n(b.begin() + static_cast<std::ptrdiff_t>(i), std::min<std::size_t>(300, n - i), uint8_t(seed));
    return b;
}

} // namespace adttest

#endif // POM2_TESTS_ADT_TEST_CLIENT_H
