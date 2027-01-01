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

// A sector written to a WOZ bit track through the whole Disk II card, then
// read back through it:
//   - at every cell width a WOZ may declare. Transitions come 4 us apart
//     whatever that width: placed one by one on the track's own grid, bits
//     would vanish or appear;
//   - with a flush in the middle of the burst, which must not leave an old 1
//     in the cell it cuts in two.
// The bits in the saved file are checked at every width, what the card reads
// back up to 34: at 36, one eighth slow, the read sequencer itself loses its
// place in an intact field.
// The P6 PROM is used when it is there; POM2's own sequencer always.

#include "DiskIICard.h"
#include "DiskImage.h"
#include "TestTempPath.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;

const uint8_t kPattern[] = { 0x96, 0xB7, 0xDB, 0xFF, 0xED, 0x9A, 0xF7, 0xCB, 0xA6, 0xEE, 0x9D };
constexpr int kField = 343;

void put16(Bytes& v, std::size_t at, unsigned x)
{
    v[at] = static_cast<uint8_t>(x);
    v[at + 1] = static_cast<uint8_t>(x >> 8);
}
void put32(Bytes& v, std::size_t at, uint32_t x)
{
    put16(v, at, x & 0xFFFF);
    put16(v, at + 2, x >> 16);
}

// Track 0 only, one 200 ms turn of `cell` (125 ns units), every bit set.
Bytes blankWoz(unsigned cell)
{
    const uint32_t bits = 1600000 / cell + 1;
    const uint32_t blocks = (bits + 4095) / 4096;
    Bytes w(1536 + blocks * 512, 0);
    std::memcpy(w.data(), "WOZ2\xFF\n\r\n", 8);
    std::memcpy(&w[12], "INFO", 4); put32(w, 16, 60);
    w[20] = 2; w[21] = 1; w[57] = 1; w[58] = 1;
    w[59] = static_cast<uint8_t>(cell);
    put16(w, 64, blocks);
    std::memcpy(&w[80], "TMAP", 4); put32(w, 84, 160);
    std::fill_n(w.begin() + 88, 160, uint8_t{0xFF});
    w[88] = 0;
    std::memcpy(&w[248], "TRKS", 4); put32(w, 252, 1280 + blocks * 512);
    put16(w, 256, 3); put16(w, 258, blocks); put32(w, 260, bits);
    std::fill_n(w.begin() + 1536, bits / 8, uint8_t{0xFF});
    return w;
}

// Both fields, marks included, bit for bit in the saved track.
bool wholeInFile(const std::string& path)
{
    std::ifstream f(path, std::ios::binary);
    const Bytes d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (d.size() < 1536) return false;
    const std::size_t count = std::size_t(d[260]) | std::size_t(d[261]) << 8 | std::size_t(d[262]) << 16;
    std::string bits;
    const auto add = [&bits](uint8_t v) { for (int b = 7; b >= 0; --b) bits += (v >> b) & 1 ? '1' : '0'; };
    for (std::size_t i = 1536; i < d.size(); ++i) add(d[i]);
    if (bits.size() < count) return false;
    bits.resize(count);
    const std::string turn = bits + bits;
    for (uint8_t mark : { uint8_t{0x96}, uint8_t{0xAD} }) {
        bits.clear();
        for (uint8_t v : { uint8_t{0xD5}, uint8_t{0xAA}, mark }) add(v);
        for (int i = 0; i < kField; ++i) add(kPattern[i % 11]);
        for (uint8_t v : { uint8_t{0xDE}, uint8_t{0xAA}, uint8_t{0xEB} }) add(v);
        if (turn.find(bits) == std::string::npos) return false;
    }
    return true;
}

