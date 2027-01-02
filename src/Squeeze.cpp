// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Squeeze expansion. The sources are in Squeeze.h.

#include "Squeeze.h"

#include <array>

namespace pom2::squeeze {
namespace {

constexpr uint8_t kDelimiter = 0x90;     // [B] sqcom.h DLE
constexpr int kEndSymbol = 256;          // [B] sqcom.h SPEOF
constexpr unsigned kMaxNodes = 256;      // [B] usq.c: numnodes < NUMVALS (257)

unsigned word(const uint8_t* p) { return unsigned(p[0]) | unsigned(p[1]) << 8; }

bool decode(const uint8_t* p, std::size_t n, std::size_t at, std::vector<uint8_t>& out,
            std::string& error, std::size_t maxBytes, std::size_t expected)
{
    if (n - at < 2) { error = "squeezed data ends inside its tree"; return false; }
    const unsigned nodes = word(p + at);
    at += 2;
    if (nodes > kMaxNodes) { error = "squeezed data has a tree of " + std::to_string(nodes) + " nodes"; return false; }
    if ((n - at) / 4 < nodes) { error = "squeezed data ends inside its tree"; return false; }
    std::vector<std::array<int, 2>> tree(nodes);
    for (unsigned i = 0; i < nodes; ++i)
        for (int side = 0; side < 2; ++side) {
            const int child = static_cast<int16_t>(word(p + at + 4 * i + 2 * side));
            // A node points at a node of the tree or holds a value 0..256.
            if (child >= 0 ? unsigned(child) >= nodes : -(child + 1) > kEndSymbol) {
                error = "squeezed data has a damaged tree";
                return false;
            }
            tree[i][side] = child;
        }
    at += 4 * std::size_t{nodes};
    std::vector<uint8_t> result;
    // [B] sq.c wrt_head: an empty file writes no node and no data.
    if (nodes == 0) {
        if (expected != SIZE_MAX && expected != 0) { error = "squeezed data is empty"; return false; }
        out = std::move(result);
        return true;
    }
    // Check all branches, including ones this particular bitstream skips.
    // In a tree every internal node is reached exactly once from the root.
    std::array<bool, kMaxNodes> seen{};
    std::array<unsigned, kMaxNodes> order{};
    unsigned count = 1;
    seen[0] = true;
    for (unsigned i = 0; i < count; ++i) {
        for (int child : tree[order[i]]) {
            if (child < 0) continue;
            const auto idx = static_cast<unsigned>(child);
            if (seen[idx]) { error = "squeezed data revisits a tree node"; return false; }
            seen[idx] = true;
            order[count++] = idx;
        }
    }
    if (count != nodes) { error = "squeezed data has unreachable tree nodes"; return false; }
    const std::size_t bits = (n - at) * 8;
    std::size_t bit = 0;
    int previous = -1;
    bool repeat = false;
    const auto emit = [&](uint8_t value, std::size_t copies) {
        const std::size_t limit = expected != SIZE_MAX && expected < maxBytes ? expected : maxBytes;
        if (copies > limit - result.size()) {
            error = expected != SIZE_MAX && expected <= maxBytes
                ? "squeezed data is longer than its thread says"
                : "squeezed data expands past the size limit";
            return false;
        }
        result.insert(result.end(), copies, value);
        return true;
    };
    while (expected == SIZE_MAX || result.size() < expected) {
        int node = 0, symbol = 0;
        for (;;) {
            if (bit >= bits) { error = "squeezed data ends before its end mark"; return false; }
            const int side = (p[at + bit / 8] >> (bit % 8)) & 1;
            ++bit;
            const int child = tree[std::size_t(node)][std::size_t(side)];
            if (child < 0) { symbol = -(child + 1); break; }
            node = child;
        }
        if (symbol == kEndSymbol) {
            // [D] fadden/ciderpress nufxlib/Squeeze.c @ 84706d7e refuses it too: a run with no count.
            if (repeat) { error = "squeezed data ends where a run count was due"; return false; }
            break;
        }
        if (repeat) {
            repeat = false;
            if (symbol == 0) {
                // "DLE 0" is the delimiter itself; usq.c leaves the repeated value alone.
                if (!emit(kDelimiter, 1)) return false;
            } else if (symbol > 1) {
                if (previous < 0) { error = "squeezed data repeats before any byte"; return false; }
                // The count includes the copy already written.
                if (!emit(uint8_t(previous), std::size_t(symbol) - 1)) return false;
            }
        } else if (symbol == kDelimiter) {
            repeat = true;
        } else {
            if (!emit(uint8_t(symbol), 1)) return false;
            previous = symbol;
        }
    }
    if (expected != SIZE_MAX && result.size() != expected) {
        error = "squeezed data is shorter than its thread says";
        return false;
    }
    out = std::move(result);
    return true;
}

} // namespace

bool hasHeader(const uint8_t* data, std::size_t size)
{
    return size >= 2 && data[0] == 0x76 && data[1] == 0xFF;
}

bool expandFile(const uint8_t* data, std::size_t size, Result& out, std::string& error, std::size_t maxBytes)
{
    if (!hasHeader(data, size) || size < 4) { error = "not a squeezed file"; return false; }
    const unsigned checksum = word(data + 2);
    std::size_t at = 4;
    std::string name;
    while (at < size && data[at] != 0) {
        if (name.size() >= 256) { error = "squeezed file name is not terminated"; return false; }
        name.push_back(static_cast<char>(data[at++] & 0x7F));
    }
    if (at >= size) { error = "squeezed file name is not terminated"; return false; }
    ++at;
    Result result;
    if (!decode(data, size, at, result.data, error, maxBytes, SIZE_MAX)) return false;
    unsigned sum = 0;
    for (uint8_t b : result.data) sum = (sum + b) & 0xFFFF;
    result.checksumMatches = sum == checksum;
    result.storedName = std::move(name);
    out = std::move(result);
    error.clear();
    return true;
}

bool expandBody(const uint8_t* data, std::size_t size, std::vector<uint8_t>& out, std::string& error,
                std::size_t maxBytes, std::size_t expected)
{
    error.clear();
    return decode(data, size, 0, out, error, maxBytes, expected);
}

} // namespace pom2::squeeze
