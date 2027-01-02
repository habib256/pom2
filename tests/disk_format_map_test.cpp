// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later

// The Disk Inspector's "Formats" picture (DiskFormatMap.h): which slices of
// a 5.25" track a stock DOS 3.3 RWTS would read.
//
//   - a 16- and a 13-sector image, every byte value in their sectors, read
//     as standard throughout, every sector's address and data field found;
//   - nothing POM2's encoder writes holds three zero cells in a row (the [C]
//     claim the Invalid kind rests on);
//   - one changed data byte → Damaged (checksum), a changed data epilogue →
//     NonStandard (epilogue), an address field naming the next track →
//     NonStandard (wrong track), a short custom field → NonStandard with the
//     address field after it still found, a track of other bytes →
//     NonStandard;
//   - READ's window: a data field behind 31 sync bytes is read, behind 32
//     an orphan (96 CPU cycles to the first read, the latch's hold, the
//     0-6 cycles RDADR's polling adds: no byte boundary falls inside them
//     on a DOS-formatted track);
//   - an RW18 track: six sectors named with their fields, still orange; a
//     changed data byte → Damaged; a field naming another track says so; the
//     same marks before anything else are not taken for one;
//   - sixteen DOS sectors behind other marks are named, five are not (they
//     could be chance); so are ten 4-and-4 sectors in SSG's layout;
//   - transitions 4 cells apart → Invalid; no transitions → NoFlux;
//   - the raster paints a non-standard slice in the orange scale.

#include "TestTempPath.h"
#include "DiskFormatMap.h"
#include "DiskImage.h"
#include "DiskSurfaceMap.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace pom2::surface;

int failures = 0;
void expect(bool ok, const char* what)
{
    if (!ok) { std::printf("FAIL: %s\n", what); ++failures; }
}

fs::path writeImage(const char* name, std::size_t bytes)
{
    const auto path = pom2test::tempDir() / name;
    std::vector<char> data(bytes);
    uint32_t x = 0x2545F491u;   // every byte value, deterministically
    for (auto& c : data) {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        c = static_cast<char>(x);
    }
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f.write(data.data(), std::streamsize(data.size()));
    return path;
}

std::vector<FormatSlice> track(const DiskImage& img, int t)
{
    const auto& events = img.fluxEvents(t * 4);
    return classifyTrack(events, img.trackPeriod(t * 4), t, bins);
}

int count(const std::vector<FormatSlice>& s, Format kind, FormatWhy why = FormatWhy::None, bool anyWhy = true)
{
    int n = 0;
    for (const auto& f : s) n += f.kind == kind && (anyWhy || f.why == why);
    return n;
}

void expectStandard(const DiskImage& img, int sectors, const char* what)
{
    bool all = true, fields = true;
    for (int t = 0; t < DiskImage::kTracks; ++t) {
        const auto s = track(img, t);
        std::set<int> addr, data;
        for (const auto& f : s) {
            if (f.kind != Format::NoFlux && !isStandard(f.kind)) {
                if (all) std::printf("  track %d: %s %s\n", t, formatLabel(f), formatWhyLabel(f.why));
                all = false;
            }
            if (f.kind == Format::Address) addr.insert(f.sector);
            if (f.kind == Format::Data) data.insert(f.sector);
        }
        if (int(addr.size()) != sectors || int(data.size()) != sectors) {
            if (fields) std::printf("  track %d: %zu address, %zu data fields\n", t, addr.size(), data.size());
            fields = false;
        }
    }
    expect(all, what);
    expect(fields, "every sector's address and data field found");
}

int longestZeroRun(const DiskImage& img, int qt)
{
    const int n = img.trackBitLength(qt);
    int run = 0, longest = 0;
    for (int i = 0; i < 2 * n; ++i) {   // twice, for the run across the index
        run = img.bitAt(qt, i % n) ? 0 : run + 1;
        if (run > longest) longest = run;
    }
    return longest;
}

// Where the nth field with this mark starts in the track's nibble buffer.
int findField(const DiskImage& img, int t, uint8_t mark, int nth = 0)
{
    for (int i = 0; i < DiskImage::kNibblesPerTrack; ++i)
        if (img.nibbleAt(t, i) == 0xD5 && img.nibbleAt(t, i + 1) == 0xAA && img.nibbleAt(t, i + 2) == mark)
            if (nth-- == 0) return i;
    return -1;
}