// Two bursts as a formatter lays them, D5 AA 96 then D5 AA AD, about 50 cycles
// apart; whether both fields come back whole. `flushAt`: the byte of the second
// burst during which the host flushes, -1 for none.
bool roundTrip(const std::string& path, unsigned cell, const std::string& p6, int flushAt, int lead)
{
    DiskIICard card(6);
    card.setIwmHost(false);
    card.setWriteBackEnabled(true);
    if (!p6.empty() && !card.loadLssRom(p6)) return false;
    if (!card.insertDisk(0, path)) return false;
    const auto run = [&](int n) { for (int i = 0; i < n; ++i) card.advanceCycles(1); };
    card.advanceCycles(300000);        // a machine writes long after power-on
    card.deviceSelectRead(0x9);
    card.deviceSelectRead(0xE);
    card.deviceSelectRead(0xC);
    run(50000 + lead);

    const auto burst = [&](uint8_t mark, int flush) {
        int n = 0;
        const auto put = [&](uint8_t v, int width) {
            card.deviceSelectWrite(n == 0 ? 0xF : 0xD, v);
            run(4);
            card.deviceSelectRead(0xC);
            if (n++ == flush) { run(5); card.flushPendingWrites(); run(width - 9); }
            else run(width - 4);
        };
        card.deviceSelectRead(0xD);
        card.deviceSelectRead(0xE);
        for (int i = 0; i < 10; ++i) put(0xFF, 40);
        for (uint8_t v : { uint8_t{0xD5}, uint8_t{0xAA}, mark }) put(v, 32);
        for (int i = 0; i < kField; ++i) put(kPattern[i % 11], 32);
        for (uint8_t v : { uint8_t{0xDE}, uint8_t{0xAA}, uint8_t{0xEB} }) put(v, 32);
        card.deviceSelectRead(0xE);
        card.deviceSelectRead(0xC);
    };
    burst(0x96, -1);
    run(50);
    burst(0xAD, flushAt);

    card.flushPendingWrites();
    if (!wholeInFile(path)) return false;
    if (cell > 34) return true;

    Bytes read;
    uint8_t last = 0;
    for (long i = 0; i < 82000; ++i) {     // 1.6 turns, eight polls a nibble
        card.advanceCycles(4);
        const uint8_t v = card.deviceSelectRead(0xC);
        if ((v & 0x80) && !(last & 0x80)) read.push_back(v);
        last = v;
    }
    const auto whole = [&](uint8_t mark) {
        for (std::size_t i = 0; i + 3 + kField < read.size(); ++i) {
            if (read[i] != 0xD5 || read[i + 1] != 0xAA || read[i + 2] != mark) continue;
            int k = 0;
            while (k < kField && read[i + 3 + std::size_t(k)] == kPattern[k % 11]) ++k;
            if (k == kField) return true;
        }
        return false;
    };
    return whole(0x96) && whole(0xAD);
}

