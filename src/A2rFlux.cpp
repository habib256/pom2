// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later

#include "A2rFlux.h"
#include "WozFluxPhase.h"
#include "WozLimits.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>
#include <optional>
#include <utility>

namespace pom2::a2r {
namespace {

constexpr uint8_t kTail[4] = {0xFF, 0x0A, 0x0D, 0x0A};
constexpr int kQuarterTracks = 160;
constexpr std::size_t kWozTrackDataStart = 1536;
// [B] WOZ 2.1, INFO +46: "A FLUX chunk always occupies its own
// block": it starts on one. Its length is the map's 160 bytes, as [D] MAME
// as_dsk.cpp save_tracks @ mame0289 writes and wozardry 2.2.0 requires (it
// refuses any other).
constexpr std::size_t kFluxChunkSize = 8 + kQuarterTracks;
constexpr uint8_t kWozCellQuarters = 32;
constexpr uint64_t kWozTickPs = 125000;             // [B] WOZ 2.1: 125 ns ticks
constexpr uint64_t kA2r2TickPs = 125000;            // [B] A2R 2: "a single tick is 125 nanoseconds"
constexpr uint64_t kNominalRevolutionPs = 200000000000ull;   // 300 RPM

enum CaptureType : uint8_t { kTiming = 1, kBits = 2, kXTiming = 3 };

uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t rd32(const uint8_t* p)
{
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

// One capture of one quarter track: its transitions as absolute times.
struct Capture {
    int qt = -1;
    uint8_t type = 0;
    bool solved = false;              // A2R 3 SLVD: already one revolution
    uint8_t mirrorOut = 0, mirrorIn = 0;  // SLVD: same flux this many locations down / up
    uint64_t loopHintPs = 0;          // 0 = none
    uint64_t indexPs = 0;             // an index signal, from the capture start (0: it starts on one)
    bool offTurnIndex = false;        // index signals, but none gives a turn
    std::optional<uint64_t> solvedIndexPs;
    std::vector<uint64_t> timesPs;    // each flux transition, from the capture start
    uint64_t endPs = 0;               // duration of the entire recorded stream
};

// [B] Both formats: a byte per transition, the ticks since the previous
// one; 255 adds 255 and continues.
bool decodeFlux(const uint8_t* data, std::size_t size, uint64_t psPerTick, Capture& cap,
                std::string& error)
{
    // Keep headroom for the repeated revolutions and matching windows.
    const uint64_t maxTicks = std::numeric_limits<uint64_t>::max() / 4 / psPerTick;
    uint64_t ticks = 0;
    for (std::size_t i = 0; i < size; ++i) {
        if (data[i] > maxTicks - ticks) {
            error = "A2R capture duration exceeds the supported range";
            return false;
        }
        ticks += data[i];
        if (data[i] == 255) continue;
        const uint64_t time = ticks * psPerTick;
        if (cap.timesPs.empty() || cap.timesPs.back() != time) cap.timesPs.push_back(time);
    }
    cap.endPs = ticks * psPerTick;
    return true;
}

// Where the flux from transition a repeats best, `reach` either side of
// `target`: 512 intervals compared. 0 = nothing to compare.
constexpr std::size_t kWindow = 512;
std::size_t bestWindow(const std::vector<uint64_t>& t, std::size_t a, uint64_t target,
                       uint64_t reach, bool indexed, uint64_t& best)
{
    const std::size_t n = t.size();
    const uint64_t lo = target - reach, hi = target + reach;
    auto delta = [&](std::size_t i) { return t[i + 1] - t[i]; };
    best = std::numeric_limits<uint64_t>::max();
    uint64_t closest = std::numeric_limits<uint64_t>::max();
    std::size_t bestAt = 0;
    for (std::size_t j = std::lower_bound(t.begin(), t.end(), lo) - t.begin(); j < n && t[j] <= hi; ++j) {
        if (j + kWindow >= n) break;
        const uint64_t distance = t[j] > target ? t[j] - target : target - t[j];
        // Prefer the measured period when two windows match equally well.
        const bool closer = indexed && distance < closest;
        uint64_t score = 0;
        bool worse = false;
        for (std::size_t k = 0; k < kWindow; ++k) {
            const auto left = delta(a + k), right = delta(j + k);
            const auto difference = left >= right ? left - right : right - left;
            if (difference > best - score || (!closer && difference == best - score)) {
                worse = true;
                break;
            }
            score += difference;
        }
        if (!worse && (score < best || (closer && score == best))) {
            best = score;
            bestAt = j;
            closest = distance;
        }
    }
    return bestAt;
}

// Whether the flux leaves a lone index signal as the turn: false when it
// repeats clearly better near 200 ms than within 2 % of that signal.
bool fluxAllowsTurn(const Capture& cap, uint64_t turn)
{
    const auto& t = cap.timesPs;
    if (t.empty()) return true;
    const auto a = static_cast<std::size_t>(
        std::lower_bound(t.begin(), t.end(), t.front() + 1000000000ull) - t.begin());
    if (t.size() < kWindow * 4 || a + kWindow >= t.size()) return true;
    uint64_t own = 0, nominal = 0;
    if (!bestWindow(t, a, t[a] + turn, turn / 50, true, own) ||
        !bestWindow(t, a, t[a] + kNominalRevolutionPs, kNominalRevolutionPs / 25, true, nominal)) return true;
    return nominal >= own / 2;
}

// The turn an A2R 3 raw capture's index signals give, and where the index is.
// [B] A2R 3 reference, RWCP: "loop_time = capture.indexSignals[
//     info.hardSectorCount]", for a capture an index signal started, which
//     "do[es] not include this signal in the Array". Started elsewhere, that
//     entry is the wait for the first signal: the turn is then the distance
//     between two signals hardSectorCount + 1 apart.
//     A 1.25-turn capture has one signal, "around 200ms": the turn, unless
//     the flux says otherwise (fluxAllowsTurn).
// [F] The tolerances are POM2's (a drive within 20 % of 300 rpm): a capture
//     started within 2 % of a turn of the index cannot be told from one started
//     on it. Settled by: a real capture that starts off the index.
void turnFromIndex(const std::vector<uint64_t>& signals, std::size_t hardSectors, Capture& cap)
{
    if (signals.size() <= hardSectors) return;
    const auto near = [](uint64_t a, uint64_t b, uint64_t part) { return (a > b ? a - b : b - a) <= b / part; };
    const uint64_t first = signals[hardSectors];
    uint64_t turn = 0, at = 0;
    for (std::size_t k = 0; !turn && k + hardSectors + 1 < signals.size(); ++k) {
        const uint64_t from = signals[k], to = signals[k + hardSectors + 1];
        if (to > from && to <= cap.endPs && near(to - from, kNominalRevolutionPs, 5)) { turn = to - from; at = from; }
    }
    const bool firstIsTurn = near(first, kNominalRevolutionPs, 25);
    if (turn && near(first, turn, 50)) {
        cap.loopHintPs = first;
    } else if (turn && !(firstIsTurn && !near(turn, kNominalRevolutionPs, 25))) {
        cap.loopHintPs = turn;
        cap.indexPs = at;
    } else if ((firstIsTurn || (first <= cap.endPs && near(first, kNominalRevolutionPs, 5))) &&
               fluxAllowsTurn(cap, first)) {
        cap.loopHintPs = first;
    } else {
        cap.offTurnIndex = true;   // looped as if it had no index signal
    }
}

uint32_t crc32(const uint8_t* data, std::size_t size)
{
    // [B] WOZ 2 reference, Appendix A: the standard CRC-32 (reflected,
    //     polynomial $EDB88320), as zlib computes it.
    uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

// Select [a, b) for one revolution, starting at transition a. For captures
// with an index, the closing time may lie between transitions.
bool chooseLoop(const Capture& cap, std::size_t& a, std::size_t& b, bool& refined, bool indexed)
{
    const auto& t = cap.timesPs;
    const std::size_t n = t.size();
    // Start 1 ms in: the head may still be settling at the capture start.
    a = std::lower_bound(t.begin(), t.end(), t.front() + 1000000000ull) - t.begin();
    auto atIndex = [&] {
        if (!indexed) return false;
        const auto period = cap.loopHintPs;
        const bool overlap = a < n && t[a] < period && t[a] <= cap.endPs - period;
        if (!overlap) a = 0;
        const auto end = overlap ? t[a] + period : period;
        b = std::lower_bound(t.begin() + a, t.end(), end) - t.begin();
        return b > a;
    };
    if (n < kWindow * 4 || a + kWindow >= n) return atIndex();
    const uint64_t hint = cap.loopHintPs && cap.loopHintPs <= cap.endPs
        ? cap.loopHintPs : kNominalRevolutionPs;
    const uint64_t target = t[a] + hint;
    uint64_t score = 0;
    const std::size_t bestAt = bestWindow(t, a, target, hint / 25, indexed, score);
    if (bestAt) {
        b = bestAt;
        refined = true;
        return true;
    }
    if (indexed) return atIndex();
    // Too short to compare: take the hint as it is.
    b = std::lower_bound(t.begin(), t.end(), target) - t.begin();
    refined = false;
    return b < n && b > a;
}

// Value + 1 of each 6-and-2 (or 5-and-3) disk nibble, 0 for the others.
// [B] Beneath Apple DOS ch. 3: bit 7 set, two adjacent 1s below it at 6-and-2,
//     at most one pair of adjacent 0s (6-and-2) or none (5-and-3), $AA and $D5
//     reserved; the values follow in ascending order. The two tables that rule
//     gives are RWTS's own, 64 and 32 entries.
std::array<uint8_t, 256> nibbleValues(bool sixAndTwo)
{
    std::array<uint8_t, 256> v{};
    uint8_t next = 1;
    for (int n = 0x80; n < 0x100; ++n) {
        if (n == 0xAA || n == 0xD5) continue;
        int zeroPairs = 0, onePairs = 0;
        for (int b = 0; b < 7; ++b) {
            const int pair = (n >> b) & 3;
            if (pair == 0) ++zeroPairs;
            if (pair == 3 && b < 6) ++onePairs;
        }
        if (sixAndTwo ? (zeroPairs <= 1 && onePairs > 0) : zeroPairs == 0)
            v[static_cast<std::size_t>(n)] = next++;
    }
    return v;
}

// What a revolution says when a controller reads it.
struct SectorRead {
    uint32_t address = 0;    // volume / track / sector / address prologue
    bool ambiguous = false;
    uint64_t start = 0;      // last transition of the data prologue, relative to the loop
    uint64_t length = 0;     // up to the last transition of the data epilogue
    std::vector<uint8_t> data;   // GCR bytes including checksum, when valid
};

struct Readable {
    int good = 0;    // sectors whose address and data fields both check
    int bad = 0;     // address fields with neither
    std::array<SectorRead, 32> sectors;   // 16 DOS 3.3 slots, then 13 DOS 3.2 slots
};

// The standard sectors of transitions [a, b) read as a loop, 16 or 13 a track.
Readable readRevolution(const std::vector<uint64_t>& t, std::size_t a, std::size_t b,
                        uint64_t closingTime, int qt)
{
    static const std::array<uint8_t, 256> six = nibbleValues(true), five = nibbleValues(false);
    Readable out;
    if (b <= a + 1) return out;
    // Three turns: one to lock on, one that is counted, the rest for a sector
    // that crosses the seam. [F] The separator (2 % of each error into the
    // cell, 60 % into the phase) is POM2's, not the P6's; it reads every
    // sector of the captures tried. It only ranks captures of one track.
    std::vector<uint8_t> nibbles;
    std::vector<uint64_t> nibbleTimes;
    std::array<std::size_t, 4> turnAt{};
    const uint64_t period = closingTime - t[a];
    if (!period || period > std::numeric_limits<uint64_t>::max() / 3) return out;
    double cell = 4.0e6, phase = 0;      // ps
    uint32_t reg = 0;
    for (std::size_t turn = 0; turn < 3; ++turn) {
        turnAt[turn] = nibbles.size();
        for (std::size_t i = a; i < b; ++i) {
            const uint64_t next = i + 1 == b ? closingTime : t[i + 1];
            const double dt = static_cast<double>(next - t[i]) + phase;
            const int cells = static_cast<int>(std::clamp(dt / cell + 0.5, 1.0, 64.0));
            const double err = dt - cells * cell;
            // A long gap says nothing about the speed.
            if (cells <= 8) cell = std::clamp(cell + err * 0.02, 3.6e6, 4.4e6);
            phase = cells <= 8 ? err * 0.6 : 0;
            for (int c = 1; c <= cells; ++c) {
                reg = (reg << 1) | (c == cells ? 1u : 0u);
                if (reg & 0x80u) {
                    nibbles.push_back(static_cast<uint8_t>(reg));
                    if (qt % 4 == 0) nibbleTimes.push_back(turn * period + (next - t[a]));
                    reg = 0;
                }
            }
        }
    }
    const std::size_t n = nibbles.size();
    auto at = [&](std::size_t i) -> uint8_t { return i < n ? nibbles[i] : uint8_t{0}; };
    auto fourAndFour = [&](std::size_t i) { return static_cast<uint8_t>(((at(i) << 1) | 1) & at(i + 1)); };
    for (std::size_t i = turnAt[1]; i < turnAt[2]; ++i) {
        if (at(i) != 0xD5 || at(i + 1) != 0xAA || (at(i + 2) != 0x96 && at(i + 2) != 0xB5)) continue;
        const bool sixteen = at(i + 2) == 0x96;
        const uint8_t volume = fourAndFour(i + 3), track = fourAndFour(i + 5);
        const uint8_t sector = fourAndFour(i + 7);
        const bool addressOk = (volume ^ track ^ sector ^ fourAndFour(i + 9)) == 0;
        std::size_t d = i + 11;
        const std::size_t limit = d + 48;        // RWTS looks 32 nibbles past the header
        while (d < limit && !(at(d) == 0xD5 && at(d + 1) == 0xAA && at(d + 2) == 0xAD)) ++d;
        bool ok = addressOk && d < limit;
        uint8_t sum = 0;
        const auto& values = sixteen ? six : five;
        const std::size_t count = sixteen ? 343 : 411;
        for (std::size_t k = 0; ok && k < count; ++k) {
            const uint8_t v = values[at(d + 3 + k)];
            ok = v != 0;
            sum ^= static_cast<uint8_t>(v - 1);
        }
        const bool valid = ok && sum == 0;
        if (valid) ++out.good;
        else ++out.bad;

        if (!addressOk || qt % 4 || track != qt / 4 || sector >= (sixteen ? 16 : 13)) continue;
        if (i + 13 >= n) continue;
        const auto addressBytes = nibbles.begin() + i + 3;
        if (!std::all_of(addressBytes, addressBytes + 8,
                [](uint8_t v) { return (v & 0xAA) == 0xAA; })) continue;
        auto& field = out.sectors[sector + (sixteen ? 0 : 16)];
        if (field.address) {
            field.ambiguous = true;
            continue;
        }
        field.address = (uint32_t(volume) << 24) | (uint32_t(track) << 16) |
            (uint32_t(sector) << 8) | at(i + 2);
        std::size_t end = d + 3 + count;
        const auto epilogue = [&](std::size_t p) {
            return at(p) == 0xDE && at(p + 1) == 0xAA && at(p + 2) == 0xEB;
        };
        // A missing transition can knock the nibble count off by one even
        // when the epilogue is readable. Require a unique nearby match.
        if (!valid && d < limit) {
            std::size_t match = n;
            for (std::size_t p = end - 2; p <= end + 2; ++p) {
                if (!epilogue(p)) continue;
                if (match != n) { match = n; break; }
                match = p;
            }
            end = match;
        }
        // A plausible prologue inside this field makes its true extent ambiguous.
        bool nested = false;
        for (std::size_t p = i + 14; d < limit && end < n && p < end; ++p) {
            if (p != d && at(p) == 0xD5 && at(p + 1) == 0xAA) { nested = true; break; }
        }
        // The address tail's first two bytes are what DOS RWTS checks.
        // On real captures the third byte can merge with the sync gap.
        if (d < limit && at(i + 11) == 0xDE && at(i + 12) == 0xAA &&
            epilogue(end) && !nested) {
            field.start = nibbleTimes[d + 2] % period;
            const uint64_t length = nibbleTimes[end + 2] - nibbleTimes[d + 2];
            // 6-and-2 fields take about 11 ms and 5-and-3 about 13 ms.
            if (length <= 20'000'000'000ull) {
                field.length = length;
                if (valid) field.data.assign(nibbles.begin() + d + 3, nibbles.begin() + end);
            }
        }
    }
    return out;
}

struct Loop {
    const Capture* cap = nullptr;
    std::size_t a = 0, b = 0;
    uint64_t period = 0;
    bool refined = false, indexed = false;
    Readable read;
};

const SectorRead* findSector(const Readable& read, uint32_t address, bool& ambiguous)
{
    const auto slot = ((address >> 8) & 0xFF) + ((address & 0xFF) == 0x96 ? 0 : 16);
    const auto& field = read.sectors[slot];
    ambiguous = field.ambiguous;
    return !ambiguous && field.address == address ? &field : nullptr;
}

uint64_t distanceOnTrack(uint64_t origin, uint64_t at, uint64_t period)
{
    return at >= origin ? at - origin : period - (origin - at);
}

bool alignedFields(const Loop& base, const SectorRead& field,
                   const Loop& neighbor, const SectorRead& candidate)
{
    const auto angle = [](const Loop& pass, uint64_t offset) {
        const uint64_t index = pass.period - pass.cap->indexPs % pass.period;
        return double((pass.cap->timesPs[pass.a] + offset + index) % pass.period) / double(pass.period);
    };
    const double gap = std::abs(angle(base, field.start) - angle(neighbor, candidate.start));
    // Both captures use the same physical index. Allow for drive speed
    // variation, within a fraction of the spacing between standard sectors.
    return std::min(gap, 1.0 - gap) <= 0.01;
}

// Copy only a checksum-verified data field between its two marks. The
// original address, flux outside the field and the track's index stay put.
int repairSectors(const Loop& base, const std::vector<Loop>& passes, int qt,
                  std::vector<uint64_t>& flux)
{
    const auto& original = base.cap->timesPs;
    const uint64_t origin = original[base.a];
    std::vector<const SectorRead*> repairs;
    for (const auto& bad : base.read.sectors) {
        if (!bad.data.empty() || !bad.length || bad.length >= base.period) continue;
        bool ambiguous = false;
        if (findSector(base.read, bad.address, ambiguous) != &bad) continue;
        const Loop* donor = nullptr;
        const SectorRead* good = nullptr;
        const SectorRead* agreed = nullptr;
        for (const auto& pass : passes) {
            const bool neighbor = pass.cap->qt != qt;
            if (neighbor && donor && donor->cap->qt == qt) break;
            const auto* candidate = findSector(pass.read, bad.address, ambiguous);
            if (ambiguous) break;
            if (!candidate || candidate->data.empty()) continue;
            if (neighbor && !alignedFields(base, bad, pass, *candidate)) continue;
            if (agreed && agreed->data != candidate->data) { ambiguous = true; break; }
            agreed = candidate;
            // Same marks and byte count, allowing the drive's speed to vary.
            const double scale = double(bad.length) / double(candidate->length);
            if (!donor && candidate->length < pass.period && scale >= 0.96 && scale <= 1.04) {
                donor = &pass;
                good = candidate;
            }
        }
        if (ambiguous || !good) continue;

        if (flux.empty()) {
            flux.assign(original.begin() + base.a, original.begin() + base.b);
            for (auto& tick : flux) tick -= origin;
        }
        flux.erase(std::remove_if(flux.begin(), flux.end(), [&](uint64_t tick) {
            const auto offset = distanceOnTrack(bad.start, tick, base.period);
            return offset > 0 && offset < bad.length;
        }), flux.end());
        const auto& source = donor->cap->timesPs;
        for (std::size_t i = donor->a; i < donor->b; ++i) {
            const auto offset = distanceOnTrack(good->start, source[i] - source[donor->a], donor->period);
            if (offset == 0 || offset >= good->length) continue;
            const auto scaled = static_cast<uint64_t>(std::llround(
                static_cast<long double>(offset) * bad.length / good->length));
            flux.push_back((bad.start + scaled) % base.period);
        }
        repairs.push_back(good);
    }
    if (repairs.empty()) return 0;
    std::sort(flux.begin(), flux.end());
    flux.erase(std::unique(flux.begin(), flux.end()), flux.end());

    // Read the merged track again before committing it. A speed change at a
    // splice can lose framing, even if the donor decoded cleanly on its own.
    const auto checked = readRevolution(flux, 0, flux.size(), flux.front() + base.period, qt);
    auto stillReads = [&](const SectorRead& expected) {
        bool ambiguous = false;
        const auto* actual = findSector(checked, expected.address, ambiguous);
        return actual && actual->data == expected.data;
    };
    if (checked.good < base.read.good + static_cast<int>(repairs.size()) ||
        !std::all_of(repairs.begin(), repairs.end(), [&](const auto* field) { return stillReads(*field); }))
        return 0;
    for (const auto& field : base.read.sectors) {
        bool ambiguous = false;
        if (!field.data.empty() && findSector(base.read, field.address, ambiguous) && !stillReads(field)) return 0;
    }
    return static_cast<int>(repairs.size());
}

// Transitions [a, b) as WOZ flux bytes, in 125 ns ticks rounded on the
// running time so no error accumulates; two transitions closer than half a
// tick become one.
// Empty, and `tooLong`, when they need more than a track holds (DiskImage's
// limit for a WOZ).
uint64_t wozTicks(uint64_t ps) { return ps / kWozTickPs + (ps % kWozTickPs >= kWozTickPs / 2); }

uint32_t seamPhase(uint64_t origin, uint64_t index, uint64_t period)
{
    const uint64_t ticks = wozTicks(period);
    if (ticks == 0 || ticks >= wozphase::kUnknown) return wozphase::kUnknown;
    origin %= period;
    index %= period;
    const uint64_t distance = origin >= index ? origin - index : period - (index - origin);
    return static_cast<uint32_t>(wozTicks(distance) % ticks);
}

std::vector<uint8_t> encodeWoz(const std::vector<uint64_t>& t, std::size_t a, std::size_t b, uint64_t originPs,
                               bool& tooLong, uint64_t closingPeriodPs = 0)
{
    std::vector<uint8_t> out;
    uint64_t previous = 0;
    auto append = [&](uint64_t elapsedPs) {
        const uint64_t tick = wozTicks(elapsedPs);
        if (tick <= previous) return true;
        uint64_t v = tick - previous;
        previous = tick;
        // A byte holds 255 ticks: one huge interval of a damaged or crafted
        // file (the resolution is the file's own) made gigabytes of them.
        if (v / 255 + 1 > wozlimits::kMaxFluxTrackBytes - out.size()) {
            tooLong = true;
            return false;
        }
        while (v >= 255) { out.push_back(255); v -= 255; }
        out.push_back(static_cast<uint8_t>(v));
        return true;
    };
    for (std::size_t i = a; i < b; ++i)
        if (!append(t[i] - originPs)) return {};
    if (closingPeriodPs && !append(closingPeriodPs)) return {};
    return out;
}

bool parseA2r2(const std::vector<uint8_t>& f, std::vector<Capture>& caps, uint8_t& diskType,
               bool& protect, bool& synchronized, std::string& error)
{
    std::size_t p = 8;
    while (p + 8 <= f.size()) {
        const uint8_t* id = f.data() + p;
        const uint32_t size = rd32(f.data() + p + 4);
        const std::size_t data = p + 8;
        if (size > f.size() - data) { error = "A2R chunk runs past the end of the file"; return false; }
        if (std::memcmp(id, "INFO", 4) == 0 && size >= 36) {
            diskType = f[data + 33];
            protect = f[data + 34] == 1;
            synchronized = f[data + 35] == 1;
        } else if (std::memcmp(id, "STRM", 4) == 0) {
            std::size_t q = data;
            const std::size_t end = data + size;
            while (q < end && f[q] != 0xFF) {
                if (q + 10 > end) { error = "A2R STRM capture truncated"; return false; }
                Capture cap;
                cap.qt = f[q];
                cap.type = f[q + 1];
                const uint32_t length = rd32(f.data() + q + 2);
                cap.loopHintPs = uint64_t(rd32(f.data() + q + 6)) * kA2r2TickPs;
                q += 10;
                if (length > end - q) { error = "A2R STRM capture truncated"; return false; }
                if (cap.qt < kQuarterTracks && (cap.type == kTiming || cap.type == kXTiming)) {
                    if (!decodeFlux(f.data() + q, length, kA2r2TickPs, cap, error)) return false;
                    caps.push_back(std::move(cap));
                }
                q += length;
            }
        }
        p = data + size;
    }
    return true;
}

bool parseA2r3(const std::vector<uint8_t>& f, std::vector<Capture>& caps, uint8_t& driveType,
               bool& protect, bool& synchronized, uint8_t& hardSectors, std::string& error)
{
    std::size_t p = 8;
    while (p + 8 <= f.size()) {
        const uint8_t* id = f.data() + p;
        const uint32_t size = rd32(f.data() + p + 4);
        const std::size_t data = p + 8;
        if (size > f.size() - data) { error = "A2R chunk runs past the end of the file"; return false; }
        const std::size_t end = data + size;
        if (std::memcmp(id, "INFO", 4) == 0 && size >= 37) {
            driveType = f[data + 33];
            protect = f[data + 34] == 1;
            synchronized = f[data + 35] == 1;
            hardSectors = f[data + 36];
        } else if ((std::memcmp(id, "RWCP", 4) == 0 || std::memcmp(id, "SLVD", 4) == 0) && size >= 16) {
            const bool solved = id[0] == 'S';
            const uint64_t psPerTick = rd32(f.data() + data + 1);
            if (psPerTick == 0) { error = "A2R capture resolution is zero"; return false; }
            std::size_t q = data + 16;
            while (q < end && f[q] != 'X') {
                Capture cap;
                cap.solved = solved;
                std::size_t indexAt = 0;
                unsigned indexCount = 0;
                if (!solved) {
                    // [B] RWCP entry: 'C', type, u16 location, N, N x u32 index, u32 size.
                    if (q + 5 > end || f[q] != 'C') { error = "A2R RWCP capture damaged"; return false; }
                    cap.type = f[q + 1];
                    cap.qt = rd16(f.data() + q + 2);
                    indexCount = f[q + 4];
                    indexAt = q + 5;
                    q = indexAt + 4u * indexCount;
                } else {
                    // [B] SLVD entry: 'T', u16 location, 2 mirror bytes, 6 reserved, N, N x u32.
                    if (q + 12 > end || f[q] != 'T') { error = "A2R SLVD track damaged"; return false; }
                    cap.type = kTiming;
                    cap.qt = rd16(f.data() + q + 1);
                    cap.mirrorOut = f[q + 3];
                    cap.mirrorIn = f[q + 4];
                    indexCount = f[q + 11];
                    indexAt = q + 12;
                    q = indexAt + 4u * indexCount;
                }
                if (q + 4 > end) { error = "A2R capture truncated"; return false; }
                const uint32_t length = rd32(f.data() + q);
                q += 4;
                if (length > end - q) { error = "A2R capture truncated"; return false; }
                // [B] "loop_time = capture.indexSignals[info.hardSectorCount]".
                if (solved && indexCount && hardSectors == 0)
                    cap.solvedIndexPs = uint64_t(rd32(f.data() + indexAt)) * psPerTick;
                if (cap.qt < kQuarterTracks && (cap.type == kTiming || cap.type == kXTiming)) {
                    if (!decodeFlux(f.data() + q, length, psPerTick, cap, error)) return false;
                    if (!solved) {
                        std::vector<uint64_t> signals(indexCount);
                        for (unsigned i = 0; i < indexCount; ++i)
                            signals[i] = uint64_t(rd32(f.data() + indexAt + 4u * i)) * psPerTick;
                        turnFromIndex(signals, hardSectors, cap);
                    }
                    caps.push_back(std::move(cap));
                }
                q += length;
            }
        }
        p = data + size;
    }
    return true;
}

} // namespace

bool looksLikeA2r(const std::vector<uint8_t>& f)
{
    return f.size() >= 16 && f[0] == 'A' && f[1] == '2' && f[2] == 'R' && (f[3] == '2' || f[3] == '3')
        && std::memcmp(f.data() + 4, kTail, 4) == 0;
}

bool toWoz(const std::vector<uint8_t>& f, std::vector<uint8_t>& woz, std::string& note, std::string& error)
{
    if (!looksLikeA2r(f)) { error = "not an A2R 2 or A2R 3 flux capture"; return false; }
    const int version = f[3] - '0';
    std::vector<Capture> caps;
    uint8_t type = 0, hardSectors = 0;
    bool protect = false, synchronized = false;
    if (version == 2) {
        if (!parseA2r2(f, caps, type, protect, synchronized, error)) return false;
        if (type != 1) { error = "this A2R is a 3.5-inch capture; POM2 converts 5.25-inch ones"; return false; }
    } else {
        if (!parseA2r3(f, caps, type, protect, synchronized, hardSectors, error)) return false;
        if (type != 1) {
            error = "this A2R is not an Apple 5.25-inch capture (drive type " + std::to_string(type) + ")";
            return false;
        }
    }

    // One capture a quarter track: a solved one, else the longest timing —
    // unless that one has a sector that does not check and another capture
    // reads better (2026-12-12). [A] Accolade's Comics (archive.org
    // `A2CAN_0-E`, A2R 2, five captures a track): the longest of track 3 has
    // one damaged sector the four others read, and the disk did not boot.
    // If even the best pass has damaged standard fields, compare the others
    // for a valid copy of each field before encoding that revolution.
    std::array<std::vector<const Capture*>, kQuarterTracks> byTrack;
    for (const auto& cap : caps)
        if (cap.qt >= 0 && cap.qt < kQuarterTracks && !cap.timesPs.empty())
            byTrack[static_cast<std::size_t>(cap.qt)].push_back(&cap);

    std::array<std::vector<uint8_t>, kQuarterTracks> tracks;
    std::array<uint32_t, kQuarterTracks> phases;
    phases.fill(wozphase::kUnknown);
    int solved = 0, refined = 0, hinted = 0, cleaner = 0, repaired = 0, indexedTracks = 0, offTurn = 0;
    bool tooLong = false;
    std::size_t fileBytes = kWozTrackDataStart + kFluxChunkSize;
    auto encodeTrack = [&](std::size_t qt, const std::vector<uint64_t>& times,
                           std::size_t a, std::size_t b, uint64_t origin, uint64_t period = 0) {
        tracks[qt] = encodeWoz(times, a, b, origin, tooLong, period);
        fileBytes += (tracks[qt].size() + 511) / 512 * 512;
        if (!tracks[qt].empty() && phases[qt] != wozphase::kUnknown) {
            if (indexedTracks == 0) fileBytes += 8 + wozphase::kSize;
            ++indexedTracks;
        }
    };
    const bool preservePhase = synchronized && hardSectors == 0;
    const auto indexedRaw = [&](const Capture* cap) {
        return preservePhase && !cap->solved && cap->loopHintPs && cap->loopHintPs <= cap->endPs;
    };
    const auto readPass = [&](const Capture* cap, int qt, bool indexed, Loop& loop) {
        loop.cap = cap;
        loop.indexed = indexed;
        if (!chooseLoop(*cap, loop.a, loop.b, loop.refined, loop.indexed)) return false;
        const auto& times = cap->timesPs;
        const uint64_t closing = indexed && !loop.refined ? times[loop.a] + cap->loopHintPs : times[loop.b];
        loop.period = closing - times[loop.a];
        loop.read = readRevolution(times, loop.a, loop.b, closing, qt);
        return true;
    };
    for (std::size_t qt = 0; qt < byTrack.size() && !tooLong && fileBytes <= wozlimits::kMaxFileBytes; ++qt) {
        auto& list = byTrack[qt];
        if (list.empty()) continue;
        const auto slvd = std::find_if(list.begin(), list.end(), [](const Capture* c) { return c->solved; });
        const Capture* solvedCapture = slvd != list.end() ? *slvd : nullptr;
        const bool indexedSolved = preservePhase && solvedCapture && solvedCapture->solvedIndexPs &&
            solvedCapture->endPs && *solvedCapture->solvedIndexPs <= solvedCapture->endPs;
        const auto useSolved = [&](const Capture& cap) {
            if (indexedSolved) {
                const uint64_t origin = cap.timesPs.front();
                phases[qt] = seamPhase(origin, *cap.solvedIndexPs, cap.endPs);
                encodeTrack(qt, cap.timesPs, 1, cap.timesPs.size(), origin, cap.endPs);
            } else {
                encodeTrack(qt, cap.timesPs, 0, cap.timesPs.size(), 0);
            }
            ++solved;
        };
        if (solvedCapture && (indexedSolved || std::none_of(list.begin(), list.end(), indexedRaw))) {
            useSolved(*solvedCapture);
            continue;
        }
        std::stable_sort(list.begin(), list.end(), [](const Capture* x, const Capture* y) {
            return x->timesPs.size() > y->timesPs.size();
        });
        std::vector<Loop> passes;
        std::size_t bestAt = 0;
        bool replaced = false;
        for (const Capture* cap : list) {
            Loop l;
            const bool indexed = indexedRaw(cap);
            if (cap->solved || (solvedCapture && !indexed) || !readPass(cap, static_cast<int>(qt), indexed, l))
                continue;
            if (!passes.empty()) {
                const auto& best = passes[bestAt];
                const bool betterRead = l.read.good > best.read.good ||
                    (l.read.good == best.read.good && l.read.bad < best.read.bad);
                const bool betterIndex = l.read.good == best.read.good && l.read.bad == best.read.bad &&
                    l.indexed && !best.indexed;
                if (betterRead || betterIndex) {
                    bestAt = passes.size();
                    replaced |= betterRead;
                }
            }
            passes.push_back(std::move(l));
            if (!preservePhase && passes[bestAt].read.bad == 0 && passes[bestAt].read.good >= 16) break;
        }
        if (passes.empty()) {
            if (solvedCapture) useSolved(*solvedCapture);
            continue;
        }
        if (replaced) ++cleaner;
        std::vector<uint64_t> repairedFlux;
        int recovered = 0;
        if (passes[bestAt].read.bad) {
            // XTiming can hold several turns in one record. Extra turns only
            // act as donors, and only when their full duration was captured.
            const auto firstTurns = passes.size();
            for (std::size_t i = 0; i < firstTurns; ++i) {
                const auto* cap = passes[i].cap;
                const auto period = passes[i].period;
                const auto& times = cap->timesPs;
                if (period < 160'000'000'000) continue;      // no drive turns in under 160 ms
                for (std::size_t a = passes[i].b; a < times.size() && period <= cap->endPs - times[a];) {
                    const uint64_t end = times[a] + period;
                    const auto b = static_cast<std::size_t>(
                        std::lower_bound(times.begin() + a + 1, times.end(), end) - times.begin());
                    passes.push_back({cap, a, b, period, false, false,
                        readRevolution(times, a, b, end, static_cast<int>(qt))});
                    a = b;
                }
            }
            recovered = repairSectors(passes[bestAt], passes, static_cast<int>(qt), repairedFlux);
            if (qt % 4 == 0 && passes[bestAt].indexed && recovered < passes[bestAt].read.bad) {
                // A drive can read the same sector more cleanly a quarter
                // track off centre. Use only its matching data field, and
                // only when the two indexed captures agree on its location.
                const auto ownPasses = passes.size();
                for (int neighbor : {static_cast<int>(qt) - 1, static_cast<int>(qt) + 1}) {
                    if (neighbor < 0 || neighbor >= static_cast<int>(byTrack.size())) continue;
                    for (const auto* cap : byTrack[neighbor]) {
                        Loop donor;
                        if (indexedRaw(cap) && readPass(cap, static_cast<int>(qt), true, donor))
                            passes.push_back(std::move(donor));
                    }
                }
                if (passes.size() > ownPasses) {
                    std::vector<uint64_t> withNeighbors;
                    const int merged = repairSectors(passes[bestAt], passes, static_cast<int>(qt), withNeighbors);
                    if (merged > recovered) {
                        repairedFlux = std::move(withNeighbors);
                        recovered = merged;
                    }
                }
            }
        }
        const auto& best = passes[bestAt];
        // Encode from just after transition a, and close on a one turn later.
        const auto& times = best.cap->timesPs;
        const uint64_t origin = times[best.a];
        if (best.indexed) {
            phases[qt] = seamPhase(origin, best.cap->indexPs, best.period);
        } else {
            ++(best.refined ? refined : hinted);
            if (best.cap->offTurnIndex) ++offTurn;
        }
        if (recovered) {
            const uint64_t seam = repairedFlux.front();
            if (best.indexed) phases[qt] = seamPhase(origin + seam, best.cap->indexPs, best.period);
            encodeTrack(qt, repairedFlux, 1, repairedFlux.size(), seam, best.period);
            repaired += recovered;
        } else if (best.indexed) {
            encodeTrack(qt, times, best.a + 1, best.b, origin, best.period);
        } else {
            encodeTrack(qt, times, best.a + 1, best.b + 1, origin);
        }
    }

    if (tooLong) { error = "an A2R capture is longer than a disk track can be (damaged file?)"; return false; }
    if (fileBytes > wozlimits::kMaxFileBytes) {
        error = "A2R conversion exceeds the WOZ file size limit";
        return false;
    }

    // [B] WOZ 2.1 reference, TMAP: "the data of track 1.00 is actually visible
    //     while reading from track 0.75 or 1.25". So a whole track's capture also
    //     answers the head there, when those have none of their own.
    std::array<int, kQuarterTracks> map{};
    map.fill(-1);
    for (int qt = 0; qt < kQuarterTracks; ++qt)
        if (!tracks[qt].empty()) map[qt] = qt;
    // [B] A2R 3.x reference, SLVD Track Entry +3/+4 "Mirror Distance
    //     Outward/Inward": identical flux reaches that many Locations toward
    //     lower / higher numbers ("special fat track copy protections"). A
    //     location with a capture of its own keeps it.
    for (const auto& cap : caps) {
        if (!cap.solved || cap.qt < 0 || cap.qt >= kQuarterTracks || tracks[cap.qt].empty()) continue;
        for (int d = 1; d <= cap.mirrorOut && cap.qt - d >= 0; ++d)
            if (map[cap.qt - d] < 0) map[cap.qt - d] = cap.qt;
        for (int d = 1; d <= cap.mirrorIn && cap.qt + d < kQuarterTracks; ++d)
            if (map[cap.qt + d] < 0) map[cap.qt + d] = cap.qt;
    }
    for (int qt = 0; qt < kQuarterTracks; ++qt) {
        if (map[qt] >= 0) continue;
        for (int n : {qt - 1, qt + 1})
            if (n >= 0 && n < kQuarterTracks && n % 4 == 0 && !tracks[n].empty()) { map[qt] = n; break; }
    }

    // ── The WOZ 2.1 file ─────────────────────────────────────────────────
    std::vector<int> order;   // TRKS entry -> quarter track whose data it holds
    std::array<std::size_t, kQuarterTracks> allocations{};
    std::size_t expandedBytes = 0;
    std::array<uint8_t, kQuarterTracks> fluxMap{};
    fluxMap.fill(0xFF);
    for (int qt = 0; qt < kQuarterTracks; ++qt) {
        if (map[qt] < 0) continue;
        const int source = map[qt];
        auto it = std::find(order.begin(), order.end(), source);
        if (it == order.end()) {
            const auto& bytes = tracks[source];
            const auto ticks = std::accumulate(bytes.begin(), bytes.end(), int64_t{0});
            const auto period = wozlimits::fluxPeriodToLss(ticks, wozlimits::kNtscBusHz);
            const auto cells = wozlimits::fluxCellCount(period, kWozCellQuarters);
            if (cells > wozlimits::kMaxTrackBits) {
                error = "an A2R capture is longer than a disk track can be (damaged file?)";
                return false;
            }
            allocations[source] = wozlimits::fluxTrackAllocation(cells, bytes.size());
            order.push_back(source);
            it = order.end() - 1;
        }
        // The reader expands every mapped slot, including aliases.
        expandedBytes += allocations[source];
        if (expandedBytes > wozlimits::kMaxExpandedBytes) {
            error = "A2R conversion exceeds the WOZ decoded track limit";
            return false;
        }
        fluxMap[qt] = static_cast<uint8_t>(it - order.begin());
    }
    if (order.empty()) { error = "the A2R holds no timing capture POM2 can loop"; return false; }

    woz.clear();
    woz.reserve(fileBytes);
    woz.resize(kWozTrackDataStart, 0);
    std::memcpy(woz.data(), "WOZ2", 4);
    std::memcpy(woz.data() + 4, kTail, 4);
    auto put16 = [&](std::size_t at, uint32_t v) { woz[at] = uint8_t(v); woz[at + 1] = uint8_t(v >> 8); };
    auto put32 = [&](std::size_t at, uint32_t v) { put16(at, v & 0xFFFF); put16(at + 2, v >> 16); };
    // INFO at 12, 60 bytes.
    std::memcpy(woz.data() + 12, "INFO", 4);
    put32(16, 60);
    woz[20] = 3;                       // INFO version 3: FLUX
    woz[21] = 1;                       // 5.25"
    woz[22] = protect ? 1 : 0;         // the capture's own notch
    woz[23] = 0;                       // FLUX alone has separate seams; P2PH carries their positions
    const char creator[] = "POM2 (from an Applesauce A2R)";
    std::memset(woz.data() + 25, ' ', 32);
    std::memcpy(woz.data() + 25, creator, std::min<std::size_t>(32, sizeof creator - 1));
    woz[57] = 1;                       // one side
    woz[59] = kWozCellQuarters;        // optimal bit timing: 4 µs
    // TMAP at 80: every quarter track goes through FLUX.
    std::memcpy(woz.data() + 80, "TMAP", 4);
    put32(84, 160);
    std::memset(woz.data() + 88, 0xFF, 160);
    // TRKS at 248: 160 entries, then the track data from block 3.
    std::memcpy(woz.data() + 248, "TRKS", 4);
    uint32_t largest = 0;
    for (std::size_t i = 0; i < order.size(); ++i) {
        const auto& bytes = tracks[order[i]];
        const uint32_t blocks = static_cast<uint32_t>((bytes.size() + 511) / 512);
        const uint32_t start = static_cast<uint32_t>(woz.size() / 512);
        put16(256 + i * 8, start);
        put16(256 + i * 8 + 2, blocks);
        put32(256 + i * 8 + 4, static_cast<uint32_t>(bytes.size()));   // flux: a byte count
        woz.insert(woz.end(), bytes.begin(), bytes.end());
        woz.resize(std::size_t(start + blocks) * 512, 0);
        largest = std::max(largest, blocks);
    }
    put32(252, static_cast<uint32_t>(woz.size() - 256));
    // FLUX on its own block.
    const std::size_t fluxAt = woz.size();
    woz.resize(fluxAt + kFluxChunkSize, 0);
    std::memcpy(woz.data() + fluxAt, "FLUX", 4);
    put32(fluxAt + 4, kQuarterTracks);
    std::memcpy(woz.data() + fluxAt + 8, fluxMap.data(), 160);
    put16(64, largest);                                      // largest track (blocks)
    put16(66, static_cast<uint32_t>(fluxAt / 512));          // flux_block
    put16(68, largest);                                      // largest_flux_track
    if (indexedTracks) {
        const auto chunk = woz.size();
        woz.resize(chunk + 8 + wozphase::kSize, 0xFF);
        std::memcpy(woz.data() + chunk, wozphase::kChunkId, 4);
        put32(chunk + 4, wozphase::kSize);
        for (std::size_t qt = 0; qt < map.size(); ++qt)
            if (map[qt] >= 0) put32(chunk + 8 + qt * 4, phases[map[qt]]);
    }
    put32(8, crc32(woz.data() + 12, woz.size() - 12));

    note = "A2R " + std::to_string(version) + " flux capture: " + std::to_string(order.size())
         + " track" + (order.size() == 1 ? "" : "s") + " as one-revolution WOZ flux";
    if (solved) note += ", " + std::to_string(solved) + " solved by Applesauce";
    if (refined) note += ", " + std::to_string(refined) + " looped where the flux repeats";
    if (hinted) note += ", " + std::to_string(hinted) + " looped at the nominal turn";
    if (offTurn) note += " (warning: " + std::to_string(offTurn) +
        " with index signals that are not a turn apart, looped near 300 rpm)";
    if (cleaner) note += ", " + std::to_string(cleaner) + " from a capture that reads cleaner than the longest";
    if (repaired) note += ", " + std::to_string(repaired) +
        (repaired == 1 ? " sector data field" : " sector data fields") + " recovered from other passes";
    if (indexedTracks) note += ", " + std::to_string(indexedTracks) + " with captured index positions";
    if (protect) note += "; write-protected, as the original disk";
    return true;
}

} // namespace pom2::a2r