// A splice: sync, a last epilogue byte, then sync again at any of the ten
// phases of its cells. The register locks within a few bytes: all of it is
// a gap, none of it non-standard or damaged.
void splices()
{
    for (int phase = 0; phase < 10; ++phase) {
        std::vector<int> bits;
        const auto byte = [&](uint8_t v, int zeros) {
            for (int b = 7; b >= 0; --b) bits.push_back((v >> b) & 1);
            bits.insert(bits.end(), size_t(zeros), 0);
        };
        for (int i = 0; i < 300; ++i) byte(0xFF, 2);
        byte(0xEB, 2);
        const size_t from = bits.size();
        for (int i = 0; i < 300; ++i) byte(0xFF, 2);
        bits.erase(bits.begin() + long(from), bits.begin() + long(from) + phase);
        std::vector<int> events;
        for (size_t i = 0; i < bits.size(); ++i) if (bits[i]) events.push_back(int(i) * 8 + 4);
        bool clean = true;
        for (const auto& f : classifyTrack(events, int(bits.size()) * 8, 0, bins))
            clean = clean && (f.kind == Format::NoFlux || isStandard(f.kind));
        if (!clean) std::printf("  phase %d\n", phase);
        expect(clean, "a write splice reads as a gap");
    }

    // A run of $E7 is no splice: a nibble check, and this view's business.
    std::vector<int> events;
    int cell = 0;
    const auto byte = [&](uint8_t v, int zeros) {
        for (int b = 7; b >= 0; --b, ++cell) if ((v >> b) & 1) events.push_back(cell * 8 + 4);
        cell += zeros;
    };
    for (int i = 0; i < 300; ++i) byte(0xFF, 2);
    byte(0xD5, 0);
    for (int i = 0; i < 100; ++i) byte(0xE7, 0);
    for (int i = 0; i < 300; ++i) byte(0xFF, 2);
    bool seen = false;
    for (const auto& f : classifyTrack(events, cell * 8, 0, bins)) seen = seen || f.kind == Format::NonStandard;
    expect(seen, "a long run of $E7 shows");
}

// An RW18 track (the layout is in DiskFormatMap.h), with its sector 4 altered.
enum class Alter { Nothing, DataByte, Track, Check, Sector };
std::vector<FormatSlice> rw18Track(int trk, Alter alter)
{
    std::vector<int> events;
    int cell = 0;
    const auto byte = [&](uint8_t v, int zeros = 0) {
        for (int b = 7; b >= 0; --b, ++cell) if ((v >> b) & 1) events.push_back(cell * 8 + 4);
        cell += zeros;
    };
    static const uint8_t code[8] = {0x96, 0x97, 0x9A, 0x9B, 0x9D, 0x9E, 0x9F, 0xA6};   // 0..7
    for (int i = 0; i < 40; ++i) byte(0xFF, 2);
    for (int s = 0; s < 6; ++s) {
        const Alter a = s == 4 ? alter : Alter::Nothing;
        const int t = trk + (a == Alter::Track ? 1 : 0), sec = a == Alter::Sector ? 6 : s;
        byte(0xD5); byte(0x9D);
        byte(code[t]); byte(code[sec]); byte(code[t ^ sec ^ (a == Alter::Check ? 1 : 0)]); byte(0xAA);
        byte(0xFF); byte(0xFF); byte(0xA6);          // an ID byte that is a 6-and-2 nibble
        int sum = 0;
        for (int k = 0; k < 1024; ++k) { const int v = (k * 5 + s) & 7; sum ^= v; byte(code[a == Alter::DataByte && k == 500 ? v ^ 1 : v]); }
        byte(code[sum]); byte(0xD4);
        for (int i = 0; i < 4; ++i) byte(0xFF, 2);
    }
    return classifyTrack(events, cell * 8, trk, bins);
}