// One burst handed to the image whole, in random slices, and in slices with the
// write session saved and restored between them: the same track each time, and
// every cell of it what was sent, a burst longer than the turn included.
int slicedBursts(const fs::path& dir)
{
    std::mt19937 rnd(7);
    const auto below = [&rnd](int n) { return static_cast<int>(rnd() % static_cast<unsigned>(n)); };
    const std::string path = (dir / "sliced.woz").string();
    int bad = 0;
    for (unsigned cell : { 28u, 32u, 33u, 36u, 40u })
        for (int t = 0; t < 40; ++t) {
            const Bytes blank = blankWoz(cell);
            { std::ofstream f(path, std::ios::binary);
              f.write(reinterpret_cast<const char*>(blank.data()), std::streamsize(blank.size())); }
            DiskImage whole, sliced, restored;
            for (DiskImage* d : { &whole, &sliced, &restored }) {
                d->setWriteBackEnabled(true);
                if (!d->loadFile(path)) return 1;
            }
            const int turn = whole.trackBitLength(0);
            const int cells = t % 10 == 9 ? turn + 100 + below(500) : 200 + below(3000);
            std::vector<uint8_t> sent(static_cast<std::size_t>(cells));
            int zeros = 0;
            for (auto& b : sent) { b = zeros >= 2 || below(2); zeros = b ? 0 : zeros + 1; }
            sent[0] = 1;
            const int period = whole.trackPeriod(0);
            const int64_t rev = 10'000'000 + below(1000);
            const int64_t first = rev + int64_t(period) * 3 + (t & 1 ? period - below(8000) : below(period));
            const int64_t start = first - below(40), end = first + 8LL * cells;
            std::vector<int64_t> flux;
            for (int i = 0; i < cells; ++i)
                if (sent[std::size_t(i)]) flux.push_back(first + 4 + 8LL * i);
            whole.writeFlux(0, start, end, int(flux.size()), flux.data(), rev);
            bool ok = true;
            std::size_t next = 0;
            for (int64_t at = start; at < end;) {
                const int64_t to = std::min<int64_t>(end, at + 1 + below(600));
                std::vector<int64_t> part;
                while (next < flux.size() && flux[next] < to) part.push_back(flux[next++]);
                sliced.writeFlux(0, at, to, int(part.size()), part.data(), rev);
                restored.writeFlux(0, at, to, int(part.size()), part.data(), rev);
                std::vector<uint8_t> session;
                restored.appendWriteFraming(session);
                restored.resetWriteFraming();
                ok &= restored.loadWriteFraming(session.data(), session.size());
                at = to;
            }
            for (int i = 0; i < turn; ++i)
                ok &= whole.bitAt(0, i) == sliced.bitAt(0, i) && whole.bitAt(0, i) == restored.bitAt(0, i);
            // The burst's place on the turn, to a cell or two of its angle.
            const int guess = int((flux[0] - rev) % period * turn / period);
            bool placed = false;
            for (int d = -2; d <= 2 && !placed; ++d) {
                placed = true;
                for (int i = std::max(0, cells - turn); i < cells && placed; ++i)
                    placed = whole.bitAt(0, (guess + d + i + turn) % turn) == sent[std::size_t(i)];
            }
            // Erase current that starts inside a cell leaves that cell's old 1.
            const int64_t angle = (start - rev) % period;
            if (cell == 32 && cells < turn && period == turn * 8 && angle % 8 != 0)
                ok &= whole.bitAt(0, int(angle / 8)) == 1;
            if (!ok || !placed) ++bad;
        }
    std::printf("%s sliced bursts: %d damaged\n", bad ? "FAIL" : "OK  ", bad);
    return bad;
}
}  // namespace

int main()
{
    const auto dir = pom2test::tempDir() / "pom2_woz_write_cells";
    fs::create_directories(dir);
    std::vector<std::string> sequencers{ "" };
    for (const char* p : { "../roms/diskii_p6.rom", "roms/diskii_p6.rom", "../../roms/diskii_p6.rom" })
        if (fs::exists(p)) { sequencers.push_back(p); break; }

    int failures = slicedBursts(dir);
    const auto check = [&](unsigned cell, const std::string& p6, int flushes) {
        const Bytes blank = blankWoz(cell);
        const std::string path = (dir / ("c" + std::to_string(cell) + ".woz")).string();
        const int runs = flushes ? flushes : 8;
        int bad = 0;
        for (int i = 0; i < runs; ++i) {
            { std::ofstream f(path, std::ios::binary);
              f.write(reinterpret_cast<const char*>(blank.data()), std::streamsize(blank.size())); }
            if (!roundTrip(path, cell, p6, flushes ? 20 + i : -1, i % 8)) ++bad;
        }
        std::printf("%s cell %u, %s, %s: %d of %d bursts damaged\n", bad ? "FAIL" : "OK  ", cell,
                    p6.empty() ? "own sequencer" : "P6", flushes ? "one flush" : "no flush", bad, runs);
        failures += bad;
    };
    for (const auto& p6 : sequencers) {
        for (unsigned cell : { 30u, 32u, 33u, 34u, 36u }) check(cell, p6, 0);
        check(32, p6, 24);
        check(33, p6, 24);
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
    return failures ? 1 : 0;
}