void rw18()
{
    const auto fields = [](const std::vector<FormatSlice>& s, FieldPart f, FormatWhy why) {
        std::set<int> sectors;
        for (const auto& x : s) if (x.rw18 && x.part == f && x.why == why) sectors.insert(x.sector);
        return sectors;
    };
    const std::set<int> six{0, 1, 2, 3, 4, 5}, five{0, 1, 2, 3, 5};
    auto s = rw18Track(3, Alter::Nothing);
    expect(fields(s, FieldPart::Data, FormatWhy::Rw18) == six, "six RW18 data fields are named");
    expect(fields(s, FieldPart::Address, FormatWhy::Rw18) == six, "and their address fields");
    bool orange = true, unknown = false;
    for (const auto& x : s) {
        if (x.rw18) orange = orange && x.kind == Format::NonStandard;
        unknown = unknown || x.why == FormatWhy::Unknown;
    }
    expect(orange, "RW18 stays non-standard: DOS 3.3 cannot read it");
    expect(!unknown, "nothing on an RW18 track is left unknown");

    s = rw18Track(3, Alter::DataByte);
    expect(fields(s, FieldPart::Data, FormatWhy::Checksum) == std::set<int>{4}, "a changed RW18 byte fails its checksum");
    expect(count(s, Format::Damaged, FormatWhy::Checksum, false) > 0, "and is drawn damaged");
    expect(fields(s, FieldPart::Data, FormatWhy::Rw18) == five, "the other five stay good");

    s = rw18Track(3, Alter::Track);
    expect(!fields(s, FieldPart::Address, FormatWhy::WrongTrack).empty(), "an RW18 field naming another track says so");
    for (const Alter a : {Alter::Check, Alter::Sector}) {
        s = rw18Track(3, a);
        expect(fields(s, FieldPart::Data, FormatWhy::Rw18) == five, "the marks alone do not make an RW18 sector");
        expect(count(s, Format::NonStandard, FormatWhy::Unknown, false) > 0, "what follows them is unknown");
    }
}

// DOS's sectors behind other marks, and a 10-sector 4-and-4 track.
void otherSectors(DiskImage& img)
{
    const auto named = [](const std::vector<FormatSlice>& s, FieldPart part, FormatWhy why) {
        std::set<int> sectors;
        for (const auto& x : s) if (x.part == part && x.why == why && x.kind == Format::NonStandard) sectors.insert(x.sector);
        return sectors;
    };
    const auto remark = [&](int t, int fields, const std::array<uint8_t, 3>& address, const std::array<uint8_t, 3>& data) {
        for (int k = 0; k < fields; ++k) {
            const int a = findField(img, t, 0x96), d = findField(img, t, 0xAD);
            for (int i = 0; i < 3; ++i) {
                img.writeNibbleAt(t, a + i, address[std::size_t(i)]);
                img.writeNibbleAt(t, d + i, data[std::size_t(i)]);
            }
        }
    };
    remark(24, 16, {0xAA, 0xD5, 0xAD}, {0xD5, 0x96, 0xAA});
    auto s = track(img, 24);
    expect(named(s, FieldPart::Address, FormatWhy::AlteredMarks).size() == 16, "sixteen sectors behind other marks are named");
    expect(named(s, FieldPart::Data, FormatWhy::AlteredMarks).size() == 16, "and their data fields");
    expect(count(s, Format::NonStandard, FormatWhy::Unknown, false) == 0, "nothing of them is left unknown");
    // Fewer than half the track: the marks may be chance, nothing is named.
    remark(26, 5, {0xAA, 0xD5, 0xAD}, {0xD5, 0x96, 0xAA});
    s = track(img, 26);
    expect(named(s, FieldPart::Data, FormatWhy::AlteredMarks).empty(), "five sectors do not vouch for unknown marks");

    // SSG's layout (SectorFields.h): D5 AA B5, D5 AA AD, 4-and-4 data.
    std::vector<int> events;
    int cell = 0;
    const auto byte = [&](uint8_t v, int zeros = 0) {
        for (int b = 7; b >= 0; --b, ++cell) if ((v >> b) & 1) events.push_back(cell * 8 + 4);
        cell += zeros;
    };
    const auto pair = [&](int v) { byte(uint8_t((v >> 1) | 0xAA)); byte(uint8_t(v | 0xAA)); };
    for (int sec = 0; sec < 10; ++sec) {
        for (int i = 0; i < 20; ++i) byte(0xFF, 2);
        byte(0xD5); byte(0xAA); byte(0xB5); pair(0); pair(7); pair(sec); pair(7 ^ sec); byte(0xDE); byte(0xAA); byte(0xEB);
        for (int i = 0; i < 6; ++i) byte(0xFF, 2);
        byte(0xD5); byte(0xAA); byte(0xAD);
        int sum = 0;
        for (int k = 0; k < 256; ++k) { const int v = (k * 7 + sec) & 0xFF; sum ^= v; pair(v); }
        pair(sum); byte(0xDE); byte(0xAA); byte(0xEB);
    }
    s = classifyTrack(events, cell * 8, 7, bins);
    expect(named(s, FieldPart::Data, FormatWhy::FourAndFour).size() == 10, "ten 4-and-4 data fields are named");
    expect(count(s, Format::Damaged) == 0, "and none is called damaged");
}

}  // namespace

int main()
{
    {
        std::vector<FormatSlice> fields(bins);
        for (int i : {bins - 1, 0, 1, 17}) {
            fields[i].sector = 4;
            fields[i].kind = Format::Data;
        }
        fields[2].sector = 4;
        fields[2].kind = Format::Address;
        expect(dataArc(fields, 0, 0).start == bins - 1 && dataArc(fields, 0, 1).length == 3,
               "sector data across index, separate duplicate ID");
        expect(!dataArc(fields, 0, 2).length && !dataArc(fields, 1, 0).length,
               "no sector light for address search or absent track");
    }
    splices();
    rw18();
    // ── 16 sectors ───────────────────────────────────────────────────────
    const auto path16 = writeImage("pom2_format_map.dsk", 143360);
    DiskImage img;
    expect(img.loadFile(path16.string()), "load a 16-sector .dsk");
    img.setWriteBackEnabled(true);
    expectStandard(img, 16, "a 16-sector image reads as standard throughout");
    int longest = 0;
    for (int t = 0; t < DiskImage::kTracks; ++t) longest = std::max(longest, longestZeroRun(img, t * 4));
    expect(longest == 2, "no more than two zero cells in a row on a 16-sector track");

    // copyRows / formatRows give the same picture as one track at a time.
    {
        const auto rows = copyRows(img, 4);
        const auto all = formatRows(rows);
        const auto counts = countRows(rows);
        expect(all.size() == counts.size() && all.size() == std::size_t(DiskImage::kTracks) * bins,
               "one slice per count");
        const auto t5 = track(img, 5);
        bool same = true;
        for (int b = 0; b < bins; ++b) same = same && all[5 * bins + b].kind == t5[b].kind;
        expect(same, "formatRows reads row 5 as classifyTrack does");
    }

    // One data byte changed: the checksum fails.
    {
        const int at = findField(img, 3, 0xAD, 4);
        expect(at >= 0, "a data field on track 3");
        const uint8_t old = img.nibbleAt(3, at + 3 + 100);
        img.writeNibbleAt(3, at + 3 + 100, old == 0x96 ? 0x97 : 0x96);
        const auto s = track(img, 3);
        expect(count(s, Format::Damaged, FormatWhy::Checksum, false) > 0, "a changed data byte is a damaged field");
        bool sector = false;
        for (const auto& f : s) sector = sector || (f.kind == Format::Damaged && f.sector >= 0);
        expect(sector, "the damaged field knows its sector");
        expect(count(s, Format::NonStandard) == 0, "and nothing else on the track changes");
    }
    // A data epilogue changed: valid bytes, but not DE AA.
    {
        const int at = findField(img, 7, 0xAD, 2);
        img.writeNibbleAt(7, at + 3 + 342 + 1, 0xDF);
        const auto s = track(img, 7);
        expect(count(s, Format::NonStandard, FormatWhy::Epilogue, false) > 0, "a changed epilogue is non-standard");
        expect(count(s, Format::Damaged) == 0, "an epilogue is not damage");
    }
    // An address field naming the next track, checksum kept right.
    {
        const int at = findField(img, 9, 0x96, 6);
        const auto decode = [&](int i) {
            return uint8_t(((img.nibbleAt(9, i) << 1) & 0xAA) | (img.nibbleAt(9, i + 1) & 0x55));
        };
        const uint8_t vol = decode(at + 3), sec = decode(at + 7);
        const uint8_t trk = 10, chk = uint8_t(vol ^ trk ^ sec);
        img.writeNibbleAt(9, at + 5, uint8_t(((trk >> 1) & 0x55) | 0xAA));
        img.writeNibbleAt(9, at + 6, uint8_t((trk & 0x55) | 0xAA));
        img.writeNibbleAt(9, at + 9, uint8_t(((chk >> 1) & 0x55) | 0xAA));
        img.writeNibbleAt(9, at + 10, uint8_t((chk & 0x55) | 0xAA));
        const auto s = track(img, 9);
        expect(count(s, Format::NonStandard, FormatWhy::WrongTrack, false) > 0, "an address field naming another track");
        // Its data field, now led by no standard address field, is an orphan.
        expect(count(s, Format::NonStandard, FormatWhy::Orphan, false) > 0, "its data field is an orphan");
    }
    // A short field of a custom format (D5 AA AD, 120 bytes, sync) with an
    // address field right after it, inside the length a DOS data field would
    // have: the custom field is non-standard and the address field still found.
    {
        const int before = count(track(img, 12), Format::Address);
        const int data = findField(img, 12, 0xAD, 5);
        const int next = findField(img, 12, 0x96, 8);
        std::vector<uint8_t> addr;
        for (int k = 0; k < 14; ++k) addr.push_back(img.nibbleAt(12, next + k));
        for (int k = 0; k < 30; ++k) img.writeNibbleAt(12, data + 3 + 120 + k, 0xFF);
        for (int k = 0; k < 14; ++k) img.writeNibbleAt(12, data + 3 + 150 + k, addr[std::size_t(k)]);
        for (int k = 3 + 150 + 14; k < 349; ++k) img.writeNibbleAt(12, data + k, 0xFF);   // no DE AA left
        const auto s = track(img, 12);
        expect(count(s, Format::NonStandard, FormatWhy::Epilogue, false) > 0, "a short custom field is non-standard");
        expect(count(s, Format::Damaged) == 0, "and not damage");
        expect(count(s, Format::Address) > before, "the address field inside its DOS length is still found");
    }
    // A track of other bytes.
    {
        for (int i = 0; i < DiskImage::kNibblesPerTrack; ++i)
            img.writeNibbleAt(20, i, (i % 3) ? 0xEE : 0xB7);
        const auto s = track(img, 20);
        expect(count(s, Format::NonStandard, FormatWhy::Unknown, false) == bins, "a track of other bytes is non-standard");
        // The raster paints it in the orange scale.
        std::vector<unsigned> counts(std::size_t(DiskImage::kTracks) * bins, 20);
        std::vector<FormatSlice> formats(counts.size());
        for (auto& f : formats) f.kind = Format::Data;
        for (int b = 0; b < bins; ++b) formats[20 * bins + b].kind = Format::NonStandard;
        constexpr int size = 1600;   // a quarter-track ring is ~3.6 pixels wide
        const auto rgba = raster(counts, size, true, &formats);
        const float radius = 1 - (20 * 4 + .5f) * (1 - hub) / DiskImage::kQuarterTracks;
        const int y = int(((1 - radius) * size - 1) / 2 + .5f), x = size / 2;
        const auto* p = &rgba[std::size_t(y * size + x) * 4];
        const auto orange = nonStandardColor(20);
        expect(p[0] == orange[0] && p[1] == orange[1] && p[2] == orange[2], "the raster paints non-standard orange");
        const auto plain = raster(counts, size, true, nullptr);
        const auto* q = &plain[std::size_t(y * size + x) * 4];
        const auto blue = densityColor(20);
        expect(q[0] == blue[0] && q[1] == blue[1] && q[2] == blue[2], "without formats, the density scale");
    }

    otherSectors(img);

    // ── 13 sectors ───────────────────────────────────────────────────────
    const auto path13 = writeImage("pom2_format_map.d13", DiskImage::kBytesPerImage13);
    DiskImage img13;
    expect(img13.loadFile(path13.string()), "load a 13-sector .d13");
    expect(img13.is13Sector(), "it is a 13-sector disk");
    expectStandard(img13, 13, "a 13-sector image reads as standard throughout");
    longest = 0;
    for (int t = 0; t < DiskImage::kTracks; ++t) longest = std::max(longest, longestZeroRun(img13, t * 4));
    expect(longest <= 2, "no more than two zero cells in a row on a 13-sector track");
    {
        bool tagged = true;
        for (const auto& f : track(img13, 4))
            if (f.kind == Format::Address || f.kind == Format::Data) tagged = tagged && f.sector13;
        expect(tagged, "its fields say 13-sector");
    }

    // ── Synthetic flux ───────────────────────────────────────────────────
    // READ's window on DOS 3.3: its first read comes 96 CPU cycles after the
    // address field's AA, past EB and one 8-cell $FF, on the next sync byte
    // (the third after the AA); 31 reads from there reach a D5 behind 31 sync
    // bytes, not one behind 32 (DiskFormatMap.h).
    for (const int gap : {5, 31, 32, 40}) {
        std::vector<int> cells;   // 1 = transition
        const auto byte = [&](uint8_t v, int zeros = 0) {
            for (int b = 7; b >= 0; --b) cells.push_back((v >> b) & 1);
            for (int z = 0; z < zeros; ++z) cells.push_back(0);
        };
        const auto sync = [&](int k) { for (int s = 0; s < k; ++s) byte(0xFF, 2); };
        const auto pair = [&](uint8_t v) { byte(uint8_t(((v >> 1) & 0x55) | 0xAA)); byte(uint8_t((v & 0x55) | 0xAA)); };
        sync(40);
        byte(0xD5); byte(0xAA); byte(0x96);
        pair(254); pair(7); pair(3); pair(uint8_t(254 ^ 7 ^ 3));
        byte(0xDE); byte(0xAA); byte(0xEB);
        sync(gap);
        byte(0xD5); byte(0xAA); byte(0xAD);
        for (int k = 0; k < 343; ++k) byte(0x96);   // all zeros, checksum 0
        byte(0xDE); byte(0xAA); byte(0xEB);
        while (cells.size() < 51200) byte(0xFF, 2);
        std::vector<int> events;
        for (std::size_t c = 0; c < cells.size(); ++c)
            if (cells[c]) events.push_back(int(c) * 8 + 4);
        const auto s = classifyTrack(events, int(cells.size()) * 8, 7, bins);
        const bool data = count(s, Format::Data) > 0;
        const bool orphan = count(s, Format::NonStandard, FormatWhy::Orphan, false) > 0;
        char what[96];
        std::snprintf(what, sizeof what, "a data field %d sync bytes after its address field is %s", gap,
                      gap <= 31 ? "read" : "an orphan");
        expect(gap <= 31 ? data && !orphan : orphan && !data, what);
    }
    {
        const int period = 51200 * 8;
        std::vector<int> sparse;
        for (int t = 4; t < period; t += 32) sparse.push_back(t);   // 1 then 3 zero cells
        const auto s = classifyTrack(sparse, period, 0, bins);
        expect(count(s, Format::Invalid) == bins, "transitions four cells apart are bits no Disk II writes");
        const auto none = classifyTrack({}, period, 0, bins);
        expect(count(none, Format::NoFlux) == bins, "no transitions, no flux");
    }
    {
        // One transition in a revolution of 2^28 LSS cycles: 33 million zero
        // cells a turn, which the shift register stops counting once empty.
        // Nothing of it is a standard nibble.
        const int period = 1 << 28;
        const auto s = classifyTrack({4}, period, 0, bins);
        bool standard = false;
        for (const auto& f : s) standard = standard || isStandard(f.kind);
        expect(int(s.size()) == bins && !standard, "a lone transition in a vast gap reads as no standard byte");
    }

    std::error_code ec;
    fs::remove(path16, ec);
    fs::remove(path13, ec);
    if (failures) {
        std::printf("disk_format_map: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("disk_format_map: OK\n");
    return 0;
}
